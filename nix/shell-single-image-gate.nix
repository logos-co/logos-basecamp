# Logos Basecamp B1 Single-Image & View-Host Boundary Gate (`G1261`, `Q2-C1`, `B2-C2`, `NC-B1-1`, `B1A-R2`).
#
# INVARIANTS ENFORCED:
#   1. Non-vacuous anchor: `libbasecamp_shell.{so,dylib}` defines `logos_basecamp_shell_MODULE_init`
#      and dynamically imports `lcn_trusted_qt_host_v1`.
#   2. Single-image guard (`[Q2-C1]`): `libbasecamp_shell` defines ZERO `LcnQt::guard` /
#      `LcnQt::guard_widgets` implementation symbols (`trustDialog`, `refuseViewWindows`,
#      `installViewLog`, `refuseViewFolders`, `lcn::qt::sandbox::configure`).
#   3. Single-image DesignSystem (`[B2-C2]`): `libbasecamp_shell` (and bundled `plugins/main_ui/main_ui`)
#      define ZERO `Logos::DesignSystem` symbols (`Logos::ThemeStore`, `qml_register_types_Logos_`).
#   4. Zero-Widgets view host (Linux): `lcn-qt-view-host` has `libQt6Quick.so` `DT_NEEDED` (non-vacuous
#      anchor) and ZERO `libQt6(Quick)?Widgets` `DT_NEEDED` entries.
#   5. Single-source live BLAKE3-256 shell digest (`G1270`, `B1A-R2`): when `bundlePkg` is provided,
#      live `b3sum --no-names lib/logos-core/libbasecamp_shell.{so,dylib}` == `bin/trusted-native.list`
#      digest == `share/logos-basecamp/shell-digest.json` digest!
{ pkgs
, shellModule
, qtHostPkg
, lcnQtHost ? null
, lcnViewKit ? null
, bundlePkg ? null
, negativeControl ? false
, useFormB ? false
, label ? ""
}:

let
  isDarwin = pkgs.stdenv.hostPlatform.isDarwin;
  ext = if isDarwin then "dylib" else "so";
  stubPlatform =
    if pkgs.stdenv.hostPlatform.system == "x86_64-linux" then "linux-x86_64"
    else if pkgs.stdenv.hostPlatform.system == "aarch64-linux" then "linux-aarch64"
    else "darwin-arm64";
  tp = pkgs.stdenv.cc.targetPrefix;
  allDefinedCmd = if isDarwin then "${tp}nm -U" else "${tp}nm --defined-only";
  undefCmd = if isDarwin then "${tp}nm -u" else "${tp}nm -D -u";
  suffix = pkgs.lib.optionalString (label != "") "-${label}"
    + pkgs.lib.optionalString negativeControl "-negative";
in
pkgs.runCommand "logos-basecamp-shell-single-image-gate${suffix}" {
  nativeBuildInputs = [
    pkgs.b3sum
    pkgs.coreutils
    pkgs.findutils
    pkgs.gnugrep
    pkgs.gnused
    pkgs.python3
    pkgs.stdenv.cc.bintools
  ] ++ pkgs.lib.optional (lcnQtHost != null) lcnQtHost
    ++ pkgs.lib.optional (lcnViewKit != null) lcnViewKit;
} ''
  set -uo pipefail
  export LC_ALL=C

  FAIL=0
  note() { printf '  %-56s %s\n' "$1" "$2"; }
  bad()  { FAIL=1; printf '  %-56s %s\n' "$1" "$2"; }

  SHELL_LIB="${if bundlePkg != null then "${bundlePkg}/lib/logos-core/libbasecamp_shell.${ext}" else "${shellModule}/lib/logos-core/libbasecamp_shell.${ext}"}"
  [ -f "$SHELL_LIB" ] || { echo "FATAL: missing $SHELL_LIB"; exit 1; }

  ${pkgs.lib.optionalString negativeControl ''
    # Plant a synthetic shared object defining `lcn::qt::trustDialog` (NC-B1-1) so Check 2 MUST fail!
    cat > "$TMPDIR/planted_bad_shell.cpp" <<'EOF'
namespace lcn::qt { void trustDialog() {} }
extern "C" void logos_basecamp_shell_MODULE_init() {}
extern "C" void lcn_trusted_qt_host_v1();
void* _ref = reinterpret_cast<void*>(&lcn_trusted_qt_host_v1);
EOF
    ${pkgs.stdenv.cc}/bin/c++ -shared -fPIC ${pkgs.lib.optionalString isDarwin "-Wl,-undefined,dynamic_lookup"} "$TMPDIR/planted_bad_shell.cpp" -o "$TMPDIR/libbasecamp_shell.${ext}"
    SHELL_LIB="$TMPDIR/libbasecamp_shell.${ext}"
    echo "NEGATIVE CONTROL (NC-B1-1): planted duplicate lcn::qt::trustDialog into libbasecamp_shell.${ext}; gate MUST reject."
  ''}

  all_defined() { ${allDefinedCmd} "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null; }
  all_undef()   { ${undefCmd} "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null; }
  # External/exported defined symbols (excludes Clang local inline header stubs like `t Logos::ThemeStore::color`).
  ext_defined() { ${if isDarwin then "${tp}nm -gU" else "${tp}nm -D --defined-only"} "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null; }

  # Materialize symbol tables to temp files before `grep -q` so early pipe exit never trips
  # `set -o pipefail` (SIGPIPE 141) on large Mach-O / ELF symbol tables.
  all_defined "$SHELL_LIB" > "$TMPDIR/shell.defined"
  all_undef "$SHELL_LIB" > "$TMPDIR/shell.undef"

  echo "== Check 1: non-vacuous anchors on libbasecamp_shell.${ext} =="
  if grep -q 'logos_basecamp_shell_MODULE_init' "$TMPDIR/shell.defined"; then
    note "logos_basecamp_shell_MODULE_init defined" "OK"
  else
    bad "logos_basecamp_shell_MODULE_init defined" "MISSING (vacuous)"
  fi

  if grep -q 'lcn_trusted_qt_host_v1' "$TMPDIR/shell.undef"; then
    note "lcn_trusted_qt_host_v1 imported dynamically" "OK"
  else
    bad "lcn_trusted_qt_host_v1 imported dynamically" "MISSING"
  fi

  echo "== Check 2: ZERO LcnQt::guard / LcnQt::guard_widgets definitions (Q2-C1) =="
  GUARD_RE='lcn::qt::(sandbox::)?(configure|installViewLog|trustDialog|refuseViewWindows|refuseViewFolders)\('
  g_n=$(grep -Ec "$GUARD_RE" "$TMPDIR/shell.defined" || true)
  if [ "$g_n" -eq 0 ]; then
    note "libbasecamp_shell guard single-image" "0  OK"
  else
    bad "libbasecamp_shell guard single-image" "$g_n  DUPLICATE GUARD DEFINITIONS"
    grep -E "$GUARD_RE" "$TMPDIR/shell.defined" | head -8 | sed 's/^/    /' || true
  fi

  echo "== Check 3: ZERO Logos::DesignSystem definitions (B2-C2) =="
  DS_RE='Logos::ThemeStore::|qml_register_types_Logos_(Theme|Icons|Controls|Layouts)'
  ds_n=$(grep -Ec "$DS_RE" "$TMPDIR/shell.defined" || true)
  if [ "$ds_n" -eq 0 ]; then
    note "libbasecamp_shell DesignSystem single-image" "0  OK"
  else
    bad "libbasecamp_shell DesignSystem single-image" "$ds_n  DUPLICATE DESIGN SYSTEM DEFINITIONS"
    grep -E "$DS_RE" "$TMPDIR/shell.defined" | head -8 | sed 's/^/    /' || true
  fi

  ${pkgs.lib.optionalString (bundlePkg != null && !negativeControl) ''
    MAIN_UI="${bundlePkg}/plugins/main_ui/main_ui.${ext}"
    if [ -f "$MAIN_UI" ]; then
      ext_defined "$MAIN_UI" > "$TMPDIR/main_ui.ext_defined"
      mui_ds=$(grep -Ec "$DS_RE" "$TMPDIR/main_ui.ext_defined" || true)
      if [ "$mui_ds" -eq 0 ]; then
        note "main_ui.${ext} DesignSystem single-image" "0  OK"
      else
        bad "main_ui.${ext} DesignSystem single-image" "$mui_ds  DUPLICATE DESIGN SYSTEM DEFINITIONS"
        grep -E "$DS_RE" "$TMPDIR/main_ui.ext_defined" | head -8 | sed 's/^/    /' || true
      fi
    fi
  ''}

  ${pkgs.lib.optionalString (!isDarwin && !useFormB) ''
    echo "== Check 4: lcn-qt-view-host links QtQuick and ZERO QtWidgets =="
    VH="${if bundlePkg != null then "${bundlePkg}/bin/lcn-qt-view-host" else "${qtHostPkg}/bin/lcn-qt-view-host"}"
    [ -x "$VH" ] || { bad "lcn-qt-view-host present" "MISSING"; }
    ${tp}readelf -d "$VH" | grep NEEDED > "$TMPDIR/vh-needed.txt"
    if grep -qE 'libQt6Quick\.so' "$TMPDIR/vh-needed.txt"; then
      note "lcn-qt-view-host libQt6Quick anchor" "OK"
    else
      bad "lcn-qt-view-host libQt6Quick anchor" "MISSING (vacuous)"
    fi
    if grep -qE 'libQt6(Quick)?Widgets' "$TMPDIR/vh-needed.txt"; then
      bad "lcn-qt-view-host zero QtWidgets" "LINKED QtWidgets!"
      grep -E 'libQt6(Quick)?Widgets' "$TMPDIR/vh-needed.txt" | sed 's/^/    /'
    else
      note "lcn-qt-view-host zero QtWidgets" "0  OK"
    fi
  ''}
  ${pkgs.lib.optionalString (!isDarwin && useFormB) ''
    echo "== Check 4 (Linux Form B): ZERO lcn-qt-view-host, ZERO Wayland/Form A, lcn_form_b_host_v1 present =="
    ${pkgs.lib.optionalString (bundlePkg != null) ''
      if [ -e "${bundlePkg}/bin/lcn-qt-view-host" ]; then
        bad "Form B zero lcn-qt-view-host" "PRESENT!"
      else
        note "Form B zero lcn-qt-view-host" "0  OK"
      fi
    ''}
    QTH="${if bundlePkg != null then "${bundlePkg}/bin/lcn-qt-host" else "${qtHostPkg}/bin/lcn-qt-host"}"
    if ${tp}nm -D "$QTH" | grep -qE 'T _*lcn_form_b_host_v1'; then
      note "lcn-qt-host exports lcn_form_b_host_v1" "OK"
    else
      bad "lcn-qt-host exports lcn_form_b_host_v1" "MISSING"
    fi
    if ${tp}readelf -d "$QTH" | grep -qi wayland; then
      bad "lcn-qt-host zero Wayland DT_NEEDED" "LINKED WAYLAND!"
    else
      note "lcn-qt-host zero Wayland DT_NEEDED" "0  OK"
    fi
    if ${tp}readelf -d "$SHELL_LIB" | grep -qi wayland; then
      bad "libbasecamp_shell zero Wayland DT_NEEDED" "LINKED WAYLAND!"
    else
      note "libbasecamp_shell zero Wayland DT_NEEDED" "0  OK"
    fi
    fa_n=$(grep -Ec 'FormAViewManager|FormASurfaceHost|FormACompositor|FormAChannelHost' "$TMPDIR/shell.defined" || true)
    if [ "$fa_n" -eq 0 ]; then
      note "libbasecamp_shell zero Form A symbols" "0  OK"
    else
      bad "libbasecamp_shell zero Form A symbols" "$fa_n  FOUND!"
    fi
  ''}

  verify_live_digest() {
    local bdir="$1"
    python3 - "$bdir" "${ext}" <<'PY'
import json, os, subprocess, sys
bdir, ext = sys.argv[1], sys.argv[2]
tnl = os.path.join(bdir, "bin", "trusted-native.list")
sdj = os.path.join(bdir, "share", "logos-basecamp", "shell-digest.json")
lib = os.path.join(bdir, "lib", "logos-core", f"libbasecamp_shell.{ext}")
for p in (tnl, sdj, lib):
    if not os.path.isfile(p):
        sys.exit(f"missing bundle artifact: {p}")
live = subprocess.check_output(["b3sum", "--no-names", lib], text=True).strip()
if len(live) != 64:
    sys.exit(f"unexpected b3sum output: {live!r}")
meta = json.load(open(sdj, encoding="utf-8"))
expected = meta["digest"]
if live != expected:
    sys.exit(f"LIVE DIGEST DRIFT: b3sum({lib})={live} != shell-digest.json={expected}")
lines = [l.strip() for l in open(tnl, encoding="utf-8") if l.strip() and not l.strip().startswith("#")]
if lines != [f"basecamp_shell {live}"]:
    sys.exit(f"trusted-native.list mismatch: {lines} vs basecamp_shell {live}")
em = os.path.join(bdir, "bin", "embedder-module")
if os.path.isfile(em) and open(em, encoding="utf-8").read().strip() != "basecamp_shell":
    sys.exit(f"embedder-module mismatch in {em}")
print(f"  live b3sum == shell-digest.json == trusted-native.list: {live}")
PY
  }

  ${pkgs.lib.optionalString (bundlePkg != null && !negativeControl) ''
    echo "== Check 5: single-source live BLAKE3-256 shell digest (B1A-R2) =="
    if ! verify_live_digest "${bundlePkg}"; then
      bad "live b3sum == trusted-native.list == shell-digest.json" "MISMATCH"
    else
      note "live b3sum == trusted-native.list == shell-digest.json" "OK"
    fi

    echo "== Check 6: ZERO SensitivePrompt in B1 shell & untouched Q5 built-in stubs (G1285, NC-B2-1) =="
    sp_n=$(grep -Ec 'logos::lcn::SensitivePrompt::' "$TMPDIR/shell.defined" || true)
    if [ "$sp_n" -eq 0 ]; then
      note "libbasecamp_shell zero SensitivePrompt" "0  OK"
    else
      bad "libbasecamp_shell zero SensitivePrompt" "$sp_n  SENSITIVE_PROMPT STILL LINKED"
    fi
    if find "${bundlePkg}" -name 'basecamp-app.cbor' | grep -q .; then
      bad "B1/B2 bundle zero Stage-2 basecamp-app.cbor" "FOUND STAGE-2 METADATA"
    else
      note "B1/B2 bundle zero Stage-2 basecamp-app.cbor" "0  OK"
    fi
    ${pkgs.lib.optionalString (lcnViewKit != null) ''
      if [ -d "${bundlePkg}/share/logos-basecamp/builtins" ]; then
        stub_count=0
        while IFS= read -r -d "" stub; do
          stub_count=$((stub_count + 1))
          base=$(basename "$stub")
          vmod="''${base#lib}"
          vmod="''${vmod%.view.*}"
          live_d=$(b3sum --no-names "$stub")
          exp_d=$(lcn-viewstub digest --format 1 --platform "${stubPlatform}" "$vmod")
          if [ "$live_d" = "$exp_d" ]; then
            note "built-in Q5 stub $vmod digest" "OK"
          else
            bad "built-in Q5 stub $vmod digest" "MISMATCH ($live_d != $exp_d)"
          fi
        done < <(find "${bundlePkg}/share/logos-basecamp/builtins" -type f -name 'lib*.view.*' -print0)
        if [ "$stub_count" -lt 2 ]; then
          bad "built-in Q5 stubs present" "ONLY $stub_count FOUND (expected >= 2)"
        fi
      fi
    ''}
  ''}

  ${pkgs.lib.optionalString (bundlePkg != null && negativeControl) ''
    echo "== Negative Control (B1A-R2): planted 1-byte tamper of libbasecamp_shell.${ext} MUST fail Check 5 =="
    TAMPER_BUNDLE="$TMPDIR/tampered-bundle"
    mkdir -p "$TAMPER_BUNDLE/bin" "$TAMPER_BUNDLE/lib/logos-core" "$TAMPER_BUNDLE/share/logos-basecamp"
    cp "${bundlePkg}/bin/trusted-native.list" "$TAMPER_BUNDLE/bin/"
    cp "${bundlePkg}/share/logos-basecamp/shell-digest.json" "$TAMPER_BUNDLE/share/logos-basecamp/"
    cp "${bundlePkg}/lib/logos-core/libbasecamp_shell.${ext}" "$TAMPER_BUNDLE/lib/logos-core/"
    chmod u+w "$TAMPER_BUNDLE/lib/logos-core/libbasecamp_shell.${ext}"
    printf 'X' >> "$TAMPER_BUNDLE/lib/logos-core/libbasecamp_shell.${ext}"
    if verify_live_digest "$TAMPER_BUNDLE"; then
      echo "NEGATIVE CONTROL (B1A-R2): FAIL — Check 5 accepted tampered libbasecamp_shell.${ext}!"
      exit 1
    else
      echo "NEGATIVE CONTROL (B1A-R2): PASS — Check 5 rejected tampered libbasecamp_shell.${ext}!"
    fi
  ''}

  ${if negativeControl then ''
    if [ "$FAIL" -ne 0 ]; then
      echo "NEGATIVE CONTROL (NC-B1-1 + B1A-R2): PASS — gate rejected duplicate guard & tampered shell digest."
      mkdir -p "$out"; echo ok > "$out/result"; exit 0
    else
      echo "NEGATIVE CONTROL (NC-B1-1): FAIL — gate accepted duplicate guard definitions!"
      exit 1
    fi
  '' else ''
    if [ "$FAIL" -eq 0 ]; then
      echo "SHELL SINGLE-IMAGE GATE: PASS"
      mkdir -p "$out"; echo ok > "$out/result"; exit 0
    else
      echo "SHELL SINGLE-IMAGE GATE: FAIL"
      exit 1
    fi
  ''}
''

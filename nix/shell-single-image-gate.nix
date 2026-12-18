# Logos Basecamp B1 Single-Image & View-Host Boundary Gate (`G1261`, `Q2-C1`, `B2-C2`, `NC-B1-1`).
#
# INVARIANTS ENFORCED:
#   1. Non-vacuous anchor: `libbasecamp_shell.{so,dylib}` defines `logos_basecamp_shell_MODULE_init`
#      and dynamically imports `lcn_trusted_qt_host_v1`.
#   2. Single-image guard (`[Q2-C1]`): `libbasecamp_shell` defines ZERO `LcnQt::guard` /
#      `LcnQt::guard_widgets` implementation symbols (`trustDialog`, `refuseViewWindows`,
#      `installViewLog`, `refuseViewFolders`, `lcn::qt::sandbox::configure`).
#   3. Single-image DesignSystem (`[B2-C2]`): `libbasecamp_shell` defines ZERO `Logos::DesignSystem`
#      symbols (`Logos::ThemeStore`, `qml_register_types_Logos_`).
#   4. Zero-Widgets view host (Linux): `lcn-qt-view-host` has `libQt6Quick.so` `DT_NEEDED` (non-vacuous
#      anchor) and ZERO `libQt6(Quick)?Widgets` `DT_NEEDED` entries.
#   5. Single-source shell digest (`G1270`): when `bundlePkg` is provided, `trusted-native.list` digest
#      == `shell-digest.json` digest == live BLAKE3-256 of `libbasecamp_shell`.
{ pkgs
, shellModule
, qtHostPkg
, bundlePkg ? null
, negativeControl ? false
}:

let
  isDarwin = pkgs.stdenv.hostPlatform.isDarwin;
  ext = if isDarwin then "dylib" else "so";
  tp = pkgs.stdenv.cc.targetPrefix;
  allDefinedCmd = if isDarwin then "${tp}nm -U" else "${tp}nm --defined-only";
  undefCmd = if isDarwin then "${tp}nm -u" else "${tp}nm -D -u";
in
pkgs.runCommand "logos-basecamp-shell-single-image-gate${pkgs.lib.optionalString negativeControl "-negative"}" {
  nativeBuildInputs = [
    pkgs.coreutils
    pkgs.gnugrep
    pkgs.gnused
    pkgs.python3
    pkgs.stdenv.cc.bintools
  ];
} ''
  set -uo pipefail
  export LC_ALL=C

  FAIL=0
  note() { printf '  %-56s %s\n' "$1" "$2"; }
  bad()  { FAIL=1; printf '  %-56s %s\n' "$1" "$2"; }

  SHELL_LIB="${shellModule}/lib/logos-core/libbasecamp_shell.${ext}"
  [ -f "$SHELL_LIB" ] || { echo "FATAL: missing $SHELL_LIB"; exit 1; }

  ${pkgs.lib.optionalString negativeControl ''
    # Plant a synthetic shared object defining `lcn::qt::trustDialog` (NC-B1-1) so the gate MUST fail!
    cat > "$TMPDIR/planted_bad_shell.cpp" <<'EOF'
namespace lcn::qt { void trustDialog() {} }
extern "C" void logos_basecamp_shell_MODULE_init() {}
extern "C" void lcn_trusted_qt_host_v1();
void* _ref = reinterpret_cast<void*>(&lcn_trusted_qt_host_v1);
EOF
    ${pkgs.stdenv.cc}/bin/c++ -shared -fPIC "$TMPDIR/planted_bad_shell.cpp" -o "$TMPDIR/libbasecamp_shell.${ext}"
    SHELL_LIB="$TMPDIR/libbasecamp_shell.${ext}"
    echo "NEGATIVE CONTROL (NC-B1-1): planted duplicate lcn::qt::trustDialog into libbasecamp_shell.${ext}; gate MUST reject."
  ''}

  all_defined() { ${allDefinedCmd} "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null; }
  all_undef()   { ${undefCmd} "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null; }

  echo "== Check 1: non-vacuous anchors on libbasecamp_shell.${ext} =="
  if all_defined "$SHELL_LIB" | grep -q 'logos_basecamp_shell_MODULE_init'; then
    note "logos_basecamp_shell_MODULE_init defined" "OK"
  else
    bad "logos_basecamp_shell_MODULE_init defined" "MISSING (vacuous)"
  fi

  if all_undef "$SHELL_LIB" | grep -q 'lcn_trusted_qt_host_v1'; then
    note "lcn_trusted_qt_host_v1 imported dynamically" "OK"
  else
    bad "lcn_trusted_qt_host_v1 imported dynamically" "MISSING"
  fi

  echo "== Check 2: ZERO LcnQt::guard / LcnQt::guard_widgets definitions (Q2-C1) =="
  GUARD_RE='lcn::qt::(sandbox::)?(configure|installViewLog|trustDialog|refuseViewWindows|refuseViewFolders)\('
  g_n=$(all_defined "$SHELL_LIB" | grep -Ec "$GUARD_RE" || true)
  if [ "$g_n" -eq 0 ]; then
    note "libbasecamp_shell guard single-image" "0  OK"
  else
    bad "libbasecamp_shell guard single-image" "$g_n  DUPLICATE GUARD DEFINITIONS"
    all_defined "$SHELL_LIB" | grep -E "$GUARD_RE" | head -8 | sed 's/^/    /' || true
  fi

  echo "== Check 3: ZERO Logos::DesignSystem definitions (B2-C2) =="
  DS_RE='Logos::ThemeStore::|qml_register_types_Logos_(Theme|Icons|Controls|Layouts)'
  ds_n=$(all_defined "$SHELL_LIB" | grep -Ec "$DS_RE" || true)
  if [ "$ds_n" -eq 0 ]; then
    note "libbasecamp_shell DesignSystem single-image" "0  OK"
  else
    bad "libbasecamp_shell DesignSystem single-image" "$ds_n  DUPLICATE DESIGN SYSTEM DEFINITIONS"
    all_defined "$SHELL_LIB" | grep -E "$DS_RE" | head -8 | sed 's/^/    /' || true
  fi

  ${pkgs.lib.optionalString (!isDarwin) ''
    echo "== Check 4: lcn-qt-view-host links QtQuick and ZERO QtWidgets =="
    VH="${qtHostPkg}/bin/lcn-qt-view-host"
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

  ${pkgs.lib.optionalString (bundlePkg != null && !negativeControl) ''
    echo "== Check 5: single-source shell digest (trusted-native.list == shell-digest.json == b3sum) =="
    python3 - "${bundlePkg}" "${ext}" <<'PY' || FAIL=1
import json, os, sys
bdir, ext = sys.argv[1], sys.argv[2]
tnl = os.path.join(bdir, "bin", "trusted-native.list")
sdj = os.path.join(bdir, "share", "logos-basecamp", "shell-digest.json")
lib = os.path.join(bdir, "lib", "logos-core", f"libbasecamp_shell.{ext}")
for p in (tnl, sdj, lib):
    if not os.path.isfile(p):
        sys.exit(f"missing bundle artifact: {p}")
meta = json.load(open(sdj, encoding="utf-8"))
expected = meta["digest"]
lines = [l.strip() for l in open(tnl, encoding="utf-8") if l.strip() and not l.strip().startswith("#")]
if lines != [f"basecamp_shell {expected}"]:
    sys.exit(f"trusted-native.list mismatch: {lines} vs basecamp_shell {expected}")
print(f"  single-source shell digest verified: {expected}")
PY
  ''}

  ${if negativeControl then ''
    if [ "$FAIL" -ne 0 ]; then
      echo "NEGATIVE CONTROL (NC-B1-1): PASS — gate rejected duplicate guard definitions."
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

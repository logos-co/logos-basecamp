# Logos Basecamp v2 Symbol Gate.
#
# INVARIANTS ENFORCED:
#   1. ZERO legacy core/SDK/QtRO symbols (`TokenManager`, `StoreRegistry`,
#      `LogosAPI`, `LogosAPIClient`, `logos_core_*`, `ViewModuleHost`,
#      `QRemoteObject*`) in ANY in-process image (`LogosBasecamp` + `plugins/main_ui/main_ui.*`).
#   2. ZERO Logos Core / SDK / LCN / Qt-bridge symbols (`logos::lcn::`,
#      `logos::sdk::`, `logos::qt::`, `LogosQmlBridge`) in `plugins/main_ui/main_ui.*`
#      — the UI shell plugin remains 100% Logos-symbol-free!
#   3. Non-vacuous anchor: `LogosBasecamp` itself MUST define `logos::lcn::`
#      symbols (proving `nm` + `c++filt` are reading real demangled symbols).
#   4. `negativeControl = true` plants `LogosBasecamp` (which defines `logos::lcn::`)
#      into `plugins/negative_control/main_ui.<ext>` and asserts the gate REJECTS it.
#   5. [G1159, G1162; q1 item 5 plan §9.10] logos-qt-host's guard library (`lcn::qt::`) is
#      in LogosBasecamp alone (one image per process): main_ui carries only the inline code
#      of its header-only target, LcnQt::guard_headers (the six-module refusal on the
#      shell's engines: RefusedModulesInterceptor.h and AllowedQtModules.h). Anchor:
#      LogosBasecamp defines `lcn::qt::` symbols.
{ pkgs, appPkg, negativeControl ? false }:

let
  isDarwin = pkgs.stdenv.isDarwin;
  tp = pkgs.stdenv.cc.targetPrefix;
  definedCmd = if isDarwin then "${tp}nm -gU" else "${tp}nm -D --defined-only";
  allDefinedCmd = if isDarwin then "${tp}nm -U" else "${tp}nm --defined-only";
  # [P2-C4]: scan ALL symbols including undefined (`U`) imports in shell plugins.
  allSymbolsCmd = if isDarwin then "${tp}nm -a" else "${tp}nm -D";
  totalCmd = if isDarwin then "${tp}nm -a" else "${tp}nm -D";
in
pkgs.runCommand "logos-basecamp-symbol-gate${pkgs.lib.optionalString negativeControl "-negative"}" {
  nativeBuildInputs = [ pkgs.coreutils pkgs.findutils pkgs.gnugrep pkgs.gnused ]
    ++ [ pkgs.stdenv.cc.bintools ];
} ''
  set -uo pipefail
  export LC_ALL=C

  LEGACY_RE='^(TokenManager|StoreRegistry|LogosAPI|LogosAPIClient|ViewModuleHost)::|logos_core_|QRemoteObject'
  LOGOS_HOST_RE='logos::(lcn|sdk|qt)::|LogosQmlBridge::|logos_runtime_|logos_route_|basecamp_bridge_|basecamp_view_|lcn::qt::'
  # The names LcnQt::guard_headers defines inline (invariant 5): removed from a line before
  # LOGOS_HOST_RE reads it, so a name of the library's next to them still counts.
  GUARD_HEADERS_RE='lcn::qt::sandbox::(detail::)?(RefusedModulesInterceptor|RefusedModulesHolder|refuseHandingModules|RefusedQtModule|refusedQtModules|refusedQtModuleAt|kRefusedQtModules|kAllowedQtModules|kViewImportableQtModules)([^A-Za-z0-9_]|$)'

  FAIL=0
  note() { printf '  %-56s %s\n' "$1" "$2"; }
  bad()  { FAIL=1; printf '  %-56s %s\n' "$1" "$2"; }

  resolve_image() {
    local f="$1" d b real
    d=$(dirname "$f"); b=$(basename "$f")
    for cand in "$d/.$b-wrapped" "$d/.$b"; do
      [ -e "$cand" ] && { printf '%s\n' "$cand"; return; }
    done
    if head -c2 "$f" 2>/dev/null | grep -q '#!'; then
      real=$(sed -nE 's/^exec "\$BINDIR\/([^"]+)".*/\1/p' "$f" | tail -1)
      [ -n "$real" ] && [ -e "$d/$real" ] && { printf '%s\n' "$d/$real"; return; }
    fi
    printf '%s\n' "$f"
  }

  names() { ${definedCmd} "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null | sed -E 's/^[0-9a-fA-F]+ [A-Za-z] //'; }
  all_names() { ${allDefinedCmd} "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null | sed -E 's/^[0-9a-fA-F]+ [A-Za-z] //'; }
  # Defined + undefined (`U`) imports across both symtab and dynsym ([P2-C4]).
  all_syms_including_undef() {
    {
      ${allSymbolsCmd} "$1" 2>/dev/null || true
      ${pkgs.lib.optionalString (!isDarwin) ''
        ${tp}nm "$1" 2>/dev/null || true
      ''}
    } | ${tp}c++filt 2>/dev/null \
      | sed -E 's/^[[:space:]0-9a-fA-F]*[A-Za-z][[:space:]]+_?//'
  }
  valid() {
    local t; t=$(${totalCmd} "$1" 2>/dev/null | wc -l | tr -d ' ')
    [ "''${t:-0}" -gt 0 ] || { bad "$(basename "$1")" "ERROR: nm read 0 symbols — vacuous"; return 1; }
  }

  ROOT=$TMPDIR/bundle
  mkdir -p "$ROOT"
  cp -R ${appPkg}/. "$ROOT"/ 2>/dev/null || true
  chmod -R u+w "$ROOT"

  HOST_BIN="$(resolve_image "$ROOT/bin/LogosBasecamp")"
  [ -e "$HOST_BIN" ] || { echo "FATAL: no bin/LogosBasecamp in bundle"; exit 1; }
  _ext="${if isDarwin then "dylib" else "so"}"
  QT_HOST_BIN=""
  SHELL_MOD=""
  if [ -e "$ROOT/bin/lcn-qt-host" ] && [ -e "$ROOT/lib/logos-core/libbasecamp_shell.$_ext" ]; then
    QT_HOST_BIN="$(resolve_image "$ROOT/bin/lcn-qt-host")"
    SHELL_MOD="$(resolve_image "$ROOT/lib/logos-core/libbasecamp_shell.$_ext")"
  fi

  ${pkgs.lib.optionalString negativeControl ''
    mkdir -p "$ROOT/plugins/negative_control"
    PLANT_SRC="${if isDarwin then "$HOST_BIN" else "\${SHELL_MOD:-$HOST_BIN}"}"
    cp "$PLANT_SRC" "$ROOT/plugins/negative_control/main_ui.$_ext"
    echo "NEGATIVE CONTROL: planted host/shell binary into plugins/negative_control/main_ui.$_ext; gate MUST reject."
  ''}

  SHELL_PLUGINS=()
  while IFS= read -r p; do [ -n "$p" ] && SHELL_PLUGINS+=("$(resolve_image "$p")"); done < <(
    find -L "$ROOT/plugins" -type f -name 'main_ui.*' 2>/dev/null | grep -Ev '\.(txt|json)$' || true)

  [ "''${#SHELL_PLUGINS[@]}" -gt 0 ] || { echo "FATAL: no main_ui plugin found"; exit 1; }

  echo "host binary   = ''${HOST_BIN#$ROOT/}"
  [ -n "$QT_HOST_BIN" ] && echo "qt host       = ''${QT_HOST_BIN#$ROOT/}"
  [ -n "$SHELL_MOD" ]   && echo "shell module  = ''${SHELL_MOD#$ROOT/}"
  printf 'shell plugins = '; for c in "''${SHELL_PLUGINS[@]}"; do printf '%s ' "''${c#$ROOT/}"; done; echo

  echo
  echo "== Anchor check: host/shell defines logos::lcn:: and lcn::qt:: symbols (non-vacuous) =="
  LCN_ANCHOR="''${SHELL_MOD:-$HOST_BIN}"
  QT_ANCHOR="''${QT_HOST_BIN:-$HOST_BIN}"
  valid "$LCN_ANCHOR"
  lcn_n=$(all_names "$LCN_ANCHOR" | grep -Ec 'logos::lcn::' || true)
  if [ "$lcn_n" -gt 0 ]; then note "$(basename "$LCN_ANCHOR") logos::lcn::" "$lcn_n  OK"
  else bad "$(basename "$LCN_ANCHOR") logos::lcn::" "0  EXPECTED > 0 (vacuous demangler?)"; fi

  valid "$QT_ANCHOR"
  qt_n=$(all_names "$QT_ANCHOR" | grep -Ec 'lcn::qt::(sandbox::)?(configure|installViewLog|trustDialog|refuseViewFolders)' || true)
  if [ "$qt_n" -gt 0 ]; then note "$(basename "$QT_ANCHOR") lcn::qt:: (the guard library)" "$qt_n  OK"
  else bad "$(basename "$QT_ANCHOR") lcn::qt:: (the guard library)" "0  EXPECTED > 0 (not linked?)"; fi

  echo
  echo "== Check 1: ZERO legacy symbols in any in-process image =="
  CHECK_IMGS=("$HOST_BIN" "''${SHELL_PLUGINS[@]}")
  [ -n "$QT_HOST_BIN" ] && CHECK_IMGS+=("$QT_HOST_BIN")
  [ -n "$SHELL_MOD" ]   && CHECK_IMGS+=("$SHELL_MOD")
  for img in "''${CHECK_IMGS[@]}"; do
    valid "$img" || continue
    n=$(names "$img" | grep -Ec "$LEGACY_RE" || true)
    if [ "$n" -eq 0 ]; then note "$(basename "$img") legacy" "0  OK"
    else bad "$(basename "$img") legacy" "$n  LEGACY SYMBOL LEAK"; (names "$img" | grep -E "$LEGACY_RE" | head -6 | sed 's/^/      /') || true; fi
  done

  echo
  echo "== Check 2: ZERO Logos runtime/SDK/bridge symbols (defined OR undefined imports) in main_ui =="
  for img in "''${SHELL_PLUGINS[@]}"; do
    valid "$img" || continue
    n=$(all_syms_including_undef "$img" | sed -E "s/$GUARD_HEADERS_RE/\3/g" | grep -Ec "$LOGOS_HOST_RE" || true)
    h=$(all_syms_including_undef "$img" | grep -Ec "$GUARD_HEADERS_RE" || true)
    if [ "$n" -eq 0 ]; then note "''${img#$ROOT/} logos-free" "0  OK ($h of LcnQt::guard_headers)"
    else bad "''${img#$ROOT/} logos-free" "$n  LOGOS SYMBOL LEAK INTO SHELL"; (all_syms_including_undef "$img" | sed -E "s/$GUARD_HEADERS_RE/\3/g" | grep -E "$LOGOS_HOST_RE" | head -6 | sed 's/^/      /') || true; fi
  done

  echo
  ${if negativeControl then ''
    if [ "$FAIL" -ne 0 ]; then
      echo "NEGATIVE CONTROL: PASS — the gate rejected Logos symbols in main_ui."
      mkdir -p $out; echo ok > $out/result; exit 0
    else
      echo "NEGATIVE CONTROL: FAIL — the gate ACCEPTED Logos symbols in main_ui."
      exit 1
    fi
  '' else ''
    if [ "$FAIL" -eq 0 ]; then
      echo "SYMBOL GATE: PASS"; mkdir -p $out; echo ok > $out/result; exit 0
    else
      echo "SYMBOL GATE: FAIL"; exit 1
    fi
  ''}
''

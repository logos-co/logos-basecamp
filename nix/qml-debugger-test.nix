# [q1 item 5 plan §9.9; Fable's plan review §6] Qt's QML debugger, and the preview service that is Qt
# 6.12's hot reload, never start in what Basecamp releases. Qt turns them on for the whole process when
# any code it links was built with QT_QML_DEBUG (qqmldebug.h), so this reads the released builds:
#   1. no image in `appPkgs` refers to Qt's debugging switch (QQmlDebuggingEnabler), the view host's
#      included (it starts only under Basecamp's compositor, so it is read, not run);
#   2. LogosBasecamp itself, started with -qmljsdebugger=port:<p>,block, says Qt ignores the flag
#      (qqmldebugconnector.cpp, at the first engine) and does not wait for a debugger.
# The port's own development reload (--qml-source, LOGOS_QML_HOT_RELOAD) is another thing: Basecamp's,
# off in a release, with each new engine checked (lcn/qt/QmlSandbox.h, refuseViewFolders).
{ pkgs, appPkg, appPkgs ? [ appPkg ], timeoutSec ? 60 }:

let
  isDarwin = pkgs.stdenv.isDarwin;
  tp = pkgs.stdenv.cc.targetPrefix;
  # Undefined references only: a bundled QtQml defines the switch itself.
  undefinedCmd = if isDarwin then "${tp}nm -u" else "${tp}nm -D -u";
in
pkgs.runCommand "logos-basecamp-qml-debugger-test" {
  nativeBuildInputs = [ pkgs.coreutils pkgs.findutils pkgs.gnugrep pkgs.stdenv.cc.bintools ]
    ++ pkgs.lib.optionals pkgs.stdenv.isLinux [
      pkgs.qt6.qtbase   # the offscreen platform plugin
      pkgs.libGL
      pkgs.libglvnd
    ];
} ''
  set -uo pipefail
  mkdir -p $out

  echo "== 1. No released image refers to Qt's QML debugging switch =="
  images=0
  bad=0
  for pkg in ${pkgs.lib.concatMapStringsSep " " toString appPkgs}; do
    while IFS= read -r -d "" f; do
      syms=$(${undefinedCmd} "$f" 2>/dev/null) || continue
      [ -n "$syms" ] || continue
      images=$((images + 1))
      if printf '%s\n' "$syms" | grep -q 'QQmlDebuggingEnabler'; then
        echo "  ''${f#$pkg/}: refers to QQmlDebuggingEnabler (built with QT_QML_DEBUG)"
        bad=1
      fi
    done < <(find "$pkg" -type f \( -perm -u+x -o -name '*.so' -o -name '*.so.*' -o -name '*.dylib' \) -print0)
  done
  echo "  $images images read"
  [ "$images" -gt 0 ] || { echo "no image read (vacuous)"; exit 1; }
  [ "$bad" -eq 0 ] || exit 1

  echo "== 2. LogosBasecamp ignores -qmljsdebugger =="
  export HOME=$TMPDIR/home
  mkdir -p "$HOME"
  export LOGOS_USER_DIR=$TMPDIR/app-data
  mkdir -p "$LOGOS_USER_DIR"
  # Never take over the machine's basecamp:// handler from a test (smoke-test.nix).
  export LOGOS_NO_SCHEME_REGISTER=1
  export QT_QPA_PLATFORM=offscreen
  export QT_FORCE_STDERR_LOGGING=1
  ${pkgs.lib.optionalString pkgs.stdenv.isLinux ''
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    export LD_LIBRARY_PATH="${pkgs.libGL}/lib:${pkgs.libglvnd}/lib''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  ''}
  log=$out/LogosBasecamp.log
  ${appPkg}/bin/LogosBasecamp -platform offscreen -qmljsdebugger=port:39917,block > "$log" 2>&1 &
  pid=$!
  seen=0
  for _ in $(seq 1 ${toString timeoutSec}); do
    if grep -q 'QML Debugger: Ignoring "-qmljsdebugger=port:39917,block"' "$log"; then seen=1; break; fi
    kill -0 "$pid" 2>/dev/null || break
    sleep 1
  done
  kill "$pid" 2>/dev/null || true
  sleep 1
  kill -9 "$pid" 2>/dev/null || true
  # The builder runs under set -e: a killed job's status is not this check's.
  wait "$pid" 2>/dev/null || true
  grep -n 'qmljsdebugger\|QML Debugger' "$log" || true
  if [ "$seen" -ne 1 ]; then
    echo "LogosBasecamp did not say Qt ignores -qmljsdebugger (debugging on, or no engine started):"
    tail -40 "$log"
    exit 1
  fi
  echo "QML debugger test: PASS"
''

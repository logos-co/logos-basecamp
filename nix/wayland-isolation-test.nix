# Linux Out-of-Process `WaylandProcessQmlSurface` + `basecamp-qml-host` Isolation Test
# (`nix/wayland-isolation-test.nix`, §1B.2):
#   - Subtest A: normal load over socketless `WAYLAND_SOCKET` (`wl_shm` software rendering,
#                zero filesystem Wayland sockets) + live heartbeat ping/pong,
#   - Subtest B: `SIGKILL` of `basecamp-qml-host` -> `surfaceCrashed` + clean recovery,
#   - Subtest C: hostile QML `while(true){}` -> parent event loop stays < 100 ms latency,
#                2-second watchdog detects hang (`surfaceHung`), kills child, zero orphans!
#   - Subtest D: the gate (view-host confinement plan §5.2, G1065): `tests/sandbox/evil_app/FileReach.qml`
#                in the host confined by core's entry: every write and the read outside refused,
#   - Subtest E: the gate's control: the same host unconfined (a test-only build) writes them all,
#   - Subtest F: the gate's XmlListModel read, refused at its import in the confined host.
#   - Subtest G: a person types a dead-key sequence into a view importing Logos.Theme and
#                Logos.Controls, in the confined host.
#   - Subtest R: a view's own `Window` is never shown: the host's guard refuses it, and with a
#                test-only host without the guard the compositor closes the second toplevel unshown.
#
# Every host here confines itself (core's `view-host-sandbox`, a Landlock ABI of 3 or more): where it
# cannot, the suite fails; nothing is skipped.
#
# The output is also the harness for the view-host confinement plan's measured run (§2.8) and its
# gate (§5.2): `bin/wayland-isolation-harness [subtest]` runs the test binary outside a Nix build,
# with the host at `libexec/basecamp-qml-host` unless `BASECAMP_QML_HOST_BIN` names another (a
# wrapper that runs it under strace, or with a shim), and a throwaway HOME.
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, logosDesignSystem
, lcnQtGuard  # [G1159] logos-qt-host's guard library (LcnQt::guard)
, viewHostSandbox ? null
}:

common.stdenv.mkDerivation {
  pname = "logos-basecamp-wayland-isolation-test";
  version = "0.0.0";

  inherit src;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.pkg-config
    pkgs.qt6.wrapQtAppsHook
  ];
  buildInputs = [
    pkgs.qt6.qtbase
    pkgs.qt6.qtdeclarative
    pkgs.qt6.qtwayland
    pkgs.qt6.qtsvg
    pkgs.wayland
    pkgs.fontconfig
    pkgs.freetype
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
    lcnQtGuard
    logosDesignSystem
   ] ++ pkgs.lib.optional (viewHostSandbox != null) viewHostSandbox;

  dontUseCmakeConfigure = true;
  dontWrapQtApps = true;

  buildPhase = ''
    runHook preBuild
    cmake -S tests/wayland_isolation -B build-wayland-isolation -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${logosDesignSystem};${lcnQtGuard}"
    cmake --build build-wayland-isolation
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export QT_QPA_PLATFORM=offscreen
    export QT_QUICK_BACKEND=software
    export BASECAMP_QML_HOST_BIN="$(pwd)/build-wayland-isolation/qml_host/basecamp-qml-host"
    export BASECAMP_QML_HOST_CONTROL_BIN="$(pwd)/build-wayland-isolation/qml_host/basecamp-qml-host-unconfined-control"
    export BASECAMP_QML_HOST_OPENER_BIN="$(pwd)/build-wayland-isolation/qml_host/basecamp-qml-host-qt-opener"
    export BASECAMP_QML_HOST_NO_GUARD_BIN="$(pwd)/build-wayland-isolation/qml_host/basecamp-qml-host-no-window-guard"
    export HOME="$TMPDIR/home"
    export XDG_CACHE_HOME="$TMPDIR/cache"
    export FONTCONFIG_FILE="${pkgs.fontconfig.out}/etc/fonts/fonts.conf"
    mkdir -p "$HOME" "$XDG_CACHE_HOME"
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}:${pkgs.qt6.qtwayland}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    export QML2_IMPORT_PATH="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml:${pkgs.qt6.qtwayland}/lib/qt-6/qml"

    test -x "$BASECAMP_QML_HOST_BIN" || { echo "FATAL: basecamp-qml-host missing" >&2; exit 1; }
    test -x "$BASECAMP_QML_HOST_CONTROL_BIN" || { echo "FATAL: the control host missing" >&2; exit 1; }
    test -x "$BASECAMP_QML_HOST_OPENER_BIN" || { echo "FATAL: the Qt-opener host missing" >&2; exit 1; }
    test -x "$BASECAMP_QML_HOST_NO_GUARD_BIN" || { echo "FATAL: the host without its window guard missing" >&2; exit 1; }
    ctest --test-dir build-wayland-isolation --output-on-failure -V
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out/bin $out/libexec $out/share/evil_app
    echo "wayland out-of-process isolation test passed" > $out/result.txt
    install -m 0755 build-wayland-isolation/wayland_isolation_test $out/libexec/wayland_isolation_test
    install -m 0755 build-wayland-isolation/qml_host/basecamp-qml-host $out/libexec/basecamp-qml-host
    install -m 0755 build-wayland-isolation/qml_host/basecamp-qml-host-unconfined-control \
      $out/libexec/basecamp-qml-host-unconfined-control
    install -m 0755 build-wayland-isolation/qml_host/basecamp-qml-host-qt-opener \
      $out/libexec/basecamp-qml-host-qt-opener
    install -m 0755 build-wayland-isolation/qml_host/basecamp-qml-host-no-window-guard \
      $out/libexec/basecamp-qml-host-no-window-guard
    install -m 0644 tests/sandbox/evil_app/FileReach.qml $out/share/evil_app/FileReach.qml
    install -m 0644 -D -t $out/share/evil_app/reach tests/sandbox/evil_app/reach/*
    install -m 0644 tests/sandbox/evil_app/XmlReach.qml $out/share/evil_app/XmlReach.qml
    install -m 0644 tests/sandbox/evil_app/Typing.qml $out/share/evil_app/Typing.qml
    install -m 0644 tests/sandbox/evil_app/LogosReach.qml $out/share/evil_app/LogosReach.qml
    install -m 0644 tests/wayland_isolation/host_resources.txt $out/share/host_resources.txt
    cat > $out/bin/wayland-isolation-harness <<EOF
    #!${pkgs.runtimeShell}
    # The wayland isolation test outside a Nix build, as its check phase runs it: the gate (§5.2)
    # on this machine's kernel. Arguments go to QtTest (a subtest name, -v2, ...).
    set -u
    export QT_QPA_PLATFORM=offscreen
    export QT_QUICK_BACKEND=software
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}:${pkgs.qt6.qtwayland}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    export QML2_IMPORT_PATH="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml:${pkgs.qt6.qtwayland}/lib/qt-6/qml"
    export FONTCONFIG_FILE="${pkgs.fontconfig.out}/etc/fonts/fonts.conf"
    export BASECAMP_EVIL_APP_DIR="$out/share/evil_app"
    export BASECAMP_HOST_RESOURCES_FILE="$out/share/host_resources.txt"
    export BASECAMP_QML_HOST_BIN="\''${BASECAMP_QML_HOST_BIN:-$out/libexec/basecamp-qml-host}"
    export BASECAMP_QML_HOST_CONTROL_BIN="\''${BASECAMP_QML_HOST_CONTROL_BIN:-$out/libexec/basecamp-qml-host-unconfined-control}"
    export BASECAMP_QML_HOST_OPENER_BIN="\''${BASECAMP_QML_HOST_OPENER_BIN:-$out/libexec/basecamp-qml-host-qt-opener}"
    export BASECAMP_QML_HOST_NO_GUARD_BIN="\''${BASECAMP_QML_HOST_NO_GUARD_BIN:-$out/libexec/basecamp-qml-host-no-window-guard}"
    home=\$(mktemp -d)
    trap 'rm -rf "\$home"' EXIT
    export HOME="\$home" XDG_CACHE_HOME="\$home/cache" XDG_DATA_HOME="\$home/data" XDG_CONFIG_HOME="\$home/config"
    "$out/libexec/wayland_isolation_test" "\$@"
    EOF
    chmod 0755 $out/bin/wayland-isolation-harness
    runHook postInstall
  '';
}

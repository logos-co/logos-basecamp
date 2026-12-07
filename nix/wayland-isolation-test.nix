# Linux Out-of-Process `WaylandProcessQmlSurface` + `basecamp-qml-host` Isolation Test
# (`nix/wayland-isolation-test.nix`, §1B.2):
#   - Subtest A: normal load over socketless `WAYLAND_SOCKET` (`wl_shm` software rendering,
#                zero filesystem Wayland sockets) + live heartbeat ping/pong,
#   - Subtest B: `SIGKILL` of `basecamp-qml-host` -> `surfaceCrashed` + clean recovery,
#   - Subtest C: hostile QML `while(true){}` -> parent event loop stays < 100 ms latency,
#                2-second watchdog detects hang (`surfaceHung`), kills child, zero orphans!
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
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
    pkgs.wayland
    pkgs.fontconfig
    pkgs.freetype
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
  ];

  dontUseCmakeConfigure = true;
  dontWrapQtApps = true;

  buildPhase = ''
    runHook preBuild
    cmake -S tests/wayland_isolation -B build-wayland-isolation -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime}"
    cmake --build build-wayland-isolation
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export QT_QPA_PLATFORM=offscreen
    export QT_QUICK_BACKEND=software
    export BASECAMP_QML_HOST_SANDBOX=1
    export BASECAMP_QML_HOST_BIN="$(pwd)/build-wayland-isolation/qml_host/basecamp-qml-host"
    export HOME="$TMPDIR/home"
    export XDG_CACHE_HOME="$TMPDIR/cache"
    export FONTCONFIG_FILE="${pkgs.fontconfig.out}/etc/fonts/fonts.conf"
    mkdir -p "$HOME" "$XDG_CACHE_HOME"
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}:${pkgs.qt6.qtwayland}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    export QML2_IMPORT_PATH="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml:${pkgs.qt6.qtwayland}/lib/qt-6/qml"

    test -x "$BASECAMP_QML_HOST_BIN" || { echo "FATAL: basecamp-qml-host missing" >&2; exit 1; }
    ctest --test-dir build-wayland-isolation --output-on-failure -V
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    echo "wayland out-of-process isolation test passed" > $out/result.txt
    runHook postInstall
  '';
}

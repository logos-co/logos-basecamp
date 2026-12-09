# Live headless integration test booting a real logosd (ui_views: basecamp_view's
# basecamp_shell, lcn_call + logos_package_manager + lcn_local_store + https_fetch_module +
# intents_module) and driving LcnCoreRuntime in Managed Spawn + External Attach modes,
# then asserting zero orphan logos-module-host processes on shutdown.
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, logosdPkg
, logosctlPkg
, httpsFetchModule
, intentsModule
}:

let
  isDarwin = common.stdenv.hostPlatform.isDarwin;
  ext = if isDarwin then "dylib" else "so";
in
common.stdenv.mkDerivation {
  pname = "logos-basecamp-live-daemon-test";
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
    pkgs.icu
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
    basecampInstallerCommon
  ];

  dontUseCmakeConfigure = true;

  buildPhase = ''
    runHook preBuild
    export MACOSX_DEPLOYMENT_TARGET=12.0
    cmake -S tests/live_daemon -B build-live-daemon -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon}"
    cmake --build build-live-daemon
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export QT_QPA_PLATFORM=offscreen
    export HOME="$TMPDIR/home"
    export XDG_CACHE_HOME="$TMPDIR/cache"
    mkdir -p "$HOME" "$XDG_CACHE_HOME"
    ${pkgs.lib.optionalString pkgs.stdenv.isLinux ''
      export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    ''}
    # Stage binaries & companion modules into $TMPDIR so they are owned by the current
    # builder UID inside Linux user-namespace Nix sandboxes (logosd rejects artifacts/
    # module_host owned by nobody/65534).
    STAGE="$TMPDIR/lcn-stage"
    mkdir -p "$STAGE/bin" "$STAGE/libexec/logos-core" "$STAGE/lib/logos-core"
    cp -L "${logosdPkg}/bin/logosd" "$STAGE/bin/logosd"
    cp -L "${logosctlPkg}/bin/logosctl" "$STAGE/bin/logosctl"
    cp -L "${logosdPkg}/libexec/logos-core/logos-module-host" "$STAGE/libexec/logos-core/logos-module-host"
    cp -L "${logosdPkg}/lib/logos-core/libbasecamp_view.${ext}" "$STAGE/lib/logos-core/"
    cp -L "${logosdPkg}/lib/logos-core/liblogos_package_manager.${ext}" "$STAGE/lib/logos-core/"
    cp -L "${logosdPkg}/lib/logos-core/liblcn_local_store.${ext}" "$STAGE/lib/logos-core/"
    if [ -f "${logosdPkg}/lib/logos-core/liblcn_call.${ext}" ]; then
      cp -L "${logosdPkg}/lib/logos-core/liblcn_call.${ext}" "$STAGE/lib/logos-core/"
    fi
    cp -L "${httpsFetchModule}/lib/liblogos_https_fetch_module.${ext}" "$STAGE/lib/logos-core/"
    cp -L "${intentsModule}/lib/liblogos_intents_module.${ext}" "$STAGE/lib/logos-core/"
    chmod 0755 "$STAGE/bin/logosd" "$STAGE/bin/logosctl" "$STAGE/libexec/logos-core/logos-module-host"
    chmod 0644 "$STAGE/lib/logos-core/"*

    export TEST_LOGOSD_BIN="$STAGE/bin/logosd"
    export TEST_LOGOSCTL_BIN="$STAGE/bin/logosctl"
    export TEST_MODULE_HOST_BIN="$STAGE/libexec/logos-core/logos-module-host"
    export TEST_VIEW_LIB="$STAGE/lib/logos-core/libbasecamp_view.${ext}"
    export TEST_PM_LIB="$STAGE/lib/logos-core/liblogos_package_manager.${ext}"
    export TEST_LOCAL_STORE_LIB="$STAGE/lib/logos-core/liblcn_local_store.${ext}"
    export TEST_HTTPS_FETCH_LIB="$STAGE/lib/logos-core/liblogos_https_fetch_module.${ext}"
    export TEST_INTENTS_LIB="$STAGE/lib/logos-core/liblogos_intents_module.${ext}"
    ctest --test-dir build-live-daemon --output-on-failure -V
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    echo "live logosd integration test passed" > $out/result.txt
    runHook postInstall
  '';
}

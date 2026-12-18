# Live headless integration test booting a real logosd (ui_views: basecamp_view's
# basecamp_shell, lcn_call + logos_package_manager + lcn_local_store + https_fetch_module +
# intents_module) and driving LcnCoreRuntime in Managed Spawn + External Attach modes,
# then asserting zero orphan logos-module-host processes on shutdown.
#
# The two-app case ([G967 on], G980-G983): two UI app packages (openmetrics-ui and
# logos-delivery-demo, as built by their repos) signed here by a test key, put in the
# managed node's local store with `lcn-pkg repo-sync`, installed and created with
# `logosctl`, each paired with its own view instance by logosd.
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard  # [G1159] logos-qt-host's guard library (LcnQt::guard)
, lcnQtHost
, lcnViewKit
, logosdPkg
, logosctlPkg
, lcnPkg
, httpsFetchModule
, intentsModule
, appOpenmetricsUi
, appDeliveryDemo
, builtInApps ? [ ]
, viewHostSandbox ? null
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
    pkgs.jq
    lcnPkg
  ];
  buildInputs = [
    pkgs.qt6.qtbase
    pkgs.qt6.qtdeclarative
    pkgs.icu
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
    basecampInstallerCommon
    lcnQtGuard
    lcnQtHost
    lcnViewKit
   ] ++ pkgs.lib.optional (viewHostSandbox != null) viewHostSandbox;

  dontUseCmakeConfigure = true;

  buildPhase = ''
    runHook preBuild
    export MACOSX_DEPLOYMENT_TARGET=14.4
    cmake -S tests/live_daemon -B build-live-daemon -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${lcnQtGuard}" \
      -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
      -DLCN_VIEW_KIT_DIR="${lcnViewKit}"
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
    # G985: the module's declaration, when its package carries one.
    if [ -f "${intentsModule}/share/logos-core/configuration-declaration.cbor" ]; then
      export TEST_INTENTS_CONFIG_DECL="${intentsModule}/share/logos-core/configuration-declaration.cbor"
    fi
    if [ -f "${intentsModule}/intents_module.lcnbd" ]; then
      export TEST_INTENTS_LCNBD="${intentsModule}/intents_module.lcnbd"
      export TEST_INTENTS_ROOT="${intentsModule}/intents_module.root"
    fi

    # The two-app case: the apps' staged packages, signed by a key made here (its anchor is
    # added offline by the test), and a catalog of both in local-store layout.
    APPS="$TMPDIR/two-apps"
    mkdir -p "$APPS/repo" "$APPS/objects"
    SIGNER_PUB="$(lcn-pkg keygen --out:"$APPS/signer.key" | tail -n 1 | awk '{print $NF}')"
    for drv in ${appOpenmetricsUi} ${appDeliveryDemo}; do
      test -f "$drv/staged/manifest.cbor" || { echo "FATAL: $drv has no staged manifest" >&2; exit 1; }
      name="$(basename "$drv")"
      lcn-pkg sign "$drv/staged/manifest.cbor" --kid:bc-live-two-apps --key:"$APPS/signer.key" \
        --out:"$APPS/$name.cose"
      lcn-pkg lgx pack --manifest:"$drv/staged/manifest.cbor" --cose:"$APPS/$name.cose" \
        --variants:"$drv/staged/variants" --out:"$APPS/repo/$name.lgx"
    done
    lcn-pkg repo-sync --dir:"$APPS/repo" --storage:local --sequence:2 \
      --objects-dir:"$APPS/objects" --out:"$APPS/catalog.cbor" --json > "$APPS/catalog.json"
    cat "$APPS/catalog.json"
    export TEST_APPS_OBJECTS="$APPS/objects"
    export TEST_APPS_CATALOG_HEX="$(jq -r .digest "$APPS/catalog.json")"
    test ''${#TEST_APPS_CATALOG_HEX} -eq 64 || { echo "FATAL: no catalog digest" >&2; exit 1; }
    export TEST_APPS_SIGNER_KID="bc-live-two-apps"
    export TEST_APPS_SIGNER_PUB="$SIGNER_PUB"
    export TEST_APP_A="openmetrics-ui" TEST_APP_A_MODULE="openmetrics_ui_backend"
    export TEST_APP_A_LCNBD="$(find ${appOpenmetricsUi}/staged/variants -name 'openmetrics_ui_backend.lcnbd' | head -n 1)"
    export TEST_APP_B="logos-delivery-demo" TEST_APP_B_MODULE="delivery_demo_backend"
    export TEST_APP_B_LCNBD="$(find ${appDeliveryDemo}/staged/variants -name 'delivery_demo_backend.lcnbd' | head -n 1)"
    for v in A B; do
      eval "n=\$TEST_APP_$v"
      ver="$(jq -r --arg p "$n" '.entries[] | select(.package == $p) | .version' "$APPS/catalog.json")"
      test -n "$ver" || { echo "FATAL: $n is not in the catalog" >&2; exit 1; }
      export "TEST_APP_''${v}_VERSION=$ver"
    done
    # G984: the built-in apps as the bundle stages them (plugins/<app>/ui/<backend>.lcnbd and
    # lib/logos-core/lib<backend>.<ext>), for the configured pairs' case.
    export TEST_BUILTIN_APPS="${pkgs.lib.concatStringsSep ":" (map toString builtInApps)}"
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

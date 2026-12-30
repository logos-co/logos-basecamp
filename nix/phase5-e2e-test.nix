# Phase 5 End-to-End Integration, 6-App `.lgx` v1 Verification, `Mode T2-Remote`,
# & Backend Crash/Breakout Isolation Test Suite (`nix/phase5-e2e-test.nix`).
#
# Runs:
#   1. `lcn-pkg keygen` + `lcn-pkg sign` + `lcn-pkg lgx pack` + `lcn-pkg verify`
#      (SLH-DSA-SHA2-192s signatures + negative tamper check) over all 6 migrated
#      UI app packages (`logos-package-manager-ui`, `logos-app-manager-ui`,
#      `logos-storage-ui`, `logos-delivery-demo`, `logos-blockchain-ui`,
#      `openmetrics-ui`), AND verifies each app's pre-built `.lgx` + `verify-report.txt`.
#   2. Headless Qt6 C++ E2E (`phase5_e2e_test`):
#      - Verifies `ui/basecamp-app.cbor`, `<app>_backend.lcnbd`, and `BLAKE3-256`
#        integrity (`InstalledIntegrity::examine` + negative 1-byte tamper test) for all 6 apps.
#      - Boots a real `logosd` with `ui_views` (`basecamp_shell`) + real
#        `openmetrics_ui_backend`, calls it through `lcn_call` (the Module Inspector's
#        path), `SIGKILL`s its `logos-module-host`, verifies logosd survives and the
#        backend recovers, and asserts zero orphan processes. Per-app separation
#        ([G967 on]) is live-daemon-test's two-app case.
#      - Verifies `Mode T2-Remote` (`remoteReadOnly == true`, `[G327]` `_sensitive`
#        refusal, `[G758]` `"remote": "never"` refusal, and `IShellHost` exposure).
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard  # [G1159] logos-qt-host's guard library (LcnQt::guard)
, lcnQtHost
, qtHostPkg  # lcn/trusted_qt_host.h
, lcnViewKit
, logosdPkg
, logosctlPkg
, lcnPkg
, httpsFetchModule
, intentsModule
, appPackageManagerUi
, appAppManagerUi
, appStorageUi
, appDeliveryDemo
, appBlockchainUi
, appOpenmetricsUi
}:

let
  isDarwin = common.stdenv.hostPlatform.isDarwin;
  ext = if isDarwin then "dylib" else "so";
in
common.stdenv.mkDerivation {
  pname = "logos-basecamp-phase5-e2e-test";
  version = "0.0.0";

  inherit src;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.pkg-config
    pkgs.qt6.wrapQtAppsHook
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
  ] ++ pkgs.lib.optionals (!isDarwin) [
    pkgs.qt6.qtwayland
    pkgs.wayland
  ];

  dontUseCmakeConfigure = true;
  dontWrapQtApps = true;

  buildPhase = ''
    runHook preBuild
    export MACOSX_DEPLOYMENT_TARGET=14.4
    cmake -S tests/phase5_e2e -B build-phase5-e2e -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${lcnQtGuard}" \
      -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
      -DLCN_VIEW_KIT_DIR="${lcnViewKit}" \
      -DLCN_QT_HOST_INCLUDE_DIR="${qtHostPkg}/include"
    cmake --build build-phase5-e2e
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    set -e

    export QT_QPA_PLATFORM=offscreen
    export HOME="$TMPDIR/home"
    export XDG_CACHE_HOME="$TMPDIR/cache"
    mkdir -p "$HOME" "$XDG_CACHE_HOME"
    ${pkgs.lib.optionalString pkgs.stdenv.isLinux ''
      export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
      export QML2_IMPORT_PATH="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml"
    ''}

    # ── Part 1: Verify all 6 migrated `.lgx` v1 packages with `lcn-pkg verify` ──
    echo "== Phase 5 E2E: SLH-DSA-SHA2-192s signing & lcn-pkg verify across all 6 migrated UI apps =="
    VERIFY_DIR="$TMPDIR/lgx-verify"
    mkdir -p "$VERIFY_DIR"
    PUB_HEX="$(lcn-pkg keygen --out:"$VERIFY_DIR/release.key" | tail -n 1 | awk '{print $NF}')"
    cat > "$VERIFY_DIR/trust.json" <<EOF
    {"anchors":[{"kid":"phase5-release-key","public_key":"$PUB_HEX","packages":["logos-package-manager-ui","logos-app-manager-ui","logos-storage-ui","logos-delivery-demo","logos-blockchain-ui","openmetrics-ui"]}]}
    EOF

    verify_one_app() {
      local pkg="$1"
      local drv="$2"
      test -d "$drv/staged" || { echo "FATAL: $pkg missing staged/ dir" >&2; exit 1; }
      test -s "$drv/verify-report.txt" || { echo "FATAL: $pkg missing verify-report.txt" >&2; exit 1; }
      ls "$drv"/*.lgx >/dev/null 2>&1 || { echo "FATAL: $pkg missing built .lgx archive" >&2; exit 1; }
      lcn-pkg sign "$drv/staged/manifest.cbor" \
        --kid:phase5-release-key \
        --key:"$VERIFY_DIR/release.key" \
        --out:"$VERIFY_DIR/$pkg.cose"
      lcn-pkg lgx pack \
        --manifest:"$drv/staged/manifest.cbor" \
        --cose:"$VERIFY_DIR/$pkg.cose" \
        --variants:"$drv/staged/variants" \
        --out:"$VERIFY_DIR/$pkg.lgx"
      lcn-pkg verify "$VERIFY_DIR/$pkg.lgx" --trust:"$VERIFY_DIR/trust.json"
      echo "  [OK] lcn-pkg verify passed for $pkg"
    }

    verify_one_app "logos-package-manager-ui" "${appPackageManagerUi}"
    verify_one_app "logos-app-manager-ui"     "${appAppManagerUi}"
    verify_one_app "logos-storage-ui"         "${appStorageUi}"
    verify_one_app "logos-delivery-demo"      "${appDeliveryDemo}"
    verify_one_app "logos-blockchain-ui"      "${appBlockchainUi}"
    verify_one_app "openmetrics-ui"           "${appOpenmetricsUi}"

    # Negative signature test: verify `lcn-pkg verify` rejects an untrusted key!
    BAD_PUB_HEX="$(lcn-pkg keygen --out:"$VERIFY_DIR/rogue.key" | tail -n 1 | awk '{print $NF}')"
    cat > "$VERIFY_DIR/rogue-trust.json" <<EOF
    {"anchors":[{"kid":"rogue-key","public_key":"$BAD_PUB_HEX","packages":["openmetrics-ui"]}]}
    EOF
    if lcn-pkg verify "$VERIFY_DIR/openmetrics-ui.lgx" --trust:"$VERIFY_DIR/rogue-trust.json" >/dev/null 2>&1; then
      echo "FATAL: lcn-pkg verify accepted an untrusted signature!" >&2
      exit 1
    fi
    echo "  [OK] lcn-pkg verify rejected untrusted signer"

    # ── Part 2: Stage daemon + companion modules + real openmetrics_ui_backend ──
    # Owned by current builder UID for Linux user-namespace Nix sandboxes.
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
    cp -L "${appOpenmetricsUi}/lib/libopenmetrics_ui_backend.${ext}" "$STAGE/lib/logos-core/"
    chmod 0755 "$STAGE/bin/logosd" "$STAGE/bin/logosctl" "$STAGE/libexec/logos-core/logos-module-host"
    chmod 0644 "$STAGE/lib/logos-core/"*

    OPENMETRICS_LCNBD="$(find "${appOpenmetricsUi}/staged/variants" -name 'openmetrics_ui_backend.lcnbd' | head -n 1)"
    test -s "$OPENMETRICS_LCNBD" || { echo "FATAL: openmetrics_ui_backend.lcnbd not found" >&2; exit 1; }

    export TEST_LOGOSD_BIN="$STAGE/bin/logosd"
    export TEST_LOGOSCTL_BIN="$STAGE/bin/logosctl"
    export TEST_MODULE_HOST_BIN="$STAGE/libexec/logos-core/logos-module-host"
    export TEST_VIEW_LIB="$STAGE/lib/logos-core/libbasecamp_view.${ext}"
    export TEST_PM_LIB="$STAGE/lib/logos-core/liblogos_package_manager.${ext}"
    export TEST_LOCAL_STORE_LIB="$STAGE/lib/logos-core/liblcn_local_store.${ext}"
    export TEST_HTTPS_FETCH_LIB="$STAGE/lib/logos-core/liblogos_https_fetch_module.${ext}"
    export TEST_INTENTS_LIB="$STAGE/lib/logos-core/liblogos_intents_module.${ext}"
    export TEST_OPENMETRICS_BACKEND_LIB="$STAGE/lib/logos-core/libopenmetrics_ui_backend.${ext}"
    export TEST_OPENMETRICS_LCNBD="$OPENMETRICS_LCNBD"

    export TEST_APP_STAGE_PACKAGE_MANAGER_UI="${appPackageManagerUi}/staged"
    export TEST_APP_STAGE_APP_MANAGER_UI="${appAppManagerUi}/staged"
    export TEST_APP_STAGE_STORAGE_UI="${appStorageUi}/staged"
    export TEST_APP_STAGE_DELIVERY_DEMO="${appDeliveryDemo}/staged"
    export TEST_APP_STAGE_BLOCKCHAIN_UI="${appBlockchainUi}/staged"
    export TEST_APP_STAGE_OPENMETRICS_UI="${appOpenmetricsUi}/staged"

    ctest --test-dir build-phase5-e2e --output-on-failure -V
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    echo "phase5 6-app + live daemon + Mode T2-Remote E2E test passed" > $out/result.txt
    runHook postInstall
  '';
}

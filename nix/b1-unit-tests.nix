# Builds & runs the Phase 5 B1 unit test suite (`tst_link_activation`, `tst_consent_prompt`,
# `tst_trusted_dialogs`, `tst_view_verifier`, `tst_shell_qml_compliance`).
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard
, lcnRouteKeeper
, routeKeeperTests  # qt-host's mock of the Runtime
, lcnQtHost
, lcnViewKit
, lcnPkg
, lcnQtEmbed
, qtHostPkg
, ownRulesReader
, logosctlPkg
, logosdPkg
}:

let
  stdenv = common.stdenv;
  isLinux = stdenv.hostPlatform.isLinux;

  q5Fixture = import ./view-package-fixture.nix { inherit pkgs lcnViewKit lcnPkg; };
in
stdenv.mkDerivation {
  pname = "logos-basecamp-b1-unit-tests";
  version = common.version;

  inherit src;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.pkg-config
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
    lcnRouteKeeper
    lcnQtHost
    lcnViewKit
    lcnQtEmbed
    qtHostPkg
  ] ++ pkgs.lib.optionals isLinux [
    pkgs.qt6.qtwayland
    pkgs.wayland
    pkgs.libxkbcommon
  ];

  dontUseCmakeConfigure = true;
  dontWrapQtApps = true;

  buildPhase = ''
    runHook preBuild
    export MACOSX_DEPLOYMENT_TARGET=14.4
    cmake -S tests/b1 -B build-b1-tests -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${lcnQtGuard};${lcnRouteKeeper};${qtHostPkg};${lcnQtEmbed}" \
      -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
      -DLCN_VIEW_KIT_DIR="${lcnViewKit}" \
      -DLCN_QT_HOST_INCLUDE_DIR="${qtHostPkg}/include" \
      -DLCN_ROUTE_KEEPER_TESTS="${routeKeeperTests}"
    cmake --build build-b1-tests
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export QT_QPA_PLATFORM=offscreen
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    export LCN_QT_QML_DIR="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml"
    export QML_IMPORT_PATH=""
    export QML2_IMPORT_PATH=""
    export BASECAMP_SOURCE_DIR="$(pwd)"
    export BASECAMP_TEST_Q5_STAGE_DIR="${q5Fixture}/stage"
    export BASECAMP_TEST_OWN_RULES_READER="${ownRulesReader}/bin/own-rules-reader"
    export BASECAMP_TEST_LOGOSCTL="${logosctlPkg}/bin/logosctl"
    export BASECAMP_TEST_LCNBD="${logosdPkg}/share/logos-core/lcn_local_store/lcn_local_store.lcnbd"
    export BASECAMP_TEST_QT_VIEW_DECL_CBOR="${q5Fixture}/qt_view_config.decl.cbor"
    ctest --test-dir build-b1-tests --output-on-failure
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p "$out"
    echo "b1 unit tests passed" > "$out/result.txt"
    runHook postInstall
  '';
}

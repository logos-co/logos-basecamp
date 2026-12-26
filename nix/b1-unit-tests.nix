# Builds & runs the Phase 5 B1 unit test suite (`tst_link_activation`, `tst_consent_prompt`,
# `tst_trusted_dialogs`, `tst_view_verifier`, `tst_shell_qml_compliance`).
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, basecampInstallerCommon
, lcnQtGuard
, lcnRouteKeeper
, routeKeeperTests  # qt-host's mock of the Runtime
, lcnQtHost
, lcnViewKit
, lcnPkg
, lcnQtEmbed
, qtHostPkg
}:

let
  stdenv = common.stdenv;
  isLinux = stdenv.hostPlatform.isLinux;

  # Generate a REAL format-1 Q5 view package fixture via `lcn-view-kit stage` + `lcn-pkg manifest build`!
  q5Fixture = pkgs.runCommand "b1-q5-test-view-fixture" {
    nativeBuildInputs = [ lcnViewKit lcnPkg ];
  } ''
    set -euo pipefail
    mkdir -p "$TMPDIR/qml" "$out/stage"
    cat > "$TMPDIR/qml/Main.qml" <<'EOF'
import QtQuick
import QtQuick.Layouts

Rectangle {
    width: 320
    height: 200
    color: "#2244aa"
    Text {
        anchors.centerIn: parent
        text: "B1 Probe View"
        color: "#ffffff"
    }
}
EOF
    lcn-view-kit config-decl \
      --schema "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
      --out "$out/qt_view_config.decl.cbor"

    lcn-view-kit stage \
      --package b1_probe_app \
      --version 1.0.0 \
      --module b1_probe_view \
      --qml-dir "$TMPDIR/qml" \
      --entry Main.qml \
      --title "B1 Probe View" \
      --stub-format 1 \
      --schema-cddl "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
      --out "$out/stage"

    lcn-pkg manifest build "$out/stage/manifest.edn" \
      --variants:"$out/stage/variants" \
      --out:"$out/stage/manifest.cbor"
  '';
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
  ];

  dontUseCmakeConfigure = true;
  dontWrapQtApps = true;

  buildPhase = ''
    runHook preBuild
    export MACOSX_DEPLOYMENT_TARGET=14.4
    cmake -S tests/b1 -B build-b1-tests -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${basecampInstallerCommon};${lcnQtGuard};${lcnRouteKeeper};${qtHostPkg};${lcnQtEmbed}" \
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

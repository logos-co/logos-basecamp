{ pkgs, common, src, logosSdkCpp, logosViewModule, logosViewModuleRuntime, basecampInstallerCommon, logosDesignSystem, lcnCommon
, lcnQtGuard  # [G1159] logos-qt-host's guard library (LcnQt::guard)
, qtHostPkg ? null  # [B1] include/lcn/trusted_qt_host.h
# installed_app_folders_test's real files: a built-in app as the bundle has it (mkEmbeddedUiApp's output)
# and the same app's package (its staged/ variants), with the app's id.
, builtInApp, uiPackage, builtInAppId
}:

let
  # The contract of view_surface_host_test's O1 row (QML surface design §3.9), described as an app's
  # contract is, by lcn-common.
  o1Contract = pkgs.runCommand "basecamp-o1-contract" { nativeBuildInputs = [ lcnCommon ]; } ''
    mkdir -p $out
    lcn-common describe --out:$out ${../tests/fixtures/contracts/o1_shown.cddl} >/dev/null
    test -s $out/o1_shown_backend.lcnbd
  '';
in
common.stdenv.mkDerivation {
  pname = "logos-basecamp-unit-tests";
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
    pkgs.spdlog
    pkgs.yaml-cpp
    pkgs.icu
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
    basecampInstallerCommon
    lcnQtGuard
    logosDesignSystem
  ];

  dontUseCmakeConfigure = true;

  buildPhase = ''
    runHook preBuild
    export MACOSX_DEPLOYMENT_TARGET=14.4
    cmake -S tests -B build-unit-tests -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${logosDesignSystem};${lcnQtGuard}" \
      ${pkgs.lib.optionalString (qtHostPkg != null) "-DCMAKE_CXX_FLAGS=\"-I${qtHostPkg}/include\""}
    cmake --build build-unit-tests
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export QT_QPA_PLATFORM=offscreen
    # qtsvg: the shell's own pictures are SVG files.
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}:${pkgs.qt6.qtsvg}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    # Qt's QML modules, as the wayland and sandbox checks have them: a view test imports
    # QtQuick.Controls (its overlay), which no test program links.
    export QML2_IMPORT_PATH="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml"
    export BASECAMP_TEST_O1_CONTRACT="${o1Contract}/o1_shown_backend.lcnbd"
    export BASECAMP_TEST_BUILTIN_APP="${builtInApp}/plugins/${builtInAppId}"
    export BASECAMP_TEST_UI_PACKAGE="${uiPackage}"
    ctest --test-dir build-unit-tests --output-on-failure
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p $out
    cp build-unit-tests/apps_model_test $out/ 2>/dev/null || true
    echo "basecamp unit tests passed" > $out/result.txt
    runHook postInstall
  '';
}

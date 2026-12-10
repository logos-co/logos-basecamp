{ pkgs, common, src, logosSdkCpp, logosViewModule, logosViewModuleRuntime, basecampInstallerCommon, logosDesignSystem }:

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
    logosDesignSystem
  ];

  dontUseCmakeConfigure = true;

  buildPhase = ''
    runHook preBuild
    export MACOSX_DEPLOYMENT_TARGET=12.0
    cmake -S tests -B build-unit-tests -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${logosDesignSystem}"
    cmake --build build-unit-tests
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export QT_QPA_PLATFORM=offscreen
    ${pkgs.lib.optionalString pkgs.stdenv.isLinux ''
      export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    ''}
    # Qt's QML modules, as the wayland and sandbox checks have them: a view test imports
    # QtQuick.Controls (its overlay), which no test program links.
    export QML2_IMPORT_PATH="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml"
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

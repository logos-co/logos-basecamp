# Builds `libbasecamp_shell.{so,dylib}` (`G1260`, `G1261`, `B2-C2`):
#   - Links ONLY `LcnQt::guard_headers` (ZERO `LcnQt::guard`, ZERO `LcnQt::guard_widgets`!)
#   - Links ZERO `Logos::DesignSystem` (`lcn-qt-host` embeds the process's ONE image `[B2-C2]`)
#   - Links Linux `LcnQt::embed`, `lcn_view_kit_core`, `liblcn_stubcheck`, `liblcn_viewstub`,
#     `liblcn_blake3`, `LogosSdk::sdk`, `BasecampInstaller::core`.
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard
, lcnQtHost       # packages.<sys>.default (`liblcn_stubcheck.a`, `liblcn_viewstub.a`, `liblcn_blake3.a`)
, lcnViewKit      # packages.<sys>.lcn-view-kit (`liblcn_view_kit_core.a`, `QmlChecker.hpp`)
, lcnQtEmbed ? null  # packages.<sys>.lcn-qt-embed (Linux only)
, qtHostPkg       # packages.<sys>.qt-host (`include/lcn/trusted_qt_host.h`)
}:

let
  stdenv = common.stdenv;
  isLinux = stdenv.hostPlatform.isLinux;
in
stdenv.mkDerivation {
  pname = "logos-basecamp-shell-module";
  version = common.version;

  inherit src;
  inherit (common) meta;

  nativeBuildInputs = common.nativeBuildInputs;

  buildInputs = [
    pkgs.qt6.qtbase
    pkgs.qt6.qtdeclarative
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
    basecampInstallerCommon
    lcnQtGuard
    lcnQtHost
    lcnViewKit
    qtHostPkg
  ] ++ pkgs.lib.optionals isLinux [
    pkgs.qt6.qtwayland
    pkgs.wayland
    lcnQtEmbed
  ];

  dontStrip = true;
  dontWrapQtApps = true;

  configurePhase = ''
    runHook preConfigure
    export MACOSX_DEPLOYMENT_TARGET=14.4

    cmake -S shell -B build \
      $cmakeFlags \
      -GNinja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DQT_QML_NO_QML_PREVIEW=ON \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${lcnQtGuard};${qtHostPkg}${pkgs.lib.optionalString (isLinux && lcnQtEmbed != null) ";${lcnQtEmbed}"}" \
      -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
      -DLCN_VIEW_KIT_DIR="${lcnViewKit}"

    runHook postConfigure
  '';

  buildPhase = ''
    runHook preBuild
    cmake --build build
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall
    cmake --install build --prefix "$out"
    runHook postInstall
  '';
}

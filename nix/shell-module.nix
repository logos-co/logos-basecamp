# Builds `libbasecamp_shell.{so,dylib}` (`G1260`, `G1261`, `B2-C2`, `B1A-R1`):
#   - Compiles the real Basecamp UI (`Window` + `MainUIBackend` + `ShellHostAdapter` +
#     `TrustedDialogsController` + `LcnCoreRuntime` + `LinkRequestCoordinator` + `FormAViewManager` +
#     `ViewPackageVerifier` + `ConsentPromptService`), loading `plugins/main_ui/main_ui.{so,dylib}`!
#   - Links ONLY `LcnQt::guard_headers` (ZERO `LcnQt::guard`, ZERO `LcnQt::guard_widgets`!)
#   - Links ZERO `Logos::DesignSystem` (`lcn-qt-host` embeds the process's ONE image `[B2-C2]`)
#   - Stages `qt_view_config.configuration-declaration.cbor` generated from `lcn-view-kit`'s schema.
{ pkgs
, common
, src
, buildInfo
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard
, lcnRouteKeeper  # packages.<sys>.lcn-route-keeper (a header)
, lcnQtHost       # packages.<sys>.default (`liblcn_stubcheck.a`, `liblcn_viewstub.a`, `liblcn_blake3.a`)
, lcnViewKit      # packages.<sys>.lcn-view-kit (`liblcn_view_kit_core.a`, `QmlChecker.hpp`, `lcn-view-kit`)
, lcnQtEmbed      # packages.<sys>.lcn-qt-embed (`FormBEmbedder` on all OSes + Form A on Linux)
, qtHostPkg       # packages.<sys>.qt-host (`include/lcn/trusted_qt_host.h`, `include/lcn/form_b_host.h`)
, portable ? false
, buildStatic ? false
, useFormB ? false
, restartByLogosd ? false  # on Linux and macOS for a test alone; on Windows it is always so [G1474]
}:

let
  buildInfoHeader = import ./build-info.nix { inherit pkgs buildInfo; };
  stdenv = common.stdenv;
  isLinux = stdenv.hostPlatform.isLinux;
  isLinuxFormB = isLinux && useFormB;
  withFormAWayland = isLinux && !useFormB;
in
stdenv.mkDerivation {
  pname = "logos-basecamp-shell-module" + pkgs.lib.optionalString isLinuxFormB "-form-b";
  version = common.version;

  inherit src;
  inherit (common) meta;

  nativeBuildInputs = common.nativeBuildInputs ++ [ lcnViewKit ];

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
  ] ++ pkgs.lib.optionals withFormAWayland [
    pkgs.qt6.qtwayland
    pkgs.wayland
  ];

  dontStrip = true;
  dontWrapQtApps = true;

  preConfigure = ''
    runHook prePreConfigure
    mkdir -p ./app/generated
    cp ${buildInfoHeader} ./app/generated/logos_build_info.h
    chmod +w ./app/generated/logos_build_info.h
    runHook postPreConfigure
  '';

  configurePhase = ''
    runHook preConfigure
    export MACOSX_DEPLOYMENT_TARGET=14.4

    cmake -S shell -B build \
      $cmakeFlags \
      -GNinja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DQT_QML_NO_QML_PREVIEW=ON \
      -DLOGOS_PORTABLE_BUILD=${if portable then "ON" else "OFF"} \
      -DBASECAMP_SHELL_BUILD_STATIC=${if buildStatic then "ON" else "OFF"} \
      -DBASECAMP_LINUX_FORM_B=${if isLinuxFormB then "ON" else "OFF"} \
      -DBASECAMP_RESTART_BY_LOGOSD=${if restartByLogosd then "ON" else "OFF"} \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${lcnQtGuard};${lcnRouteKeeper};${qtHostPkg};${lcnQtEmbed}" \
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
    lcn-view-kit config-decl \
      --schema "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
      --out "$out/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor"
    runHook postInstall
  '';
}

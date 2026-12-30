# Builds the lightweight, zero-Qt `LogosBasecamp` launcher (`G1260`, `G1263`, `B1-C1`, `B1-C3`).
{ pkgs
, common
, sources
, buildInfo
, logosSdkCpp
, lcnQtHost
, useFormB ? false
}:

let
  stdenv = common.stdenv;
  isLinuxFormB = stdenv.hostPlatform.isLinux && useFormB;
in
stdenv.mkDerivation {
  pname = "logos-basecamp-launcher" + pkgs.lib.optionalString isLinuxFormB "-form-b";
  version = common.version;

  src = sources.launcher;
  inherit (common) meta;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
  ];

  buildInputs = [
    logosSdkCpp
    lcnQtHost
  ];

  dontStrip = true;
  dontWrapQtApps = true;

  configurePhase = ''
    runHook preConfigure
    export MACOSX_DEPLOYMENT_TARGET=14.4
    cmake -S launcher -B build \
      $cmakeFlags \
      -GNinja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp}" \
      -DLCN_BLAKE3_DIR="${lcnQtHost}" \
      -DBASECAMP_VERSION="${buildInfo.version}" \
      -DBASECAMP_LINUX_FORM_B=${if isLinuxFormB then "ON" else "OFF"}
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

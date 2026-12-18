# Builds the lightweight, zero-Qt `LogosBasecamp` launcher (`G1260`, `G1263`, `B1-C1`, `B1-C3`).
{ pkgs
, common
, src
, logosSdkCpp
, lcnQtHost
}:

let
  stdenv = common.stdenv;
in
stdenv.mkDerivation {
  pname = "logos-basecamp-launcher";
  version = common.version;

  inherit src;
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
      -DLCN_BLAKE3_DIR="${lcnQtHost}"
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

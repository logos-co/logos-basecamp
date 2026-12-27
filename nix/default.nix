# Common build configuration shared across Logos Basecamp derivations.
{ pkgs }:

let
  isDarwin = pkgs.stdenv.hostPlatform.isDarwin;
  isWindows = pkgs.stdenv.hostPlatform.isWindows;
  stdenv =
    if isDarwin then pkgs.llvmPackages_21.stdenv
    else if isWindows then pkgs.stdenv
    else pkgs.gcc15Stdenv;
in
{
  inherit stdenv;
  pname = "logos-basecamp";
  version = if builtins.pathExists ../VERSION
    then pkgs.lib.removeSuffix "\n" (builtins.readFile ../VERSION)
    else "0.0.0-dev";
  # A release has a VERSION file, its candidates too.
  isRelease = builtins.pathExists ../VERSION;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.pkg-config
    pkgs.qt6.wrapQtAppsHook
  ];

  # Zero Qt6::RemoteObjects, zero legacy liblogos / logos-protocol / logos-qt-host.
  buildInputs = [
    pkgs.qt6.qtbase
    pkgs.qt6.qtdeclarative
    pkgs.zstd
    pkgs.zlib
    pkgs.icu
  ];

  cmakeFlags = [
    "-GNinja"
  ] ++ (pkgs.logosQtCrossCmakeFlags or [ ]);

  meta = with pkgs.lib; {
    description = "Logos Basecamp — Qt6 desktop host shell on logos-core-nim";
    platforms = platforms.unix;
    mainProgram = "LogosBasecamp";
  };
}

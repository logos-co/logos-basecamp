# `basecamp-notice`: the small window that the Linux launcher starts with a message, since it has no Qt itself.
{ pkgs, common, sources }:

common.stdenv.mkDerivation {
  pname = "logos-basecamp-notice";
  version = common.version;

  src = sources.notice;
  inherit (common) meta;
  cmakeDir = "../launcher/notice";

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
  ];
  buildInputs = [ pkgs.qt6.qtbase ];

  dontWrapQtApps = true;
}

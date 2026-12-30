# [G1481] The checks run on a build that names no commit (`noCommit`). These are for the packages that do: the same gates over
# them with their controls, and that each names its commit and version, and none has got the checks' one. Outside of
# `nix flake check`, since that would build the app again for each commit.
#
# `parts`: the packages of one system. On Linux Form B has its own, `package-gates-form-b`.
{ pkgs, parts, buildInfo, noCommit }:

let
  inherit (pkgs) lib;
  commit = (builtins.head buildInfo.commits).commit;

  named = end: packages: pkgs.runCommand "logos-basecamp-package-names${end}" {
    nativeBuildInputs = [ pkgs.python3 pkgs.squashfsTools pkgs.p7zip ];
  } ''
    python3 ${./package-names.py} --commit ${commit} --version "${buildInfo.version}" --no-commit ${noCommit} \
      ${toString packages} | tee "$out"
  '';

  gates = end: names: pkgs.linkFarm "logos-basecamp-package-gates${end}" (
    lib.filterAttrs (name: _: lib.any (kind: lib.hasSuffix (kind + end) name) [ "-gate" "-gate-bundle" "-gate-negative" ]) parts
    // { names = named end (lib.attrValues (lib.getAttrs (lib.filter (name: parts ? ${name}) names) parts)); });
in
{
  package-gates = gates "" [ "app" "bin-bundle-dir" "bin-appimage" "bin-macos-app" "bin-installer" ];
} // lib.optionalAttrs (parts ? app-form-b) {
  package-gates-form-b = gates "-form-b" [ "app-form-b" "bin-bundle-dir-form-b" "bin-appimage-form-b" ];
}

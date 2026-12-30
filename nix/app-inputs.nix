# [G1481] What the checks run on is built from its own sources (nix/sources.nix), and neither from the whole repository nor with the
# commit's id. This reads it from the derivations of `subjects` and of all that they need, and builds none of them.
#
# `withRepository`, `withCommit`: derivations that do have the one and the other, which has to be found there.
# `release`: the checks run on `packages`, commit and all. That this passes is tried in every tree, or a release would be the first to.
{ pkgs, subjects, packages, sources, withRepository, withCommit, release }:

let
  drv = d: builtins.unsafeDiscardOutputDependency d.drvPath;
in
assert pkgs.lib.assertMsg (release -> map drv subjects == map drv packages) "a release's checks do not run on its packages [G1481]";
pkgs.runCommand "logos-basecamp-app-inputs" { nativeBuildInputs = [ pkgs.python3 ]; } ''
  look="python3 ${./app-inputs.py}"
  $look ${pkgs.lib.optionalString release "--release"} ${pkgs.lib.concatMapStringsSep " " (s: "--source ${s}") sources} ${toString (map drv subjects)}
  refused() {
    said=$1; shift
    if $look "$@" 2> refusal; then echo "app-inputs: the control passed: $*" >&2; exit 1; fi
    grep -q "$said" refusal || { cat refusal >&2; exit 1; }
  }
  refused "built from the whole repository" ${drv withRepository}
  refused "names a commit" ${drv withCommit}
  $look --release ${drv withCommit}
  refused "built from the whole repository" --release ${drv withRepository}
  touch "$out"
''

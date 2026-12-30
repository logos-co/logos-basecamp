# The flake's check `ci-workflows`: every name of this flake that a workflow or a Jenkinsfile builds is there, every check is run by one
# job of checks.yml (ci/levels.py), the workflows pass actionlint, and what their steps run passes shellcheck.
# After the move to logos-core-nim the workflows named 20 things that the flake had no more, and nothing said so: they
# run on master and on a release only.
{ pkgs, src, names }:

let
  files = pkgs.lib.fileset.toSource {
    root = src;
    fileset = pkgs.lib.fileset.unions [ (src + "/.github") (src + "/ci") ];
  };
in
pkgs.runCommand "logos-basecamp-ci-workflows" {
  nativeBuildInputs = [ (pkgs.python3.withPackages (p: [ p.pyyaml ])) pkgs.actionlint pkgs.shellcheck ];
  names = builtins.toJSON names;
  passAsFile = [ "names" ];
} ''
  cp -r ${files} tree && chmod -R u+w tree && cd tree
  python3 ci/levels.py check "$namesPath"
  echo "== the check itself: each of these has to be red =="
  python3 ci/levels_test.py "$namesPath"
  mkdir .git   # actionlint looks for the repository, to read the workflows that others call
  actionlint -version
  actionlint -color .github/workflows/*.yml
  touch $out
''

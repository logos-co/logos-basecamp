# How a start of Basecamp ends, by Ctrl+C or by a failure (tests/b1/launcher_end/launcher_end.py).
{ pkgs, src, appPkg, name ? "launcher-end-test" }:

pkgs.runCommand "logos-basecamp-${name}" {
  nativeBuildInputs = [ pkgs.ps pkgs.python3 ];
} ''
  set -o pipefail
  python3 -I ${src}/tests/b1/launcher_end/launcher_end.py ${appPkg} "$TMPDIR/le" | tee "$out"
''

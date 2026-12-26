# How a start of Basecamp ends, by Ctrl+C or by a failure (tests/b1/launcher_end/launcher_end.py), and what a start
# makes of a session that another package made (launcher_renew.py there).
{ pkgs, src, appPkg, name ? "launcher-end-test", script ? "launcher_end", args ? [ ] }:

pkgs.runCommand "logos-basecamp-${name}" {
  nativeBuildInputs = [ pkgs.b3sum pkgs.ps pkgs.python3 ];
} ''
  set -o pipefail
  python3 -I ${src}/tests/b1/launcher_end/${script}.py ${appPkg} "$TMPDIR/le" ${pkgs.lib.escapeShellArgs args} | tee "$out"
''

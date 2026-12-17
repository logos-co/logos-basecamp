# [G1165] evil-app-same: the port's tests/sandbox/evil_app is the library's, apart from the files each names as
# its own. Every file both have is the same, byte for byte, and a file in one folder only fails the check unless
# its folder's list names it, so a probe added to the library cannot be missing here (Fable's review of the Q1
# leftovers plan, section 2). An own-list entry that is missing fails it too.
{ pkgs, src, library }:
let
  # The port's own views (tst_logos_reach, wayland subtest I) and its README.
  portOwn = [ "LogosReach.qml" "README.md" ];
  # What only the library's tests load: the end-to-end fixture, the native-plugin probe, the worker surface's pin.
  libraryOwn = [ "Main.qml" "evil_import.qml" "EvilModule/qmldir" "metadata.json" "README.md" "reach/worker_surface.txt" ];
in
pkgs.runCommand "evil-app-same" { } ''
  port=${src}/tests/sandbox/evil_app
  lib=${library}/guard/tests/sandbox/evil_app
  (cd "$port" && find . -type f | sed 's|^\./||' | sort) > port.txt
  (cd "$lib" && find . -type f | sed 's|^\./||' | sort) > lib.txt
  printf '%s\n' ${pkgs.lib.escapeShellArgs portOwn} | sort > port-own.txt
  printf '%s\n' ${pkgs.lib.escapeShellArgs libraryOwn} | sort > lib-own.txt
  bad=0
  for f in $(comm -23 port-own.txt port.txt); do echo "the port's own list names $f, which it does not have"; bad=1; done
  for f in $(comm -23 lib-own.txt lib.txt); do echo "the library's own list names $f, which it does not have"; bad=1; done
  shared=0
  for f in $(comm -23 port.txt port-own.txt); do
    if [ ! -f "$lib/$f" ]; then echo "only in the port, and not on its own list: $f"; bad=1
    elif ! cmp -s "$port/$f" "$lib/$f"; then echo "differs from the library's: $f"; bad=1
    else shared=$((shared + 1)); fi
  done
  for f in $(comm -23 lib.txt lib-own.txt); do
    [ -f "$port/$f" ] || { echo "only in the library, and not on its own list: $f"; bad=1; }
  done
  [ "$shared" -gt 0 ] || { echo "no file shared (vacuous)"; bad=1; }
  [ "$bad" = 0 ] || exit 1
  echo "evil-app-same: $shared files the same as the library's; own: $(paste -sd' ' port-own.txt) | library's: $(paste -sd' ' lib-own.txt)" | tee $out
''

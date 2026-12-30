#!/usr/bin/env bash
# [G1202] linux-floor-check.sh <AppImage> [<work folder>]: the AppImage on this host, which is the Linux floor
# (Ubuntu 26.04) or later. These are the checks the README's "Ubuntu 26.04 or later" rests on; CI's
# linux-floor job runs them on its 26.04 runners. Run it as an ordinary user, with python3, readelf
# (binutils; or READELF=<path>), ldd, Xvfb, xdotool, weston and fusermount3 (fuse3) on PATH. Exits 1 if a check
# fails. Where the host has Nix, a file that is looked for in the Nix store is found: linux-floor-vm.sh has none.
#
#   1. No ELF file in the AppImage asks for a GLIBC_2.* above the floor's 2.43 (FLOOR_GLIBC).
#   2. `ldd -r` over every ELF file, LD_LIBRARY_PATH=usr/lib as AppRun sets it: nothing missing, and ldd
#      exits 0 for each (the bundle has no static file that it would reject). The shell and its main_ui
#      take names from lcn-qt-host, which loads them; those count as there when lcn-qt-host has them.
#   3. The bundled libsqlite3, loaded by this host's python3 and libm, computes cosh and sinh
#      (scripts/sqlite-cosh.py --check).
#   4. 40 s offscreen, then 40 s under Xvfb (xcb): the shell's host still runs. There it is typed into too: it stays, and
#      it has the table for dead keys.
#   5. The AppImage file itself (FUSE) under a headless weston, QT_QPA_PLATFORM unset, one app's view opened
#      (--uri basecamp://app/package_manager_ui): still running at 75 s, Wayland's plugin in the shell's
#      host, and logosd says that the view is ready. The view's host has NoNewPrivs 1 and Seccomp 2.
#   6. The written list of host libraries (nix/host-libraries.txt, or HOST_LIBS=<file>) against this host: each
#      name for this architecture found by ldconfig and owned by its package (dpkg -S), and each run-time
#      package installed. Every mismatch is printed.
#
# HOST_FILES=<file>: also writes the host's files that the AppImage's processes had mapped at the end of each
# start in 4 and 5 (40, 40 and 75 s), each with the package that owns it (dpkg -S), for the README's list of
# host libraries. A library opened and closed before then is not seen.
set -uo pipefail
here=$(cd "$(dirname "$0")" && pwd)
app=$(realpath "${1:?usage: linux-floor-check.sh <AppImage> [<work folder>]}")
w=${2:-$(mktemp -d)}
floor=${FLOOR_GLIBC:-2.43}
readelf=${READELF:-readelf}
mkdir -p "$w" && w=$(realpath "$w")
failed=0
pass() { echo "PASS $*"; }
fail() { echo "FAIL $*"; failed=1; }
isElf() { [ "$(head -c 4 "$1" | od -An -tx1 | tr -d ' \n')" = 7f454c46 ]; }

echo "== $(. /etc/os-release && echo "$PRETTY_NAME"); $(ldd --version | head -1); kernel $(uname -r); $(uname -m)"
echo "   LSMs $(cat /sys/kernel/security/lsm 2>/dev/null || echo unknown); AppImage $app"
echo "   SHA-256 $(sha256sum "$app" | cut -d' ' -f1)"
cp "$app" "$w/floor.AppImage" && chmod 755 "$w/floor.AppImage"
rm -rf "$w/squashfs-root"
(cd "$w" && ./floor.AppImage --appimage-extract > /dev/null) || { fail "the AppImage does not extract"; exit 1; }
root=$w/squashfs-root
mapfile -d '' elves < <(find "$root" -type f -print0)

# 1
: > "$w/needs.txt"
n=0
for f in "${elves[@]}"; do
  isElf "$f" || continue
  n=$((n + 1))
  "$readelf" -W -V "$f" | awk -v f="${f#"$root"/}" '/^Version needs section/ { s = 1 } s && $2 == "Name:" && $3 ~ /^GLIBC_2\./ { print $3, f }' >> "$w/needs.txt"
done
above=$(awk -v floor="$floor" '{ v = substr($1, 7); split(v, a, "."); split(floor, b, ".");
  if (a[1] + 0 > b[1] + 0 || (a[1] + 0 == b[1] + 0 && a[2] + 0 > b[2] + 0)) print "  " $0 }' "$w/needs.txt" | sort -u)
if [ "$n" -gt 0 ] && grep -q . "$w/needs.txt" && [ -z "$above" ]; then
  pass "1. $n ELF files, none asks for more than GLIBC_$floor (highest $(cut -d' ' -f1 "$w/needs.txt" | sort -uV | tail -1))"
else
  fail "1. $n ELF files; above GLIBC_$floor:"; printf '%s\n' "$above"
fi

# 2
"$readelf" -W --dyn-syms "$root/usr/bin/lcn-qt-host" | awk 'NF >= 8 && $7 != "UND" { sub(/@.*/, "", $8); print $8 }' | sort -u > "$w/given.txt"
given() {  # leaves out what lcn-qt-host gives to the two libraries that it loads
  awk -v names="$w/given.txt" -v root="$root/" 'BEGIN { while ((getline n < names) > 0) have[n] = 1; split("usr/lib/logos-core/libbasecamp_shell.so usr/plugins/main_ui/main_ui.so", l, " ") }
    !(/undefined symbol: / && $3 in have && ($4 == "(" root l[1] ")" || $4 == "(" root l[2] ")"))'
}
problems=$(for f in "${elves[@]}"; do
  isElf "$f" || continue
  said=$(LD_LIBRARY_PATH=$root/usr/lib ldd -r "$f" 2>&1)
  rc=$?
  [ "$rc" = 0 ] || echo "${f#"$root"/}: ldd exited $rc: $(head -1 <<< "$said")"
  grep -E 'not found|undefined symbol' <<< "$said" | given | sed "s|^|${f#"$root"/}: |"
done)
if [ -z "$problems" ]; then pass "2. ldd -r: nothing missing"
else fail "2. ldd -r: $(wc -l <<< "$problems") problems:"; head -20 <<< "$problems" | sed 's/^/  /'; fi

# 3
sq=$(find "$root" -type f -name 'libsqlite3.so*' | head -1)
said=$(python3 "$here/sqlite-cosh.py" --check "$sq" 2>&1)
if [ $? = 0 ]; then pass "3. ${sq#"$root"/} under this host's libm: $said"
else fail "3. ${sq#"$root"/}: $said"; fi

# 4 and 5
: > "$w/maps.txt"
mine() {  # [<name>]: the processes whose program is the unpacked one or the AppImage's own. Their arguments do not say it
  local p exe
  for p in /proc/[0-9]*; do
    exe=$(readlink "$p/exe" 2>/dev/null) || continue
    case "$exe" in "$root"/*|*/.mount_floor.*/*) ;; *) continue ;; esac
    if [ -z "${1:-}" ] || [ "${exe##*/}" = "$1" ]; then echo "${p#/proc/}"; fi
  done
}
main() { mine lcn-qt-host | head -1; }   # the shell's host, which has the windows
plugin() { grep -oE 'libq(wayland|xcb|offscreen)\.so' "/proc/$1/maps" 2>/dev/null | sort -u | paste -sd' '; }
stop() {
  local signal
  for signal in TERM KILL; do mine | xargs -r kill -"$signal" 2>/dev/null; sleep 4; done
}
start() {  # <name> <seconds> <env and command…>: 0 if the shell's host still runs at the end
  local name=$1 secs=$2 i rc='' seen='' why=''; shift 2
  rm -rf "$w/home" "$w/xdg" && mkdir -p "$w/home" "$w/xdg" && chmod 700 "$w/xdg"
  env -i HOME="$w/home" XDG_RUNTIME_DIR="$w/xdg" PATH=/usr/bin:/bin LANG=C.UTF-8 LOGOS_NO_SCHEME_REGISTER=1 "$@" \
    > "$w/$name.log" 2>&1 &
  local p=$!
  for i in $(seq 1 "$secs"); do
    sleep 1
    # The launcher ends when the window is there; the AppImage file's own stays.
    if [ -z "$rc" ] && ! kill -0 "$p" 2>/dev/null; then wait "$p"; rc=$?; fi
    if [ -n "$(main)" ]; then seen=1
    elif [ -n "$seen" ]; then why="the shell's host ended"
    elif [ -n "$rc" ]; then why="the launcher ended with $rc, and no shell runs"; fi
    [ "${rc:-0}" = 0 ] || why="the launcher ended with $rc"
    [ -z "$why" ] || break
  done
  [ -n "$seen$why" ] || why="no shell yet"
  if [ -n "$why" ]; then
    echo "  $name: $why, at $i s"
    find "$w/$name.log" "$w/home" -name '*.log' -exec grep -hE \
      'GLIBC|symbol lookup error|cannot open shared object|platform plugin|Segmentation|Aborted|ended unexpectedly|error state' {} + \
      | head -5 | cut -c1-200 | sed 's/^/    /'
    stop; return 1
  fi
  for q in $(mine); do
    awk '$6 ~ /^\// { print $6 }' "/proc/$q/maps" 2>/dev/null
  done | grep -vE "^($w/|/dev/|/memfd:|/proc/)|/\\.mount_floor\\." >> "$w/maps.txt"
  return 0
}

if start offscreen 40 QT_QPA_PLATFORM=offscreen "$root/AppRun" --new-instance; then
  pass "4. offscreen: running at 40 s; $(plugin "$(main)")"; stop
else fail "4. offscreen"; fi

display=:97
Xvfb "$display" -screen 0 1280x800x24 -nolisten tcp > "$w/xvfb.log" 2>&1 &
x=$!; sleep 3
if start xcb 40 DISPLAY="$display" QT_QPA_PLATFORM=xcb "$root/AppRun" --new-instance; then
  m=$(main); pass "4. xcb: running at 40 s; $(plugin "$m")"
  # Keys into the search field, which Ctrl+K takes: a letter, then a dead key with its letter.
  DISPLAY=$display xdotool mousemove 640 235 click 1 key ctrl+k sleep 1 key a key dead_acute key e; sleep 5
  if [ "$(main)" != "$m" ]; then fail "4. a key: the shell's host ended"
  elif grep -rqs --include=logosd.log 'failed to create compose table' "$w/home"; then fail "4. a dead key: no table for it"
  else pass "4. the shell takes keys, dead ones too"; fi
  stop
else fail "4. xcb"; fi
kill "$x" 2>/dev/null; wait "$x" 2>/dev/null

rm -rf "$w/wl" && mkdir -p "$w/wl" && chmod 700 "$w/wl"
XDG_RUNTIME_DIR=$w/wl weston --backend=headless --renderer=pixman --socket=wl-floor --width=1280 --height=800 \
  --idle-time=0 > "$w/weston.log" 2>&1 &
ws=$!; sleep 4
if ! kill -0 "$ws" 2>/dev/null; then
  fail "5. weston did not start"; tail -5 "$w/weston.log" | sed 's/^/  /'
elif start wayland-view 75 XDG_RUNTIME_DIR="$w/wl" XDG_SESSION_TYPE=wayland WAYLAND_DISPLAY=wl-floor \
    "$w/floor.AppImage" --new-instance --user-dir "$w/home/bc" --intents-attention immediate \
    --uri basecamp://app/package_manager_ui; then
  m=$(main); vh=$(mine lcn-qt-view-host | head -1)
  # `Seccomp: 2` tells of the files too: core takes a host's files away (Landlock) before its system calls, and ends a host where
  # either fails (logos-core-nim, sandbox_linux.c).
  status=$([ -n "$vh" ] && grep -E '^(NoNewPrivs|Seccomp):' "/proc/$vh/status" | paste -sd' ' | tr -s '\t ' ' ')
  vh_widgets=$([ -n "$vh" ] && grep -E 'libQt6(Quick)?Widgets' "/proc/$vh/maps" 2>/dev/null | head -1 || true)
  view=$(LD_LIBRARY_PATH=$root/usr/lib "$root/usr/bin/logosctl" --session-dir "$w/home/bc/session" --json module list | python3 -c 'import json, sys
print(*[m["state"] for m in json.load(sys.stdin)["result"]["modules"] if m["module"] == "package_manager_ui_view"])')
  echo "  main process $(plugin "$m"); the view is ${view:-not there}, its host ${vh:-none}: $status; widgets=${vh_widgets:-none}"
  if [ "$(plugin "$m")" = libqwayland.so ] && [ "$view" = ready ] && [ "$status" = "NoNewPrivs: 1 Seccomp: 2" ] && [ -z "$vh_widgets" ]; then
    pass "5. the AppImage file under Wayland: running at 75 s, one view open and confined"
  else
    fail "5. the AppImage file under Wayland: running, but not as expected"
    grep -rhE 'keymap|client communication|stopped: its|ended unexpectedly' "$w/home" --include='*.log' | head -5 | cut -c1-200 | sed 's/^/    /'
  fi
  stop
else fail "5. the AppImage file under Wayland"; fi
kill "$ws" 2>/dev/null; wait "$ws" 2>/dev/null

if [ -n "${HOST_FILES:-}" ]; then
  sort -u "$w/maps.txt" | while IFS= read -r f; do
    pkg=$(dpkg -S "$f" 2>/dev/null | head -1 | cut -d: -f1)
    [ -n "$pkg" ] || pkg=$(dpkg -S "$(realpath "$f")" 2>/dev/null | head -1 | cut -d: -f1)
    [ -n "$pkg" ] || pkg=$(dpkg -S "${f#/usr}" 2>/dev/null | head -1 | cut -d: -f1)
    printf '%s\t%s\n' "${pkg:--}" "$f"
  done > "$HOST_FILES"
  echo "  host files mapped: $(wc -l < "$HOST_FILES"), from $(cut -f1 "$HOST_FILES" | sort -u | grep -vc '^-$') packages"
fi
# 6
list=${HOST_LIBS:-$here/../nix/host-libraries.txt}
ldconfig=${LDCONFIG:-$(command -v ldconfig || echo /sbin/ldconfig)}
case "$(uname -m)" in x86_64) a=x86_64 tag=x86-64 ;; aarch64) a=aarch64 tag=AArch64 ;; *) a=$(uname -m) tag=$a ;; esac
owner() {  # <path>: its package, by the path as given, its real path, and with and without /usr (dpkg records /usr/lib)
  local q p
  for q in "$1" "$(realpath "$1" 2>/dev/null)" "${1#/usr}" "/usr$1"; do
    [ -n "$q" ] || continue
    p=$(dpkg -S "$q" 2>/dev/null | head -1 | cut -d: -f1)
    [ -n "$p" ] && { echo "$p"; return; }
  done
}
if [ ! -f "$list" ]; then
  fail "6. no list of host libraries at $list"
else
  cache=$("$ldconfig" -p)
  lines=$(awk -v a="$a" '{ sub(/#.*/, "") } NF == 0 { next } $1 == "run-time" { print "run-time", $2; next }
    NF == 2 || $3 == a { print $1, $2 }' "$list")
  wrong=$(while read -r name pkg; do
    if [ "$name" = run-time ]; then
      dpkg-query -W -f='${Status}' "$pkg" 2>/dev/null | grep -q 'install ok installed' || echo "run-time $pkg: not installed"
      continue
    fi
    path=$(awk -v s="$name" -v t="$tag" '$1 == s && index($0, t) { print $NF; exit }' <<< "$cache")
    [ -n "$path" ] || for d in /lib64 /lib; do [ -e "$d/$name" ] && { path=$d/$name; break; }; done
    if [ -z "$path" ]; then echo "$name: not on this host"; continue; fi
    got=$(owner "$path")
    [ "$got" = "$pkg" ] || echo "$name: $path is ${got:-no package}'s, not $pkg's"
  done <<< "$lines")
  if [ -z "$wrong" ] && [ -n "$lines" ]; then
    pass "6. the list's $(grep -vc '^run-time ' <<< "$lines") names for $a and $(grep -c '^run-time ' <<< "$lines") run-time packages, each from its package"
  else
    fail "6. the list of host libraries against this host:"; printf '%s\n' "${wrong:-the list names nothing for $a}" | sed 's/^/  /'
  fi
fi

[ "$failed" = 0 ] && echo "linux-floor-check: all passed" || echo "linux-floor-check: FAILED"
exit "$failed"

#!/usr/bin/env bash
# [G1202] The libraries the Linux bundle takes from the host, held to a written list (nix/host-libraries.txt).
# Every name a file of the bundle needs (DT_NEEDED, and a program's interpreter) that the bundle carries nowhere
# the loader looks must be on the list for this architecture, and every name on that list must be needed.
# The loader looks in lib/ (AppRun's LD_LIBRARY_PATH: the AppImage's usr/lib) and in the folders the needing
# file's own run path names ($ORIGIN-relative); a file of that name elsewhere in the bundle, or a DT_SONAME
# alone, carries nothing (Fable's review of the Q1 leftovers plan, section 1). A name is carried, and held, only
# by a file whose real path is in the bundle: a link that leaves it is a finding, as is a run path that leaves
# it and a program whose interpreter is not this architecture's loader (Fable's code review, point 3).
#
# Usage: host-sonames.sh <bundle>; env HOST_LIBS (the list) and HOST_ARCH (x86_64 or aarch64), both required;
# READELF (default readelf). Prints every finding, both ways, as "  <kind> <name> <detail>" under a heading,
# and exits 1 if there is any.
set -euo pipefail
b=${1:?usage: host-sonames.sh <bundle>}
list=${HOST_LIBS:?HOST_LIBS: the written list of host libraries}
arch=${HOST_ARCH:?HOST_ARCH: x86_64 or aarch64}
readelf=${READELF:-readelf}
case "$arch" in x86_64 | aarch64) ;; *) echo "host-sonames: HOST_ARCH '$arch' is neither x86_64 nor aarch64"; exit 1 ;; esac
[ -f "$list" ] || { echo "host-sonames: no list at $list"; exit 1; }
[ -d "$b/lib" ] || { echo "host-sonames: $b has no lib folder"; exit 1; }
b=$(realpath -e -- "$b")
case "$arch" in x86_64) loader=/lib64/ld-linux-x86-64.so.2 ;; aarch64) loader=/lib/ld-linux-aarch64.so.1 ;; esac
inside() { case "$1" in "$b" | "$b"/*) return 0 ;; *) return 1 ;; esac; }
carriedIn() {  # <folder> <name>: the loader finds <name> there, and it is the bundle's own file
  local r
  r=$(realpath -e -- "$1/$2" 2>/dev/null) || return 1
  [ -f "$r" ] && inside "$r"
}

t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT

# The list: "listed <soname>" for this architecture, and a finding for a line it cannot read.
awk -v arch="$arch" '
  { sub(/#.*/, ""); if (NF == 0) next }
  $1 == "run-time" {
    if (NF != 2 || $2 !~ /^[a-z0-9][a-z0-9.+-]+$/) print "unreadable " $1 " line " NR > "/dev/stderr"
    next
  }
  {
    why = ""
    if (NF < 2 || NF > 3) why = "not 2 or 3 words"
    else if ($1 !~ /^[A-Za-z0-9_.+-]+\.so(\.[0-9]+)*$/) why = "not a soname"
    else if ($2 !~ /^[a-z0-9][a-z0-9.+-]+$/) why = "not a package name"
    else if (NF == 3 && $3 != "x86_64" && $3 != "aarch64") why = "architecture neither x86_64 nor aarch64"
    if (why == "") {
      a = (NF == 3) ? $3 : "both"
      if (($1, "both") in seen || (a == "both" && (($1, "x86_64") in seen || ($1, "aarch64") in seen)) || ($1, a) in seen)
        why = "named twice"
      seen[$1, a] = 1
    }
    if (why != "") { print "unreadable " $1 " line " NR ": " why > "/dev/stderr"; next }
    if (NF == 2 || $3 == arch) print $1
  }' "$list" > "$t/listed" 2> "$t/unreadable"
sort -u -o "$t/listed" "$t/listed"

# Every ELF file: what it needs, where its run path points, its interpreter; every name the bundle holds.
: > "$t/needs"; : > "$t/held"; : > "$t/runpaths"; : > "$t/interpreters"
n=0
while IFS= read -r -d '' f; do
  [ "$(head -c 4 "$f" | od -An -tx1 | tr -d ' \n')" = 7f454c46 ] || continue
  n=$((n + 1))
  rel=${f#"$b"/}
  dir=$(dirname "$f")
  dyn=$("$readelf" -d -W "$f") || { echo "host-sonames: readelf cannot read $rel"; exit 1; }
  soname=$(awk -F'[][]' '/\(SONAME\)/ {print $2}' <<< "$dyn")
  [ -z "$soname" ] || printf '%s\n' "$soname" >> "$t/held"
  mapfile -t paths < <(awk -F'[][]' '/\((RUNPATH|RPATH)\)/ {print $2}' <<< "$dyn" | tr ':' '\n' | sed '/^$/d')
  dirs=()
  for p in "${paths[@]}"; do
    q=$p
    case "$q" in '${ORIGIN}' | '${ORIGIN}'/*) q='$ORIGIN'${q#'${ORIGIN}'} ;; esac
    case "$q" in
      '$ORIGIN' | '$ORIGIN'/*)
        d=$(realpath -m -- "$dir${q#'$ORIGIN'}")
        if inside "$d"; then dirs+=("$d"); continue; fi ;;
    esac
    printf 'runpath %s %s\n' "$p" "$rel" >> "$t/runpaths"
  done
  while IFS= read -r need; do
    [ -n "$need" ] || continue
    carried=false
    if carriedIn "$b/lib" "$need"; then
      carried=true
    else
      for d in "${dirs[@]}"; do carriedIn "$d" "$need" && { carried=true; break; }; done
    fi
    $carried || printf '%s\t%s\n' "$need" "$rel" >> "$t/needs"
  done < <(awk -F'[][]' '/\(NEEDED\)/ {print $2}' <<< "$dyn")
  interp=$("$readelf" -l -W "$f" 2>/dev/null | sed -n 's/.*Requesting program interpreter: \(.*\)\]$/\1/p')
  if [ -n "$interp" ]; then
    printf '%s\t%s\n' "${interp##*/}" "$rel" >> "$t/needs"
    [ "$interp" = "$loader" ] || printf 'interpreter %s %s\n' "$interp" "$rel" >> "$t/interpreters"
  fi
done < <(find "$b" -type f -print0 | sort -z)
# A regular file found here is the bundle's own; a link holds its name only if it ends in the bundle.
find "$b" -type f -printf '%f\n' >> "$t/held"
: > "$t/outside"
while IFS= read -r -d '' h; do
  if r=$(realpath -e -- "$h" 2>/dev/null) && inside "$r"; then printf '%s\n' "${h##*/}" >> "$t/held"
  else printf 'outside %s %s\n' "${h#"$b"/}" "$(readlink -- "$h")" >> "$t/outside"; fi
done < <(find "$b" -type l -print0)
sort -u -o "$t/held" "$t/held"
cut -f1 "$t/needs" | sort -u > "$t/needed"

bad=0
report() {  # <heading> <lines>
  [ -n "$2" ] || return 0
  echo "$1"
  printf '%s\n' "$2" | sed 's/^/  /'
  bad=1
}
report "lines of the list the gate cannot read:" "$(cat "$t/unreadable")"
report "names the bundle needs from the host that the list does not name for $arch:" "$(
  comm -23 "$t/needed" "$t/listed" | while IFS= read -r s; do
    c=$(awk -F'\t' -v s="$s" '$1 == s' "$t/needs" | wc -l)
    e=$(awk -F'\t' -v s="$s" '$1 == s {print $2; exit}' "$t/needs")
    echo "unlisted $s $c files, e.g. $e"
  done)"
report "names the list gives for $arch that nothing in the bundle needs:" "$(comm -13 "$t/needed" "$t/listed" | sed 's/^/unneeded /')"
report "names the bundle holds where the loader does not look for the file that needs them:" "$(
  comm -12 "$t/needed" "$t/held" | while IFS= read -r s; do
    echo "elsewhere $s $(awk -F'\t' -v s="$s" '$1 == s {print $2; exit}' "$t/needs")"
  done)"
report "run path folders outside the bundle:" "$(sort -u "$t/runpaths")"
report "programs whose interpreter is not $arch's loader ($loader):" "$(cat "$t/interpreters")"
report "links that leave the bundle, or lead nowhere:" "$(sort "$t/outside")"
if [ "$n" -eq 0 ] || [ ! -s "$t/needed" ]; then
  echo "host-sonames: $n ELF files and no name from the host (vacuous)"
  bad=1
fi
echo "host-sonames: $n ELF files; $(wc -l < "$t/needed") names from the host for $arch: $(tr '\n' ' ' < "$t/needed")"
exit "$bad"

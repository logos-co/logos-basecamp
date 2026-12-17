#!/usr/bin/env bash
# [G1202] glibc-gate.sh <folder>: what the ELF files under <folder> ask of the host's glibc, libstdc++ and
# libgcc_s, against the floor's own libraries (Ubuntu 26.04's, set by nix/glibc-gate.nix):
#
#   FLOOR_GLIBC    highest GLIBC_2.* the floor's glibc defines         (2.43)
#   FLOOR_ABI      the GLIBC_ABI_* markers it defines, space-separated  (a file asking for another is refused)
#   FLOOR_GLIBCXX  FLOOR_CXXABI  FLOOR_GCC                              (3.4.35, 1.3.17, 14.0.0)
#
# Prints one line per finding under a heading and exits 1 if there is any. A version name in these families
# that is not a number is a finding too, since the gate has no limit for it: GLIBC_PRIVATE is glibc's own, and
# a public one such as CXXABI_TM_1 would need a written allowance here first.
#
# The versions are read where the loader reads them: when a file's dynamic section names version needs
# (DT_VERNEED) and objdump, which reads the section table, shows none, that is a finding too.
#
# Links are not followed, so each file is read once. A function missing from a library without symbol
# versions (harfbuzz, fontconfig) is not seen here: scripts/linux-floor-check.sh starts the AppImage on the
# floor itself.
set -euo pipefail
root=${1:?usage: glibc-gate.sh <folder>}
: "${FLOOR_GLIBC:?}" "${FLOOR_GLIBCXX:?}" "${FLOOR_CXXABI:?}" "${FLOOR_GCC:?}" "${FLOOR_ABI?}"
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
: > "$work/needs"      # <version> <file>
: > "$work/hidden"     # <file>
elves=0
while IFS= read -r -d "" f; do
  [ "$(head -c 4 "$f" | od -An -tx1 | tr -d ' \n')" = 7f454c46 ] || continue
  elves=$((elves + 1))
  rel=${f#"$root"/}
  refs=$(objdump -p "$f") || { echo "glibc gate: objdump cannot read $rel"; exit 1; }
  refs=$(awk '/^Version References:/ { r = 1; next } r && /^$/ { r = 0 } r && $1 ~ /^0x/ { print $NF }' <<< "$refs")
  dynamic=$(readelf -d -W "$f") || { echo "glibc gate: readelf cannot read $rel"; exit 1; }
  if [ -z "$refs" ] && grep -q '(VERNEED)' <<< "$dynamic"; then
    echo "$rel" >> "$work/hidden"
  fi
  [ -z "$refs" ] || sed "s|\$| $rel|" <<< "$refs" >> "$work/needs"
done < <(find "$root" -type f -print0)

[ "$elves" -gt 0 ] || { echo "glibc gate: no ELF file read (vacuous)"; exit 1; }

# <prefix> <limit>: the needs of that family whose number is above the limit.
over() {
  awk -v p="$1" -v lim="$2" '
    function above(a, b,   x, y, i, n, m) {
      n = split(a, x, "."); m = split(b, y, ".")
      for (i = 1; i <= (n > m ? n : m); i++)
        if (x[i] + 0 != y[i] + 0) return x[i] + 0 > y[i] + 0
      return 0
    }
    index($1, p) == 1 {
      v = substr($1, length(p) + 1)
      if (v ~ /^[0-9]+(\.[0-9]+)*$/ && above(v, lim)) print "  " $1 " " $2
    }' "$work/needs" | sort -u
}
highest() {
  { grep -oE "^$1[0-9]+(\.[0-9]+)*" "$work/needs" || true; } | sort -uV | tail -1
}
echo "glibc gate: $elves ELF files; highest needs $(highest GLIBC_2. | sed 's/^$/none/') $(highest GLIBCXX_ | sed 's/^$/-/')" \
  "$(highest CXXABI_ | sed 's/^$/-/') $(highest GCC_ | sed 's/^$/-/')"
echo "glibc gate: floor GLIBC_$FLOOR_GLIBC GLIBCXX_$FLOOR_GLIBCXX CXXABI_$FLOOR_CXXABI GCC_$FLOOR_GCC; markers ${FLOOR_ABI:-none}"

bad=0
report() {  # <heading> <lines>
  [ -n "$2" ] || return 0
  echo "glibc gate: $1"
  printf '%s\n' "$2"
  bad=1
}
report "files needing more than GLIBC_$FLOOR_GLIBC:" "$(over GLIBC_ "$FLOOR_GLIBC")"
report "files needing more than GLIBCXX_$FLOOR_GLIBCXX:" "$(over GLIBCXX_ "$FLOOR_GLIBCXX")"
report "files needing more than CXXABI_$FLOOR_CXXABI:" "$(over CXXABI_ "$FLOOR_CXXABI")"
report "files needing more than GCC_$FLOOR_GCC:" "$(over GCC_ "$FLOOR_GCC")"
report "GLIBC_ABI_* markers the floor's glibc lacks, so it refuses the file:" "$(
  awk -v ok=" $FLOOR_ABI " '$1 ~ /^GLIBC_ABI_/ && index(ok, " " $1 " ") == 0 { print "  " $1 " " $2 }' "$work/needs" | sort -u)"
report "version names without a number, which this gate has no limit for:" "$(
  awk '$1 ~ /^(GLIBC|GLIBCXX|CXXABI|GCC)_/ && $1 !~ /^GLIBC_ABI_/ && $1 !~ /^[A-Z]+_[0-9]+(\.[0-9]+)*$/ { print "  " $1 " " $2 }' \
    "$work/needs" | sort -u)"
report "files whose dynamic section names version needs that objdump does not show:" "$(sed 's/^/  - /' "$work/hidden")"
if ! grep -q '^GLIBC_2\.' "$work/needs"; then
  echo "glibc gate: no GLIBC_2.* version read (vacuous)"
  bad=1
fi
exit "$bad"

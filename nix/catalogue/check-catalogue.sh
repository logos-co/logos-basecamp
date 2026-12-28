#!/usr/bin/env bash
# Reads an offline catalogue [G1479] with `lcn-pkg` and prints a line for each package: its name, its version, its object.
#
#   check-catalogue.sh [--platform OS/ARCH]... LCN_PKG KEY.pub FOLDER NAME...
#
# It fails unless the folder has a package of each NAME and nothing else, and KEY.pub's key has signed every one. Name and
# version come from the signed manifest. Without --platform it is this machine's.
set -euo pipefail
export LC_ALL=C

die() { echo "check-catalogue: $*" >&2; exit 1; }

platforms=()
while [ "${1:-}" = --platform ]; do platforms+=("--platform:$2"); shift 2; done
[ "${#platforms[@]}" -gt 0 ] || platforms=(--platform:)
[ $# -ge 4 ] || die "LCN_PKG, KEY.pub, FOLDER and the names are needed"
lcn_pkg=$1 pub=$2 folder=$3
shift 3
read -r kid public_key < "$pub"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
names=$(printf ',"%s"' "$@")
echo "{\"anchors\":[{\"kid\":\"$kid\",\"public_key\":\"$public_key\",\"packages\":[${names#,}]}]}" > "$work/trust.json"

for object in "$folder"/objects/*; do
  # `repo-sync` puts the document itself there too.
  if cmp -s "$object" "$folder/catalog.cbor"; then continue; fi
  for platform in "${platforms[@]}"; do
    "$lcn_pkg" verify "$object" --trust:"$work/trust.json" "$platform" > "$work/report" || die "$object was refused"
  done
  read -r _ name version < "$work/report"
  echo "$name $version $(basename "$object")"
done > "$work/packages"

[ "$(cut -d' ' -f1 "$work/packages" | sort)" = "$(printf '%s\n' "$@" | sort)" ] \
  || die "$folder has $(cut -d' ' -f1 "$work/packages" | tr '\n' ' ')and not exactly: $*"
sort "$work/packages"

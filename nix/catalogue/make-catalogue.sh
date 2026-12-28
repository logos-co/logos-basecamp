#!/usr/bin/env bash
# Makes an offline catalogue [G1479]: a folder with `catalog.cbor`, `objects/<BLAKE3-256>` and `README.txt`. Each app is one
# signed package that holds the variants of all given systems.
#
#   make-catalogue.sh --out DIR --pub KEY.pub --key KEY [--sequence N] STAGES...
#
# STAGES: one folder for each system, with a folder for each app that holds its unsigned `manifest.cbor` and `variants/`:
# what `nix build .#catalogue-stages` makes on that system. The variants stand in the packages in the order of the folders.
# KEY.pub: one line, the key's kid and its 96 hex digits. KEY: the file that `lcn-pkg keygen` writes.
#
# A Nix build runs this with the test key. The real key never enters a Nix build, whose inputs everybody on the machine can
# read: with that key it is run by hand, `nix run .#make-catalogue -- ...`.
set -euo pipefail
export LC_ALL=C
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)

die() { echo "make-catalogue: $*" >&2; exit 1; }

out='' pub='' key=''
# A session begins with an empty catalogue of number 1, and the Package Manager takes no other one with that number. It
# counts only for who pins this document with `logosctl`.
sequence=2
stages=()
while [ $# -gt 0 ]; do
  case "$1" in
    --out) out=${2:?--out needs a folder}; shift 2 ;;
    --pub) pub=${2:?--pub needs a file}; shift 2 ;;
    --key) key=${2:?--key needs a file}; shift 2 ;;
    --sequence) sequence=${2:?--sequence needs a number}; shift 2 ;;
    -*) die "unknown option $1" ;;
    *) stages+=("${1%/}"); shift ;;
  esac
done
[ -n "$out" ] && [ -n "$pub" ] && [ -n "$key" ] && [ "${#stages[@]}" -gt 0 ] || die "--out, --pub, --key and the stages are needed"
[ ! -e "$out" ] || die "$out is there already"
read -r kid public_key < "$pub" || die "$pub does not end with a line break"
[[ $kid =~ ^[a-z0-9-]+$ && $public_key =~ ^[0-9a-f]{96}$ ]] || die "$pub is not a kid and 96 hex digits"

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT
mkdir -p "$work/repo" "$work/catalogue"

names=()
for folder in "${stages[0]}"/*/; do names+=("$(basename "$folder")"); done
for stage in "${stages[@]}"; do
  [ "$(ls "$stage")" = "$(printf '%s\n' "${names[@]}")" ] || die "$stage has not the same apps as ${stages[0]}"
done

systems=''
for name in "${names[@]}"; do
  merge=()
  for stage in "${stages[@]}"; do merge+=("--stage:$stage/$name"); done
  lcn-pkg merge-stages "${merge[@]}" --out:"$work/merged/$name" --json > "$work/merged.json"
  [ "$(jq -r .package "$work/merged.json")" = "$name" ] || die "the folder $name holds another package"
  has=$(jq -r '.variants | join(" ")' "$work/merged.json")
  [ "$has" = "${systems:=$has}" ] || die "$name is for $has, and the others are for $systems"
  lcn-pkg sign "$work/merged/$name/manifest.cbor" --kid:"$kid" --key:"$key" --out:"$work/$name.cose" > /dev/null
  lcn-pkg lgx pack --manifest:"$work/merged/$name/manifest.cbor" --cose:"$work/$name.cose" \
    --variants:"$work/merged/$name/variants" --out:"$work/repo/$name.lgx" > /dev/null
done

lcn-pkg repo-sync --dir:"$work/repo" --storage:local --sequence:"$sequence" \
  --objects-dir:"$work/catalogue/objects" --out:"$work/catalogue/catalog.cbor" > /dev/null

# As it will be read, and for each system: a package's files are held to their hashes for one system at a time.
platforms=()
for system in $systems; do platforms+=(--platform "${system/-//}"); done
packages=$(bash "$here/check-catalogue.sh" "${platforms[@]}" lcn-pkg "$pub" "$work/catalogue" "${names[@]}")

# The same form as in Basecamp: the first 8 bytes of the key's BLAKE3-256.
fingerprint=$(tr a-f A-F <<< "$public_key" | tr -d '\n' | basenc --base16 -d | b3sum --no-names | cut -c1-16 | tr a-f A-F | sed 's/..../& /g; s/ $//')
{
  echo 'Apps for Logos Basecamp: an offline catalogue'
  echo '============================================='
  if ! bash "$here/release-key.sh" "$pub" 2> /dev/null; then
    printf '\n%s\n' 'FOR TESTS ONLY. Everybody can sign with the key of this catalogue: do not trust it where you work.'
  fi
  cat <<TEXT

Logos Basecamp comes without these apps. Unpack this folder and choose it in Basecamp's
settings under "Add an offline catalogue". The apps are then in Basecamp's list, and you
install each one that you want.

Publisher's key: $kid
Fingerprint:     $fingerprint

Basecamp shows a fingerprint before it trusts anything. Go by that one: this text is not
signed, and whoever changes the folder can change it too.

Apps, for ${systems// /, }:
TEXT
  while read -r name version _; do echo "  $name $version"; done <<< "$packages"
} > "$work/catalogue/README.txt"

mkdir -p "$(dirname -- "$out")"
cp -R "$work/catalogue" "$out"
echo "$out: ${#names[@]} apps for $systems, signed with $kid ($fingerprint)"

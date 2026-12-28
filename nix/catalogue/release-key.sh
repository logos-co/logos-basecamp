#!/usr/bin/env bash
# Fails when KEY.pub holds the key of the tests, whose private half is in this folder for everybody. For a release [G1479].
#
#   release-key.sh KEY.pub
set -euo pipefail
here=$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)
read -r kid public_key < "$1"
read -r test_kid test_public_key < "$here/test.pub"
if [ "$kid" = "$test_kid" ] || [ "$public_key" = "$test_public_key" ]; then
  echo "FATAL: $1 holds the test key. A release needs the publisher's own key [G1479, docs/decisions.md]." >&2
  exit 1
fi
[[ $public_key =~ ^[0-9a-f]{96}$ ]] || { echo "FATAL: $1 holds no public key" >&2; exit 1; }

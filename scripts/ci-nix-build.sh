#!/usr/bin/env bash
# `nix build INSTALLABLE [ARGS...]` for CI.
#
# On GitHub's own runners (16 GB; fork PRs build there) it evaluates first and
# builds the derivation in a second nix. Evaluating a Windows target takes over
# 11 GiB, which `nix build` holds while it compiles, and the runner died seconds
# into compiling. It also watches memory there: a notice reaches GitHub at
# once, so it outlives a runner that dies.
#
# Anywhere else it is plain `nix build`.
set -euo pipefail

if [ "${RUNNER_ENVIRONMENT:-}" != github-hosted ]; then
    exec nix build "$@"
fi

installable=$1
shift

watch_memory() {
    local lowest=999999 available
    trap 'kill "${!:-}" 2>/dev/null || true; echo "Lowest available memory: $lowest MB"; exit 0' TERM
    while :; do
        available=$(awk '/^MemAvailable:/ {print int($2 / 1024)}' /proc/meminfo)
        if [ "$available" -lt "$lowest" ]; then lowest=$available; fi
        if [ "$available" -lt 1024 ]; then
            echo "::notice::Memory low: $available MB available," \
                 "$(free -m | awk '/^Swap:/ {print $3}') MB of swap used"
        fi
        sleep 10 & wait $!
    done
}

watch_memory &
watcher=$!
status=0
if drv=$(nix eval --raw "$installable.drvPath"); then
    nix build "$drv^*" "$@" || status=$?
else
    status=$?
fi
kill "$watcher" 2>/dev/null && wait "$watcher" || true
exit "$status"

#!/usr/bin/env bash
# scripts/run-full-stack.sh — Build and launch Logos Basecamp with all 8 Q5 UI apps
# and (optionally) all live protocol modules from `logos-node-nim` (`lcn-node`).
#
# Builds the merged daemon configuration and wires all least-privilege grants
# exclusively via first-class `logosctl` commands (no external Python CBOR
# scripts, no `b3sum` shelling, no `roots.json` scraping).
#
# Uses an ephemeral local development signing key inside `--work-dir` (for local
# testing and development only; never touches default user profiles).
set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" && pwd)"
REPO_ROOT="$(cd -- "$SCRIPT_DIR/.." && pwd)"

MODE="with-node"           # with-node | apps-only
NETWORK="devnet"           # devnet | testnet-0.4
FORM_B_LINUX=0             # 1 = build/run Linux .#app-form-b (zero Wayland)
NO_INSTALL=0               # 1 = load catalog only, let user click Install in UI
ACTION="run"               # run | grant-installed | check-node-app | status | stop
WORK_DIR="/tmp/lcn-bc"
NODE_FLAKE="github:logos-co/logos-node-nim"
BASECAMP_FLAKE="$REPO_ROOT"
WAIT_TIMEOUT=120

usage() {
  cat <<'EOF'
Usage: scripts/run-full-stack.sh [OPTIONS]

Build and launch Logos Basecamp with all 8 Q5 UI apps and live protocol modules.

Modes:
  --with-node           Include live protocol modules from lcn-node (default)
  --apps-only           Skip protocol modules; build/run Basecamp + all 8 Q5 UI apps
  --network NET         lcn-node network profile: devnet (default) or testnet-0.4
  --form-b              Linux only: build/run non-Wayland Form B (.#app-form-b)
  --no-install          Load local catalog only; install apps interactively in UI

Actions:
  --grant-installed     Discover already-installed <app>_backend instances and wire
                        their protocol + consent_prompt + intents_module grants online
  --check-node-app      Open the blockchain app in a running session with a node, and check that
                        what it shows comes from the node (stops and starts the blockchain module)
  --status              Show logosctl status, policy revision, modules, routes, and Form B group ui
  --stop                Stop the running logosd session under --work-dir

Paths & Flakes:
  --work-dir DIR        Working/session root (default: /tmp/lcn-bc; keep short on macOS)
  --node-flake REF      logos-node-nim flake ref (default: github:logos-co/logos-node-nim)
  --basecamp-flake REF  logos-basecamp flake ref (default: this repo checkout)
  -h, --help            Show this help

Optional Prebuilt Path Env Overrides (for local --override-input builds):
  BASECAMP_OUT, LCN_NODE_OUT, CHAT_MOD_OUT, LEZ_CORE_OUT, LEZ_IDX_OUT,
  LCN_PKG, LCN_VIEWSTUB, QML_CHECK, JQ

Examples:
  ./scripts/run-full-stack.sh --apps-only
  ./scripts/run-full-stack.sh --network devnet
  ./scripts/run-full-stack.sh --network testnet-0.4 --form-b
  ./scripts/run-full-stack.sh --no-install && ./scripts/run-full-stack.sh --grant-installed
  ./scripts/run-full-stack.sh --check-node-app
  ./scripts/run-full-stack.sh --status
  ./scripts/run-full-stack.sh --stop
EOF
}

while [ $# -gt 0 ]; do
  case "$1" in
    --with-node)       MODE="with-node"; shift ;;
    --apps-only)       MODE="apps-only"; shift ;;
    --network)         NETWORK="${2:?missing value for --network}"; shift 2 ;;
    --form-b)          FORM_B_LINUX=1; shift ;;
    --no-install)      NO_INSTALL=1; shift ;;
    --grant-installed) ACTION="grant-installed"; shift ;;
    --check-node-app)  ACTION="check-node-app"; shift ;;
    --status)          ACTION="status"; shift ;;
    --stop)            ACTION="stop"; shift ;;
    --work-dir)        WORK_DIR="${2:?missing value for --work-dir}"; shift 2 ;;
    --node-flake)      NODE_FLAKE="${2:?missing value for --node-flake}"; shift 2 ;;
    --basecamp-flake)  BASECAMP_FLAKE="${2:?missing value for --basecamp-flake}"; shift 2 ;;
    -h|--help)         usage; exit 0 ;;
    *)                 echo "Unknown option: $1" >&2; usage >&2; exit 2 ;;
  esac
done

case "$NETWORK" in
  devnet|testnet-0.4) ;;
  *) echo "Error: --network must be 'devnet' or 'testnet-0.4' (got '$NETWORK')" >&2; exit 2 ;;
esac

OS="$(uname -s)"
ARCH="$(uname -m)"
IS_FORM_B=0
STUB_PLATFORM=""
BASECAMP_ATTR="app"

if [ "$OS" = "Darwin" ]; then
  IS_FORM_B=1
  STUB_PLATFORM="darwin-arm64"
  if [ "$ARCH" = "x86_64" ]; then STUB_PLATFORM="darwin-x86_64"; fi
elif [ "$OS" = "Linux" ]; then
  if [ "$FORM_B_LINUX" = "1" ]; then
    IS_FORM_B=1
    BASECAMP_ATTR="app-form-b"
  fi
  STUB_PLATFORM="linux-x86_64"
  if [ "$ARCH" = "aarch64" ] || [ "$ARCH" = "arm64" ]; then STUB_PLATFORM="linux-aarch64"; fi
else
  echo "Error: unsupported OS '$OS' (use tests/windows/run-basecamp-win-e2e.ps1 on Windows)" >&2
  exit 1
fi

# Programs are run from the work directory, also by --status, --stop and --grant-installed, and the
# default one is where every user of the machine can make a directory. So one that is there already must
# be this user's own, and no link to another place.
while [ "$WORK_DIR" != "/" ] && [ "${WORK_DIR%/}" != "$WORK_DIR" ]; do WORK_DIR="${WORK_DIR%/}"; done
if [ -L "$WORK_DIR" ] || { [ -e "$WORK_DIR" ] && { [ ! -d "$WORK_DIR" ] || [ ! -O "$WORK_DIR" ]; }; }; then
  echo "Error: $WORK_DIR is not a directory of this user (a link, or somebody else's): nothing in it is run." >&2
  echo "Remove it, or give another one with --work-dir." >&2
  exit 1
fi

SESS="$WORK_DIR/s"
USER_DIR="$WORK_DIR/u"
NODE_DIR="$WORK_DIR/n"
FILES_DIR="$WORK_DIR/files"
CAT_DIR="$WORK_DIR/cat"
BUNDLE_LINK="$WORK_DIR/basecamp-out"
BLOCKCHAIN_LCNBD="$WORK_DIR/blockchain_module.lcnbd"
MODE_FILE="$WORK_DIR/mode"
NETWORK_FILE="$WORK_DIR/network"

find_logosctl() {
  if [ -x "$BUNDLE_LINK/bin/logosctl" ]; then
    echo "$BUNDLE_LINK/bin/logosctl"
    return
  fi
  echo "Error: no built Basecamp found at $BUNDLE_LINK (run without --status/--stop first)" >&2
  exit 1
}

find_module_lib() {
  local pkg_dir="$1" stem="$2"
  local ext="so"
  if [ "$OS" = "Darwin" ]; then ext="dylib"; fi
  if [ -f "$pkg_dir/lib/lib${stem}.${ext}" ]; then
    echo "$pkg_dir/lib/lib${stem}.${ext}"
  elif [ -f "$pkg_dir/lib/${stem}.${ext}" ]; then
    echo "$pkg_dir/lib/${stem}.${ext}"
  else
    echo "Error: library ${stem}.${ext} not found under ${pkg_dir}/lib" >&2
    exit 1
  fi
}

# A logosctl call whose output is not shown or goes to another program. logosctl prints a JSON error on
# stdout, so without this a step that fails ends the script without its reason.
ctl_out() {
  local out rc=0
  out=$("$@") || rc=$?
  if [ "$rc" -ne 0 ]; then
    printf 'Error: %s\n' "${out:-$* ended with $rc}" >&2
    return "$rc"
  fi
  printf '%s\n' "$out"
}

extract_wrapper_var() {
  local wrapper="$1" var="$2"
  sed -n "s/^export ${var}=['\"]\{0,1\}\([^'\"]*\)['\"]\{0,1\}$/\1/p" "$wrapper" | head -n 1
}

if [ "$ACTION" = "status" ]; then
  CTL="$(find_logosctl)"
  "$CTL" --session-dir "$SESS" status || true
  echo "--- policy ---"
  "$CTL" --session-dir "$SESS" policy revision || true
  echo "--- modules ---"
  "$CTL" --session-dir "$SESS" module ls || true
  echo "--- routes ---"
  "$CTL" --session-dir "$SESS" route ls || true
  if [ "$IS_FORM_B" = "1" ]; then
    echo "--- Form B group ui ---"
    "$CTL" --session-dir "$SESS" group ls ui || true
  fi
  exit 0
fi

if [ "$ACTION" = "stop" ]; then
  if [ ! -d "$SESS" ]; then
    echo "No session at $SESS: nothing to stop"
    exit 0
  fi
  CTL="$(find_logosctl)"
  rc=0
  "$CTL" --session-dir "$SESS" daemon stop --wait || rc=$?
  if [ "$rc" -eq 0 ]; then
    echo "Stopped session at $SESS"
  else
    echo "Error: daemon stop did not confirm that the session at $SESS ended (status $rc, its reason is above)" >&2
  fi
  exit "$rc"
fi

# Resolve Nix helper binaries (`lcn-pkg`, `lcn-viewstub`, `logos-qml-check`, `jq`).
resolve_tools() {
  if [ -n "${LCN_PKG:-}" ] && [ -x "${LCN_PKG}" ] \
    && [ -n "${LCN_VIEWSTUB:-}" ] && [ -x "${LCN_VIEWSTUB}" ] \
    && [ -n "${QML_CHECK:-}" ] && [ -x "${QML_CHECK}" ] \
    && [ -n "${JQ:-}" ] && [ -x "${JQ}" ]; then
    return
  fi

  local nix_arch="$ARCH"
  if [ "$nix_arch" = "arm64" ]; then nix_arch="aarch64"; fi
  local sys
  if [ "$OS" = "Darwin" ]; then
    sys="${nix_arch}-darwin"
  else
    sys="${nix_arch}-linux"
  fi
  echo "== Resolving Nix tool packages ($sys) =="
  TOOLS_DIR=$(nix build --no-link --print-out-paths --impure --expr \
    "let f = builtins.getFlake \"${BASECAMP_FLAKE}\"; pkgs = f.inputs.logos-qt-host.lib.hostPkgsFor \"${sys}\"; in pkgs.symlinkJoin { name = \"bc-stack-tools\"; paths = [ f.inputs.logos-core-nim.packages.\"${sys}\".lcn-pkg f.inputs.logos-qt-host.packages.\"${sys}\".default f.inputs.logos-qt-host.packages.\"${sys}\".lcn-view-kit pkgs.jq ]; }")

  LCN_PKG="$TOOLS_DIR/bin/lcn-pkg"
  LCN_VIEWSTUB="$TOOLS_DIR/bin/lcn-viewstub"
  QML_CHECK="$TOOLS_DIR/bin/logos-qml-check"
  JQ="$TOOLS_DIR/bin/jq"
}

issue_full_grant() {
  local ctl="$1" target="$2" contract="$3" provider="$4"
  shift 4
  ctl_out "$ctl" --session-dir "$SESS" grant issue \
    --target "$target" \
    --contract "$contract" \
    --provider "$provider" \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call \
    --action subscribe-event "$@" >/dev/null
}

issue_call_grant() {
  local ctl="$1" target="$2" contract="$3" provider="$4"
  shift 4
  ctl_out "$ctl" --session-dir "$SESS" grant issue \
    --target "$target" \
    --contract "$contract" \
    --provider "$provider" \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call "$@" >/dev/null
}

# Wire least-privilege protocol + consent_prompt + intents_module grants for all installed backends.
# Resolves live protocol contract roots from `logosctl --json module ls` and narrowed method
# subtree roots directly via `logosctl grant issue --contract @file.lcnbd --method <name>`.
# The line printed for a backend names the grants that were made, and no other. With a node
# every contract must be there: one that is missing ends the script (`need`).
wire_backend_grants() {
  local ctl="$1"
  local backend="" inst="" granted="" skipped=""
  local mods_json
  mods_json=$(ctl_out "$ctl" --session-dir "$SESS" --json module ls)

  find_inst() {
    "$JQ" -r --arg m "$1" '(.result.modules // .modules // .)[] | select(.module == $m) | .instance // empty' <<< "$mods_json" | head -n 1
  }
  inst_primary_root() {
    "$JQ" -r --arg i "$1" '(.result.modules // .modules // .)[] | select(.instance == $i) | .primary_contract.schema_root // empty' <<< "$mods_json" | head -n 1
  }
  inst_extends_roots() {
    "$JQ" -r --arg i "$1" '(.result.modules // .modules // .)[] | select(.instance == $i) | .extends[]?.schema_root // empty' <<< "$mods_json"
  }

  # need WHAT ROOT_OR_FILE: whether the grant can be made. Without one the line says so, or,
  # with a node, the script ends.
  need() {
    if [ -n "$2" ]; then
      granted="${granted:+$granted, }$1"
      return 0
    fi
    if [ "$MODE" = "with-node" ]; then
      echo "Error: $inst ($backend) needs $1, and the session has no contract for it" >&2
      exit 1
    fi
    skipped="${skipped:+$skipped, }$1"
    return 1
  }
  # full PROVIDER ROOT
  full() {
    if need "$1" "$2"; then issue_full_grant "$ctl" "$inst" "$2" "$1"; fi
  }
  consent() {
    if need consent_prompt "$r_consent"; then issue_call_grant "$ctl" "$inst" "$r_consent" "shell"; fi
  }
  intents() {
    if need "intents(3 methods)" "$intents_lcnbd"; then
      issue_call_grant "$ctl" "$inst" "@$intents_lcnbd" "intents" "${intents_method_args[@]}"
    fi
  }
  # The backend's instance, if the app is installed.
  find_backend() {
    backend="$1"
    granted=""
    skipped=""
    inst="$(find_inst "$1")" || exit 1 # the caller's `if` turns `set -e` off here
    [ -n "$inst" ]
  }
  report() {
    echo "  [GRANT] $inst ($backend) -> ${granted:-nothing}${skipped:+ (not in this session: $skipped)}"
  }

  local r_storage r_delivery r_rln r_lez_rln r_mac r_blockchain r_openmetrics r_chat r_lez_core r_lez_indexer
  local r_consent intents_lcnbd
  r_storage="$(inst_primary_root storage)"
  r_delivery="$(inst_primary_root delivery)"
  r_rln="$(inst_primary_root rln)"
  r_lez_rln="$(inst_primary_root lez_rln)"
  r_mac="$(inst_primary_root membership_alloc)"
  r_blockchain="$(inst_primary_root blockchain)"
  r_openmetrics="$(inst_primary_root openmetrics)"
  r_chat="$(inst_primary_root chat)"
  r_lez_core="$(inst_primary_root lez_core)"
  r_lez_indexer="$(inst_primary_root lez_indexer)"

  r_consent=""
  if [ -f "$BUNDLE_LINK/share/logos-basecamp/contracts/consent_prompt.root" ]; then
    r_consent="$(tr -d '\r\n' < "$BUNDLE_LINK/share/logos-basecamp/contracts/consent_prompt.root")"
  fi
  intents_lcnbd="$BUNDLE_LINK/lib/logos-core/logos_intents_module.lcnbd"
  if [ ! -f "$intents_lcnbd" ] || [ -z "$(inst_primary_root intents)" ]; then
    intents_lcnbd=""
  fi
  local -a intents_method_args=(
    --method invoke_intent
    --method get_intent_result
    --method cancel_intent
  )

  # 1. storage_ui_backend -> storage
  if find_backend storage_ui_backend; then
    full storage "$r_storage"
    report
  fi

  # 2. chat_ui_backend -> chat
  if find_backend chat_ui_backend; then
    full chat "$r_chat"
    report
  fi

  # 3. openmetrics_ui_backend -> openmetrics
  if find_backend openmetrics_ui_backend; then
    full openmetrics "$r_openmetrics"
    report
  fi

  # 4. blockchain_ui_backend -> blockchain (+ extended v2/v1 contracts) + narrowed intents_module
  if find_backend blockchain_ui_backend; then
    full blockchain "$r_blockchain"
    local ext_r ext_roots
    ext_roots="$(inst_extends_roots blockchain)"
    if need "blockchain's earlier contracts" "$ext_roots"; then
      while IFS= read -r ext_r; do
        if [ -n "$ext_r" ] && [ "$ext_r" != "$r_blockchain" ]; then
          issue_full_grant "$ctl" "$inst" "$ext_r" "blockchain"
        fi
      done <<< "$ext_roots"
    fi
    intents
    report
  fi

  # 5. delivery_demo_backend -> delivery, rln, lez_rln, membership_alloc + consent_prompt (shell)
  if find_backend delivery_demo_backend; then
    full delivery "$r_delivery"
    full rln "$r_rln"
    full lez_rln "$r_lez_rln"
    full membership_alloc "$r_mac"
    consent
    report
  fi

  # 6. lez_wallet_ui_backend -> lez_core, lez_indexer, read-only blockchain (exact 5 narrowed
  #    v3 methods resolved directly from blockchain_module.lcnbd — MRG-F2), narrowed intents_module,
  #    and consent_prompt (shell)
  if find_backend lez_wallet_ui_backend; then
    full lez_core "$r_lez_core"
    full lez_indexer "$r_lez_indexer"
    if need "blockchain(5 ro methods)" "$r_blockchain"; then
      if [ ! -f "$BLOCKCHAIN_LCNBD" ]; then
        echo "Error: missing $BLOCKCHAIN_LCNBD; cannot narrow lez_wallet_ui_backend to 5 read-only blockchain methods (MRG-F2)" >&2
        exit 1
      fi
      issue_call_grant "$ctl" "$inst" "@$BLOCKCHAIN_LCNBD" "blockchain" \
        --method blockchain.balance \
        --method blockchain.cryptarchia_info \
        --method blockchain.known_addresses \
        --method blockchain.network_info \
        --method blockchain.node_info
    fi
    intents
    consent
    report
  fi
}

if [ "$ACTION" = "grant-installed" ]; then
  # What the session was made with decides which contracts must be there.
  if [ -f "$MODE_FILE" ]; then MODE="$(cat "$MODE_FILE")"; fi
  resolve_tools
  CTL="$(find_logosctl)"
  echo "== Wiring online grants for installed <app>_backend instances =="
  wire_backend_grants "$CTL"
  echo "Done."
  exit 0
fi

# An app that reads from the node: opens the blockchain app through the shell, as a link does, and
# compares what its backend shows with the node's own answer.
check_node_app() {
  local ctl="$1" mods link_root back view answer before after tip state first limit until
  ask() { ctl_out "$ctl" --session-dir "$SESS" --timeout 30s --json call "$@" | "$JQ" -ec '.result'; }
  node() { ask blockchain_module "$1" --instance blockchain; }
  app() { ask blockchain_ui_backend "$1" --instance "$back"; }
  bad() { echo "FAIL: $*" >&2; exit 1; }

  mods=$(ctl_out "$ctl" --session-dir "$SESS" --json module ls)
  back=$("$JQ" -r '.result.modules[] | select(.module == "blockchain_ui_backend") | .instance' <<< "$mods")
  view=$("$JQ" -r '.result.modules[] | select(.module == "blockchain_ui_view") | .instance' <<< "$mods")
  [ -n "$back" ] && [ -n "$view" ] || bad "the blockchain app is not installed in this session"

  link_root="$(tr -d '\r\n' < "$BUNDLE_LINK/share/logos-basecamp/contracts/basecamp_shell_link.root")"
  answer=$(ask basecamp_shell open_link --instance shell --contract "$link_root" url=basecamp://app/logos-blockchain-ui)
  "$JQ" -e '.accepted == true' <<< "$answer" >/dev/null || bad "the shell did not open the app: $answer"
  ctl_out "$ctl" --session-dir "$SESS" --timeout 60s module wait blockchain_ui_backend --instance "$back" --state ready >/dev/null
  ctl_out "$ctl" --session-dir "$SESS" --timeout 60s module wait blockchain_ui_view --instance "$view" --state ready >/dev/null
  echo "  [OK] the shell opened the app: backend $back, view $view"

  # Twice: the app's tip lies between two answers of the node, and it rises. The second time comes with
  # the node's next block: the devnet makes one a second, a live network takes longer.
  limit=5
  if [ "$NETWORK" != "devnet" ]; then limit=60; fi
  first=""
  for _ in 1 2; do
    before=$(node cryptarchia_info)
    until=$((SECONDS + limit))
    while [ -n "$first" ] && "$JQ" -e --argjson f "$first" '.height <= $f' <<< "$before" >/dev/null; do
      [ "$SECONDS" -lt "$until" ] || bad "the node's own height did not rise above $first in $limit s ($NETWORK): $before"
      sleep 1
      before=$(node cryptarchia_info)
    done
    app refresh_overview >/dev/null
    state=$(app get_view_state)
    after=$(node cryptarchia_info)
    tip=$("$JQ" -r '.tip_height' <<< "$state")
    "$JQ" -ne --argjson b "$before" --argjson s "$state" --argjson a "$after" --argjson n "$(node node_info)" \
      '$s.sync_mode == "online" and $n.peer_id != null and $n.chain_id != null
       and $s.peer_id == $n.peer_id and $s.chain_id == $n.chain_id
       and ($s.tip_height | tonumber) >= $b.height and ($s.tip_height | tonumber) <= $a.height' >/dev/null \
      || bad "the app does not show the node: node $before, app $state, node $after"
    echo "  [OK] the app shows the node's tip: height $tip, node $("$JQ" -r '.height' <<< "$before") to $("$JQ" -r '.height' <<< "$after")"
    if [ -n "$first" ]; then
      [ "$tip" -gt "$first" ] || bad "the app's tip did not rise: $first, then $tip"
    fi
    first="$tip"
  done

  # The other way round: without the node the app must not go on as if nothing had happened.
  ctl_out "$ctl" --session-dir "$SESS" module stop blockchain_module --instance blockchain >/dev/null
  answer=$(app refresh_overview) || answer=null
  state=$(app get_view_state) || state=null
  ctl_out "$ctl" --session-dir "$SESS" module start blockchain_module --instance blockchain >/dev/null
  ctl_out "$ctl" --session-dir "$SESS" --timeout 90s module wait blockchain_module --instance blockchain --state ready >/dev/null
  "$JQ" -ne --argjson r "$answer" --argjson s "$state" '$r.failure != null and $s.sync_mode == "offline"' >/dev/null \
    || bad "the blockchain module was stopped and the app did not show it: $answer, $state"
  echo "  [OK] with the blockchain module stopped the app says offline: $("$JQ" -c '.failure' <<< "$answer")"

  # The module runs again, and the app has to find it by itself.
  for _ in $(seq 1 30); do
    answer=$(app refresh_overview) || answer=null
    if "$JQ" -e '.sync_mode == "online"' <<< "$answer" >/dev/null; then
      echo "  [OK] the module runs again and the app shows height $("$JQ" -r '.tip_height' <<< "$answer")"
      return 0
    fi
    sleep 1
  done
  bad "the blockchain module runs again and the app does not show it after 30 s: $answer"
}

if [ "$ACTION" = "check-node-app" ]; then
  if [ -f "$MODE_FILE" ]; then MODE="$(cat "$MODE_FILE")"; fi
  if [ -f "$NETWORK_FILE" ]; then NETWORK="$(cat "$NETWORK_FILE")"; fi
  [ "$MODE" = "with-node" ] || { echo "Error: this session has no node (--apps-only)" >&2; exit 2; }
  resolve_tools
  echo "== An app that reads from the node =="
  check_node_app "$(find_logosctl)"
  echo "Done."
  exit 0
fi

# ── Main run flow ──────────────────────────────────────────────────────────
# What this run started, stopped again when it does not get to its end (an error, Ctrl+C):
# lcn-node, which runs only until its configuration is written, and logosd, which stays only
# after a run that is complete.
NODE_PID=""
RELAUNCH_PID=""
LOGOSD_STARTED=0
COMPLETE=0
# lcn-node's own steps: the first INT is its clean stop, the second ends its logosd, the third kills it.
# Then the node itself is killed, so that this script always ends.
end_node() {
  local n
  for n in 1 2 3; do
    kill -INT "$NODE_PID" 2>/dev/null || break
    for _ in $(seq 1 20); do
      kill -0 "$NODE_PID" 2>/dev/null || break 2
      sleep 0.25
    done
    echo "  lcn-node (pid $NODE_PID) still runs $((n * 5)) s after the first signal" >&2
  done
  if kill -KILL "$NODE_PID" 2>/dev/null; then
    echo "  lcn-node did not end and was killed. If its logosd still runs, stop it with:" >&2
    echo "    '$CTL' --session-dir '$NODE_DIR/session' daemon stop --wait" >&2
  fi
  wait "$NODE_PID" 2>/dev/null || true
}
cleanup() {
  local rc=$?
  trap - EXIT
  trap '' HUP INT TERM
  if [ -n "$NODE_PID" ]; then end_node; fi
  if [ "$COMPLETE" = "0" ]; then
    if [ -n "$RELAUNCH_PID" ]; then
      kill "$RELAUNCH_PID" 2>/dev/null || true
      wait "$RELAUNCH_PID" 2>/dev/null || true
    fi
    if [ "$LOGOSD_STARTED" = "1" ]; then
      echo "== Not complete: stopping the logosd this run started ==" >&2
      "$CTL" --session-dir "$SESS" daemon stop --wait >/dev/null 2>&1 || true
    fi
  fi
  exit "$rc"
}
trap cleanup EXIT
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM

if [ -d "$SESS" ] && [ -x "$BUNDLE_LINK/bin/logosctl" ]; then
  echo "== Stopping previous session under $WORK_DIR =="
  "$BUNDLE_LINK/bin/logosctl" --session-dir "$SESS" daemon stop --wait 2>/dev/null || true
fi

chmod -R u+w "$WORK_DIR" 2>/dev/null || true
rm -rf "$WORK_DIR"
# Made here and for this user alone: a directory or link that somebody else put at the
# (predictable) path in between is an error.
mkdir -p "$(dirname -- "$WORK_DIR")"
mkdir -m 0700 "$WORK_DIR"
echo "$MODE" > "$MODE_FILE"
echo "$NETWORK" > "$NETWORK_FILE"
mkdir -p "$USER_DIR" "$FILES_DIR" "$CAT_DIR/repo" "$CAT_DIR/objects" "$CAT_DIR/unpack"

resolve_tools

echo "== 1. Building Basecamp (.#${BASECAMP_ATTR}) =="
if [ -z "${BASECAMP_OUT:-}" ]; then
  BASECAMP_OUT=$(nix build --no-link --print-out-paths "${BASECAMP_FLAKE}#${BASECAMP_ATTR}")
fi
ln -sfn "$BASECAMP_OUT" "$BUNDLE_LINK"
LAUNCHER="$BASECAMP_OUT/bin/LogosBasecamp"
CTL="$BASECAMP_OUT/bin/logosctl"
MODULE_HOST="$BASECAMP_OUT/libexec/logos-core/logos-module-host"
LINK_ROOT=$(tr -d '\r\n' < "$BASECAMP_OUT/share/logos-basecamp/contracts/basecamp_shell_link.root")

echo "== 2. Building verified local Q5 catalog from preinstalled .lgx packages =="
"$LCN_PKG" keygen --out:"$CAT_DIR/dev.key" > "$CAT_DIR/keygen.out"
PUB_HEX=$(grep -oE '[0-9a-fA-F]{96}' "$CAT_DIR/keygen.out" | head -n 1 | tr 'A-F' 'a-f')
[ -n "$PUB_HEX" ] || { echo "Error: failed to extract 96-hex public key" >&2; cat "$CAT_DIR/keygen.out" >&2; exit 1; }

USER_APPS=(
  "logos-storage-ui:storage_ui_backend:storage_ui_view"
  "logos-chat-ui:chat_ui_backend:chat_ui_view"
  "openmetrics-ui:openmetrics_ui_backend:openmetrics_ui_view"
  "logos-blockchain-ui:blockchain_ui_backend:blockchain_ui_view"
  "logos-delivery-demo:delivery_demo_backend:delivery_demo_view"
  "logos-lez-wallet-ui:lez_wallet_ui_backend:lez_wallet_ui_view"
)

cat > "$CAT_DIR/trust.json" <<EOF
{"anchors":[{"kid":"local-dev-key","public_key":"$PUB_HEX","packages":["logos-storage-ui","logos-chat-ui","openmetrics-ui","logos-blockchain-ui","logos-delivery-demo","logos-lez-wallet-ui"]}]}
EOF

for spec in "${USER_APPS[@]}"; do
  IFS=: read -r pkg backMod viewMod <<< "$spec"
  src_lgx=$(find "$BASECAMP_OUT/share/logos-basecamp/preinstalled" -maxdepth 1 -name "${pkg}-*.lgx" | head -n 1)
  [ -f "$src_lgx" ] || { echo "Error: missing preinstalled .lgx for $pkg" >&2; exit 1; }
  u="$CAT_DIR/unpack/$pkg"
  mkdir -p "$u"
  tar -xzf "$src_lgx" -C "$u"

  # Verify untouched format-1 stub byte-for-byte + logos-qml-check (TEST-C3).
  stub=$(find "$u/variants" -type f -name "lib${viewMod}.view.*" | head -n 1)
  [ -f "$stub" ] || { echo "Error: missing stub for $viewMod in $src_lgx" >&2; exit 1; }
  "$LCN_VIEWSTUB" emit --format 1 --platform "$STUB_PLATFORM" "$viewMod" -o "$u/expected.stub"
  cmp -s "$stub" "$u/expected.stub" || { echo "Error: format-1 stub mismatch for $viewMod" >&2; exit 1; }
  rm -f "$u/expected.stub"
  vdir=$(find "$u/variants" -maxdepth 2 -type d -name "$viewMod" | head -n 1)
  [ -d "$vdir" ] || { echo "Error: missing view dir $viewMod in $src_lgx" >&2; exit 1; }
  "$QML_CHECK" --view-dir "$vdir"

  "$LCN_PKG" sign "$u/manifest.cbor" --kid:local-dev-key --key:"$CAT_DIR/dev.key" --out:"$u/local.cose" >/dev/null
  "$LCN_PKG" lgx pack \
    --manifest:"$u/manifest.cbor" \
    --cose:"$u/local.cose" \
    --variants:"$u/variants" \
    --out:"$CAT_DIR/repo/${pkg}.lgx" >/dev/null
  "$LCN_PKG" verify "$CAT_DIR/repo/${pkg}.lgx" --trust:"$CAT_DIR/trust.json" >/dev/null
  echo "  [OK] verified & packed $pkg ($viewMod)"
done

"$LCN_PKG" repo-sync \
  --dir:"$CAT_DIR/repo" \
  --storage:local \
  --sequence:1 \
  --objects-dir:"$CAT_DIR/objects" \
  --out:"$CAT_DIR/catalog.cbor" \
  --json > "$CAT_DIR/catalog.json"

echo "== 3. Generating Basecamp session config (--config-only) =="
"$LAUNCHER" \
  --config-only \
  --session-dir "$SESS" \
  --user-dir "$USER_DIR" \
  --node-mode managed \
  --development-trust \
  --width 1280 \
  --height 820
cp "$SESS/daemon-config.cbor" "$WORK_DIR/basecamp-config.cbor"

if [ "$MODE" = "with-node" ]; then
  echo "== 4. Building lcn-node + protocol modules ($NODE_FLAKE, network: $NETWORK) =="
  if [ -z "${LCN_NODE_OUT:-}" ]; then
    LCN_NODE_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#lcn-node")
  fi
  if [ -z "${CHAT_MOD_OUT:-}" ]; then
    CHAT_MOD_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#chat-module")
  fi
  if [ -z "${LEZ_CORE_OUT:-}" ]; then
    LEZ_CORE_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#lez-core-module")
  fi
  if [ -z "${LEZ_IDX_OUT:-}" ]; then
    LEZ_IDX_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#lez-indexer-module")
  fi

  DELIVERY_MOD_DIR="$(extract_wrapper_var "$LCN_NODE_OUT/bin/lcn-node" LCN_NODE_DELIVERY_MODULE)"
  BLOCKCHAIN_MOD_DIR="$(extract_wrapper_var "$LCN_NODE_OUT/bin/lcn-node" LCN_NODE_BLOCKCHAIN_MODULE)"
  METRICS_CDDL="$(extract_wrapper_var "$LCN_NODE_OUT/bin/lcn-node" LCN_NODE_METRICS_SOURCE_CDDL)"
  [ -d "$DELIVERY_MOD_DIR" ] || { echo "Error: failed to resolve LCN_NODE_DELIVERY_MODULE from $LCN_NODE_OUT/bin/lcn-node" >&2; exit 1; }
  [ -f "$METRICS_CDDL" ] || { echo "Error: failed to resolve LCN_NODE_METRICS_SOURCE_CDDL from $LCN_NODE_OUT/bin/lcn-node" >&2; exit 1; }
  [ -f "$BLOCKCHAIN_MOD_DIR/share/logos-blockchain-module/blockchain_module.lcnbd" ] || {
    echo "Error: missing blockchain_module.lcnbd under $BLOCKCHAIN_MOD_DIR" >&2; exit 1
  }
  ln -sfn "$BLOCKCHAIN_MOD_DIR/share/logos-blockchain-module/blockchain_module.lcnbd" "$BLOCKCHAIN_LCNBD"

  mkdir -p "$NODE_DIR"
  echo "  Generating lcn-node ($NETWORK) daemon-config.cbor..."
  "$LCN_NODE_OUT/bin/lcn-node" --data-dir "$NODE_DIR" --network "$NETWORK" >"$WORK_DIR/lcn-node-init.log" 2>&1 &
  NODE_PID=$!
  for _ in $(seq 1 80); do
    if [ -f "$NODE_DIR/session/daemon-config.cbor" ] && grep -q "lcn-node.json written" "$WORK_DIR/lcn-node-init.log" 2>/dev/null; then
      break
    fi
    sleep 0.25
  done
  if [ ! -f "$NODE_DIR/session/daemon-config.cbor" ]; then
    echo "Error: lcn-node failed to generate daemon-config.cbor:" >&2
    cat "$WORK_DIR/lcn-node-init.log" >&2
    exit 1
  fi
  kill -INT "$NODE_PID" 2>/dev/null || true
  wait "$NODE_PID" 2>/dev/null || true
  NODE_PID=""

  echo "  Merging Basecamp + lcn-node + extra protocol modules via logosctl builders..."
  ctl_out "$CTL" --json daemon config merge \
    --base "@$WORK_DIR/basecamp-config.cbor" \
    --overlay "@$NODE_DIR/session/daemon-config.cbor" \
    --modules storage,lez_rln,rln,membership_alloc,delivery,blockchain,openmetrics \
    --host-program plain \
    --module-host "$MODULE_HOST" \
    --startup-deadline-ms 300000 \
    --exclude-policy-subjects logosctl \
    --auto-start \
    --widen-issuer lcn_call \
    --out "$WORK_DIR/merged-config.cbor" > "$WORK_DIR/merge.json"

  # The session has to stop as lcn-node alone does: the preparations (storage, delivery and openmetrics
  # end their work before the shutdown) and the time limits. The merge leaves these four out and names
  # their values. The limits go in here, the preparations below, once the session is there.
  left_out() {
    "$JQ" -er --arg key "not taken: $1 " \
      '[.result.notes[]? | select(startswith($key)) | ltrimstr($key)][0]' "$WORK_DIR/merge.json" || {
      echo "Error: the merge does not name lcn-node's $1; without it the session stops otherwise than lcn-node" >&2
      return 1
    }
  }
  NODE_PREPARATIONS=$(left_out orchestration.preparations)
  NODE_PREPARE_GRACE_MS=$(left_out orchestration.prepare_grace_ms)
  NODE_STOP_DEADLINE_MS=$(left_out runtime.stop_deadline_ms)
  NODE_SHUTDOWN_GRACE_MS=$(left_out runtime.shutdown_grace_ms)
  # Everything else that the merge leaves out of lcn-node's configuration is printed.
  "$JQ" -r '.result.notes[]? | select(test("^not taken: (orchestration\\.prepar|runtime\\.(stop_deadline|shutdown_grace)_ms )") | not)
    | "  [MERGE] " + .' "$WORK_DIR/merge.json"

  ctl_out "$CTL" daemon config set-runtime \
    --file "$WORK_DIR/merged-config.cbor" \
    --startup-deadline-ms 300000 \
    --stop-deadline-ms "$NODE_STOP_DEADLINE_MS" \
    --shutdown-grace-ms "$NODE_SHUTDOWN_GRACE_MS" \
    --module-host "$MODULE_HOST" \
    --add-host-program "plain=${MODULE_HOST}:HOME,SSL_CERT_DIR,SSL_CERT_FILE,TMPDIR" >/dev/null

  # Configure storage import/export roots for writable Powerbox tests (schema-validated).
  STORAGE_PATCH=$("$JQ" -nc --arg d "$FILES_DIR" '{files:{import_roots:[$d],export_roots:[$d]}}')
  ctl_out "$CTL" daemon config module-config \
    --file "$WORK_DIR/merged-config.cbor" \
    storage \
    --patch-json "$STORAGE_PATCH" >/dev/null

  # Add extra protocol modules (`chat`, `lez_core`, `lez_indexer`) and least-privilege rules.
  CHAT_LIB="$(find_module_lib "$CHAT_MOD_OUT" "chat_module")"
  ctl_out "$CTL" daemon config add-module \
    --file "$WORK_DIR/merged-config.cbor" \
    --instance chat \
    --module chat_module \
    --lib "$CHAT_LIB" \
    --contract "@$CHAT_MOD_OUT/chat_module.lcnbd" \
    --config-decl "@$CHAT_MOD_OUT/configuration-declaration.cbor" \
    --config-json '{"log_level":"info"}' \
    --state-assignment chat \
    --placement process \
    --host-program plain \
    --auto-start \
    --after delivery \
    --permission logos-core-nim.host-ambient >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind allow \
    --subject-instance chat \
    --contract "@$DELIVERY_MOD_DIR/delivery_module.cddl" \
    --interface "$METRICS_CDDL" \
    --provider delivery \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call \
    --action subscribe-event >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind allow \
    --subject-instance chat \
    --contract "@$CHAT_MOD_OUT/chat_module.lcnbd" \
    --action publish-event >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind issue \
    --subject-instance lcn_call \
    --recipient-any \
    --ttl any \
    --contract "@$CHAT_MOD_OUT/chat_module.lcnbd" \
    --provider chat \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call \
    --action subscribe-event >/dev/null

  LEZ_CORE_LIB="$(find_module_lib "$LEZ_CORE_OUT" "lez_core")"
  ctl_out "$CTL" daemon config add-module \
    --file "$WORK_DIR/merged-config.cbor" \
    --instance lez_core \
    --module lez_core \
    --lib "$LEZ_CORE_LIB" \
    --contract "@$LEZ_CORE_OUT/lez_core.lcnbd" \
    --state-assignment lez_core \
    --placement process \
    --host-program plain \
    --auto-start \
    --permission logos-core-nim.host-ambient >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind allow \
    --subject-instance lez_core \
    --contract "@$LEZ_CORE_OUT/lez_core.lcnbd" \
    --action publish-event >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind issue \
    --subject-instance lcn_call \
    --recipient-any \
    --ttl any \
    --contract "@$LEZ_CORE_OUT/lez_core.lcnbd" \
    --provider lez_core \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call \
    --action subscribe-event >/dev/null

  LEZ_IDX_LIB="$(find_module_lib "$LEZ_IDX_OUT" "logos_lez_indexer_module")"
  ctl_out "$CTL" daemon config add-module \
    --file "$WORK_DIR/merged-config.cbor" \
    --instance lez_indexer \
    --module lez_indexer_module \
    --lib "$LEZ_IDX_LIB" \
    --contract "@$LEZ_IDX_OUT/lez_indexer_module.lcnbd" \
    --state-assignment lez_indexer \
    --placement process \
    --host-program plain \
    --auto-start \
    --after lez_core \
    --permission logos-core-nim.host-ambient >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind allow \
    --subject-instance lez_indexer \
    --contract "@$LEZ_IDX_OUT/lez_indexer_module.lcnbd" \
    --action publish-event >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind allow \
    --subject-instance lez_indexer \
    --contract "@$LEZ_CORE_OUT/lez_core.lcnbd" \
    --provider lez_core \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call \
    --action subscribe-event >/dev/null

  ctl_out "$CTL" policy add-rule \
    --file "$WORK_DIR/merged-config.cbor" \
    --merge-into-existing \
    --kind issue \
    --subject-instance lcn_call \
    --recipient-any \
    --ttl any \
    --contract "@$LEZ_IDX_OUT/lez_indexer_module.lcnbd" \
    --provider lez_indexer \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call \
    --action subscribe-event >/dev/null

  rm -rf "$SESS"
  "$CTL" --session-dir "$SESS" init --config "@$WORK_DIR/merged-config.cbor" --development
  # logosctl has no option for the preparations: they are written into the configuration's text form.
  ctl_out "$CTL" --session-dir "$SESS" daemon config get --format diag --out "$WORK_DIR/session.diag" >/dev/null
  "$JQ" -Rrse --arg prep "\"preparations\": $NODE_PREPARATIONS, \"prepare_grace_ms\": $NODE_PREPARE_GRACE_MS, " \
    'split("\"orchestration\": {") | if length == 2 then join("\"orchestration\": {" + $prep) else error("no single orchestration section") end' \
    "$WORK_DIR/session.diag" > "$WORK_DIR/session-prepared.diag"
  ctl_out "$CTL" --session-dir "$SESS" daemon config set "@$WORK_DIR/session-prepared.diag" >/dev/null
  echo "  [NODE] the stop is lcn-node's: preparations $NODE_PREPARATIONS"
  if [ -f "$NODE_DIR/session/state/modules/blockchain/keystore.yaml" ]; then
    mkdir -p "$SESS/state/modules/blockchain"
    chmod 0700 "$SESS/state/modules" "$SESS/state/modules/blockchain"
    cp "$NODE_DIR/session/state/modules/blockchain/keystore.yaml" "$SESS/state/modules/blockchain/keystore.yaml"
    chmod 0600 "$SESS/state/modules/blockchain/keystore.yaml"
  fi
  "$CTL" --session-dir "$SESS" daemon config check "@$SESS/daemon-config.cbor"
else
  rm -rf "$SESS"
  "$CTL" --session-dir "$SESS" init --config "@$WORK_DIR/basecamp-config.cbor" --development
fi

echo "== 5. Registering dev trust anchor & staging local-store objects =="
chmod 0700 "$SESS"
mkdir -p "$SESS/state/modules" "$SESS/state/local-store"
chmod 0700 "$SESS/state/modules"
"$CTL" --session-dir "$SESS" trust anchor add \
  --kid local-dev-key --key "$PUB_HEX" --development \
  logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui
cp -L "$CAT_DIR/objects/"* "$SESS/state/local-store/"
chmod 0600 "$SESS/state/local-store/"*

echo "== 6. Starting logosd & basecamp_shell =="
LOGOSD_STARTED=1
"$CTL" --session-dir "$SESS" daemon start --wait-ready --timeout "${WAIT_TIMEOUT}s"
ctl_out "$CTL" --session-dir "$SESS" --timeout 90s module wait basecamp_shell --instance shell --state ready >/dev/null
ctl_out "$CTL" --session-dir "$SESS" --json call basecamp_shell wait_window \
  --instance shell --contract "$LINK_ROOT" timeout_ms=30000 >/dev/null
"$CTL" --session-dir "$SESS" catalog reload \
  --storage local --file "$CAT_DIR/catalog.cbor"

if [ "$NO_INSTALL" = "1" ]; then
  echo ""
  echo "Basecamp is running with the local Q5 catalog loaded!"
  echo "  1. Open Package Manager or App Manager in Basecamp and click Install on any app."
  echo "  2. After installing, run:  $0 --work-dir '$WORK_DIR' --grant-installed"
  echo "  3. Inspect status:         $0 --work-dir '$WORK_DIR' --status"
  echo "  4. Stop cleanly:           $0 --work-dir '$WORK_DIR' --stop"
  COMPLETE=1
  exit 0
fi

echo "== 7. Installing all 6 user Q5 apps via logosctl (D1 + Option A2 + Form B admission) =="
VIEW_PLACEMENT="sandbox"
if [ "$IS_FORM_B" = "1" ]; then VIEW_PLACEMENT="process"; fi

declare -a FORM_B_ADMITS=()

for spec in "${USER_APPS[@]}"; do
  IFS=: read -r pkg backMod viewMod <<< "$spec"
  ver=$("$JQ" -r --arg p "$pkg" '.entries[] | select(.package == $p) | .version' "$CAT_DIR/catalog.json")
  [ -n "$ver" ] || { echo "Error: $pkg missing from catalog.json" >&2; exit 1; }

  ctl_out "$CTL" --session-dir "$SESS" package install "$pkg" "$ver" >/dev/null
  backInst=$(ctl_out "$CTL" --session-dir "$SESS" --json module create "$backMod" \
    --package "${pkg}@${ver}" --placement sandbox | "$JQ" -r '.result.instance // .instance // empty')
  viewInst=$(ctl_out "$CTL" --session-dir "$SESS" --json module create "$viewMod" \
    --package "${pkg}@${ver}" --placement "$VIEW_PLACEMENT" | "$JQ" -r '.result.instance // .instance // empty')
  [ -n "$backInst" ] && [ -n "$viewInst" ] || { echo "Error: module create failed for $pkg" >&2; exit 1; }

  if [ "$IS_FORM_B" = "1" ]; then
    ctl_out "$CTL" --session-dir "$SESS" module configure-install "$viewMod" \
      --instance "$viewInst" \
      --host-program qt-host \
      --resource-subdir "$viewMod" \
      --resource-config-field resource_folder \
      --permission logos-core-nim.host-ambient >/dev/null
    FORM_B_ADMITS+=("${viewMod}:${viewInst}")
  else
    ctl_out "$CTL" --session-dir "$SESS" module configure-install "$viewMod" \
      --instance "$viewInst" \
      --host-program qt-view-host \
      --resource-subdir "$viewMod" \
      --resource-config-field resource_folder \
      --host-channel "surface:basecamp_shell+display" \
      --permission logos-core-nim.display >/dev/null
  fi

  ctl_out "$CTL" --session-dir "$SESS" module grant-provider "$viewInst" "$backInst" \
    --describe-provider \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call \
    --action subscribe-event >/dev/null

  echo "  [INSTALLED] ${pkg}@${ver} (backend=${backInst}, view=${viewInst})"
done

echo "== 8. Issuing least-privilege backend -> protocol / consent / intents grants =="
wire_backend_grants "$CTL"

if [ "$IS_FORM_B" = "1" ]; then
  echo "== 9. Admitting all 6 Q5 views to Form B group 'ui' & relaunching group 'ui' once =="
  for pair in "${FORM_B_ADMITS[@]}"; do
    IFS=: read -r vmod vinst <<< "$pair"
    ctl_out "$CTL" --session-dir "$SESS" group admit ui "$vmod" --signer "$PUB_HEX" --instance "$vinst" >/dev/null
  done
  "$LAUNCHER" --relaunch-ui-group --session-dir "$SESS" --user-dir "$USER_DIR" --development-trust --timeout-ms 45000 &
  RELAUNCH_PID=$!
  ctl_out "$CTL" --session-dir "$SESS" group stop ui >/dev/null
  wait "$RELAUNCH_PID"
  RELAUNCH_PID=""
  ctl_out "$CTL" --session-dir "$SESS" --json call basecamp_shell wait_window \
    --instance shell --contract "$LINK_ROOT" timeout_ms=30000 >/dev/null
fi

COMPLETE=1
echo ""
echo "=================================================================="
echo "Logos Basecamp is RUNNING with all 8 Q5 apps installed!"
echo "  Mode:        $MODE (network: $NETWORK, Form B: $IS_FORM_B)"
echo "  Session dir: $SESS"
echo "  User dir:    $USER_DIR"
echo "  Status:      $0 --work-dir '$WORK_DIR' --status"
echo "  Stop:        $0 --work-dir '$WORK_DIR' --stop"
echo "=================================================================="

#!/usr/bin/env bash
# scripts/run-full-stack.sh — Build and launch Logos Basecamp with all 8 Q5 UI apps
# and (optionally) all live protocol modules from `logos-node-nim` (`lcn-node`).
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
ACTION="run"               # run | grant-installed | status | stop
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
  --status              Show logosctl status, modules, routes, and Form B group ui
  --stop                Stop the running logosd session under --work-dir

Paths & Flakes:
  --work-dir DIR        Working/session root (default: /tmp/lcn-bc; keep short on macOS)
  --node-flake REF      logos-node-nim flake ref (default: github:logos-co/logos-node-nim)
  --basecamp-flake REF  logos-basecamp flake ref (default: this repo checkout)
  -h, --help            Show this help

Examples:
  ./scripts/run-full-stack.sh --apps-only
  ./scripts/run-full-stack.sh --network devnet
  ./scripts/run-full-stack.sh --network testnet-0.4 --form-b
  ./scripts/run-full-stack.sh --no-install && ./scripts/run-full-stack.sh --grant-installed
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

SESS="$WORK_DIR/s"
USER_DIR="$WORK_DIR/u"
NODE_DIR="$WORK_DIR/n"
FILES_DIR="$WORK_DIR/files"
CAT_DIR="$WORK_DIR/cat"
ROOTS_JSON="$WORK_DIR/roots.json"
BUNDLE_LINK="$WORK_DIR/basecamp-out"

find_logosctl() {
  if [ -x "$BUNDLE_LINK/bin/logosctl" ]; then
    echo "$BUNDLE_LINK/bin/logosctl"
    return
  fi
  echo "Error: no built Basecamp found at $BUNDLE_LINK (run without --status/--stop first)" >&2
  exit 1
}

if [ "$ACTION" = "status" ]; then
  CTL="$(find_logosctl)"
  "$CTL" --session-dir "$SESS" status || true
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
  CTL="$(find_logosctl)"
  if [ -d "$SESS" ]; then
    "$CTL" --session-dir "$SESS" daemon stop --wait || true
  fi
  echo "Stopped session at $SESS"
  exit 0
fi

# Resolve Nix helper binaries (`lcn-pkg`, `lcn-viewstub`, `logos-qml-check`, `b3sum`, `jq`, `python3`+`cbor2`).
resolve_tools() {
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
    "let f = builtins.getFlake \"${BASECAMP_FLAKE}\"; pkgs = f.inputs.logos-qt-host.lib.hostPkgsFor \"${sys}\"; in pkgs.symlinkJoin { name = \"bc-stack-tools\"; paths = [ f.inputs.logos-core-nim.packages.\"${sys}\".lcn-pkg f.inputs.logos-qt-host.packages.\"${sys}\".default f.inputs.logos-qt-host.packages.\"${sys}\".lcn-view-kit (pkgs.python3.withPackages (ps: [ ps.cbor2 ])) pkgs.b3sum pkgs.jq ]; }")

  LCN_PKG="$TOOLS_DIR/bin/lcn-pkg"
  LCN_VIEWSTUB="$TOOLS_DIR/bin/lcn-viewstub"
  QML_CHECK="$TOOLS_DIR/bin/logos-qml-check"
  PY3="$TOOLS_DIR/bin/python3"
  B3SUM="$TOOLS_DIR/bin/b3sum"
  JQ="$TOOLS_DIR/bin/jq"
}

issue_full_grant() {
  local ctl="$1" target="$2" contract="$3" provider="$4"
  shift 4
  "$ctl" --session-dir "$SESS" grant issue \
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
  "$ctl" --session-dir "$SESS" grant issue \
    --target "$target" \
    --contract "$contract" \
    --provider "$provider" \
    --action discover \
    --action establish-route \
    --action renew-route \
    --action call "$@" >/dev/null
}

# Wire least-privilege protocol + consent_prompt + intents_module grants for all installed backends.
wire_backend_grants() {
  local ctl="$1"
  [ -f "$ROOTS_JSON" ] || { echo "Error: missing $ROOTS_JSON; run full setup first" >&2; exit 1; }

  local mods_json
  mods_json=$("$ctl" --session-dir "$SESS" --json module ls)

  find_inst() {
    "$JQ" -r --arg m "$1" '(.result.modules // .modules // .)[] | select(.module == $m) | .instance' <<< "$mods_json" | head -n 1
  }
  root_of() {
    "$JQ" -r --arg k "$1" '.[$k] // empty' "$ROOTS_JSON"
  }

  local r_storage r_delivery r_rln r_lez_rln r_mac r_blockchain r_openmetrics r_chat r_lez_core r_lez_indexer
  local r_consent r_intents
  r_storage="$(root_of storage)"
  r_delivery="$(root_of delivery)"
  r_rln="$(root_of rln)"
  r_lez_rln="$(root_of lez_rln)"
  r_mac="$(root_of membership_alloc)"
  r_blockchain="$(root_of blockchain)"
  r_openmetrics="$(root_of openmetrics)"
  r_chat="$(root_of chat)"
  r_lez_core="$(root_of lez_core)"
  r_lez_indexer="$(root_of lez_indexer)"
  r_consent="$(root_of consent_prompt)"
  r_intents="$(root_of intents_module)"

  local -a intent_method_args=()
  while IFS= read -r mhex; do
    [ -n "$mhex" ] && intent_method_args+=(--method "$mhex")
  done < <("$JQ" -r '.intents_app_methods[]? // empty' "$ROOTS_JSON")

  local inst
  # 1. storage_ui_backend -> storage
  inst="$(find_inst storage_ui_backend)"
  if [ -n "$inst" ] && [ -n "$r_storage" ]; then
    issue_full_grant "$ctl" "$inst" "$r_storage" "storage"
    echo "  [GRANT] $inst (storage_ui_backend) -> storage"
  fi

  # 2. chat_ui_backend -> chat
  inst="$(find_inst chat_ui_backend)"
  if [ -n "$inst" ] && [ -n "$r_chat" ]; then
    issue_full_grant "$ctl" "$inst" "$r_chat" "chat"
    echo "  [GRANT] $inst (chat_ui_backend) -> chat"
  fi

  # 3. openmetrics_ui_backend -> openmetrics
  inst="$(find_inst openmetrics_ui_backend)"
  if [ -n "$inst" ] && [ -n "$r_openmetrics" ]; then
    issue_full_grant "$ctl" "$inst" "$r_openmetrics" "openmetrics"
    echo "  [GRANT] $inst (openmetrics_ui_backend) -> openmetrics"
  fi

  # 4. blockchain_ui_backend -> blockchain (+ extended operator contracts) + narrowed intents_module
  inst="$(find_inst blockchain_ui_backend)"
  if [ -n "$inst" ]; then
    if [ -n "$r_blockchain" ]; then
      issue_full_grant "$ctl" "$inst" "$r_blockchain" "blockchain"
      while IFS= read -r ext_r; do
        [ -n "$ext_r" ] && [ "$ext_r" != "$r_blockchain" ] && issue_full_grant "$ctl" "$inst" "$ext_r" "blockchain"
      done < <("$JQ" -r '.blockchain_ext_contracts[]? // empty' "$ROOTS_JSON")
    fi
    if [ -n "$r_intents" ] && [ "${#intent_method_args[@]}" -gt 0 ]; then
      issue_call_grant "$ctl" "$inst" "$r_intents" "intents" "${intent_method_args[@]}"
    fi
    echo "  [GRANT] $inst (blockchain_ui_backend) -> blockchain + intents"
  fi

  # 5. delivery_demo_backend -> delivery, rln, lez_rln, membership_alloc + consent_prompt (shell)
  inst="$(find_inst delivery_demo_backend)"
  if [ -n "$inst" ]; then
    [ -n "$r_delivery" ] && issue_full_grant "$ctl" "$inst" "$r_delivery" "delivery"
    [ -n "$r_rln" ]      && issue_full_grant "$ctl" "$inst" "$r_rln" "rln"
    [ -n "$r_lez_rln" ]  && issue_full_grant "$ctl" "$inst" "$r_lez_rln" "lez_rln"
    [ -n "$r_mac" ]      && issue_full_grant "$ctl" "$inst" "$r_mac" "membership_alloc"
    [ -n "$r_consent" ]  && issue_call_grant "$ctl" "$inst" "$r_consent" "shell"
    echo "  [GRANT] $inst (delivery_demo_backend) -> delivery, rln, lez_rln, membership_alloc + consent_prompt"
  fi

  # 6. lez_wallet_ui_backend -> lez_core, lez_indexer, read-only blockchain (5 narrowed methods),
  #    narrowed intents_module + consent_prompt
  inst="$(find_inst lez_wallet_ui_backend)"
  if [ -n "$inst" ]; then
    [ -n "$r_lez_core" ]    && issue_full_grant "$ctl" "$inst" "$r_lez_core" "lez_core"
    [ -n "$r_lez_indexer" ] && issue_full_grant "$ctl" "$inst" "$r_lez_indexer" "lez_indexer"
    if [ -n "$r_blockchain" ]; then
      local -a bc_ro_method_args=()
      while IFS= read -r mhex; do
        [ -n "$mhex" ] && bc_ro_method_args+=(--method "$mhex")
      done < <("$JQ" -r '.blockchain_wallet_ro_methods[]? // empty' "$ROOTS_JSON")
      if [ "${#bc_ro_method_args[@]}" -eq 10 ]; then
        issue_call_grant "$ctl" "$inst" "$r_blockchain" "blockchain" "${bc_ro_method_args[@]}"
      else
        echo "Error: expected 5 read-only blockchain method roots (10 args) in $ROOTS_JSON, got ${#bc_ro_method_args[@]}" >&2
        exit 1
      fi
    fi
    if [ -n "$r_intents" ] && [ "${#intent_method_args[@]}" -gt 0 ]; then
      issue_call_grant "$ctl" "$inst" "$r_intents" "intents" "${intent_method_args[@]}"
    fi
    [ -n "$r_consent" ] && issue_call_grant "$ctl" "$inst" "$r_consent" "shell"
    echo "  [GRANT] $inst (lez_wallet_ui_backend) -> lez_core, lez_indexer, blockchain(5 ro methods), intents + consent_prompt"
  fi
}

if [ "$ACTION" = "grant-installed" ]; then
  resolve_tools
  CTL="$(find_logosctl)"
  echo "== Wiring online grants for installed <app>_backend instances =="
  wire_backend_grants "$CTL"
  echo "Done."
  exit 0
fi

# ── Main run flow ──────────────────────────────────────────────────────────
if [ -d "$SESS" ] && [ -x "$BUNDLE_LINK/bin/logosctl" ]; then
  echo "== Stopping previous session under $WORK_DIR =="
  "$BUNDLE_LINK/bin/logosctl" --session-dir "$SESS" daemon stop --wait 2>/dev/null || true
fi

chmod -R u+w "$WORK_DIR" 2>/dev/null || true
rm -rf "$WORK_DIR"
mkdir -p "$WORK_DIR" "$USER_DIR" "$FILES_DIR" "$CAT_DIR/repo" "$CAT_DIR/objects" "$CAT_DIR/unpack"

resolve_tools

echo "== 1. Building Basecamp (.#${BASECAMP_ATTR}) =="
BASECAMP_OUT=$(nix build --no-link --print-out-paths "${BASECAMP_FLAKE}#${BASECAMP_ATTR}")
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

  # Verify untouched format-1 stub digest + logos-qml-check (TEST-C3).
  stub=$(find "$u/variants" -type f -name "lib${viewMod}.view.*" | head -n 1)
  [ -f "$stub" ] || { echo "Error: missing stub for $viewMod in $src_lgx" >&2; exit 1; }
  live_d=$("$B3SUM" --no-names "$stub")
  exp_d=$("$LCN_VIEWSTUB" digest --format 1 --platform "$STUB_PLATFORM" "$viewMod")
  [ "$live_d" = "$exp_d" ] || { echo "Error: stub digest mismatch for $viewMod ($live_d != $exp_d)" >&2; exit 1; }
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
CAT_HEX=$("$B3SUM" --no-names "$CAT_DIR/catalog.cbor")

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
  LCN_NODE_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#lcn-node")
  CHAT_MOD_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#chat-module")
  LEZ_CORE_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#lez-core-module")
  LEZ_IDX_OUT=$(nix build --no-link --print-out-paths "${NODE_FLAKE}#lez-indexer-module")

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
    kill -INT "$NODE_PID" 2>/dev/null || true
    exit 1
  fi
  kill -INT "$NODE_PID" 2>/dev/null || true
  wait "$NODE_PID" 2>/dev/null || true

  "$PY3" "$SCRIPT_DIR/merge-node-config.py" \
    --basecamp-config "$WORK_DIR/basecamp-config.cbor" \
    --node-config "$NODE_DIR/session/daemon-config.cbor" \
    --module-host "$MODULE_HOST" \
    --b3sum "$B3SUM" \
    --chat-module-dir "$CHAT_MOD_OUT" \
    --lez-core-module-dir "$LEZ_CORE_OUT" \
    --lez-indexer-module-dir "$LEZ_IDX_OUT" \
    --files-dir "$FILES_DIR" \
    --out "$WORK_DIR/merged-config.cbor" \
    --roots-out "$ROOTS_JSON"

  rm -rf "$SESS"
  "$CTL" --session-dir "$SESS" init --config "@$WORK_DIR/merged-config.cbor" --development
  if [ -f "$NODE_DIR/session/state/modules/blockchain/keystore.yaml" ]; then
    mkdir -p "$SESS/state/modules/blockchain"
    chmod 0700 "$SESS/state/modules" "$SESS/state/modules/blockchain"
    cp "$NODE_DIR/session/state/modules/blockchain/keystore.yaml" "$SESS/state/modules/blockchain/keystore.yaml"
    chmod 0600 "$SESS/state/modules/blockchain/keystore.yaml"
  fi
  "$CTL" --session-dir "$SESS" daemon config check "@$SESS/daemon-config.cbor"
else
  "$PY3" "$SCRIPT_DIR/merge-node-config.py" \
    --extract-roots-only \
    --basecamp-config "$WORK_DIR/basecamp-config.cbor" \
    --roots-out "$ROOTS_JSON"
  rm -rf "$SESS"
  "$CTL" --session-dir "$SESS" init --config "@$WORK_DIR/basecamp-config.cbor" --development
fi

echo "== 5. Registering offline dev trust anchor & staging local-store objects =="
chmod 0700 "$SESS"
mkdir -p "$SESS/state/modules" "$SESS/state/local-store"
chmod 0700 "$SESS/state/modules"
"$CTL" --session-dir "$SESS" trust anchor add \
  --kid local-dev-key --key "$PUB_HEX" --development \
  logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui
cp -L "$CAT_DIR/objects/"* "$SESS/state/local-store/"
chmod 0600 "$SESS/state/local-store/"*

echo "== 6. Starting logosd & basecamp_shell =="
"$CTL" --session-dir "$SESS" daemon start --wait-ready --timeout "${WAIT_TIMEOUT}s"
"$CTL" --session-dir "$SESS" --timeout 90s module wait basecamp_shell --instance shell --state ready >/dev/null
"$CTL" --session-dir "$SESS" --json call basecamp_shell wait_window \
  --instance shell --contract "$LINK_ROOT" timeout_ms=30000 >/dev/null
"$CTL" --session-dir "$SESS" reload-package-catalog \
  --storage local --object "hex:$CAT_HEX" --digest "$CAT_HEX"

if [ "$NO_INSTALL" = "1" ]; then
  echo ""
  echo "Basecamp is running with the local Q5 catalog loaded!"
  echo "  1. Open Package Manager or App Manager in Basecamp and click Install on any app."
  echo "  2. After installing, run:  $0 --work-dir '$WORK_DIR' --grant-installed"
  echo "  3. Inspect status:         $0 --work-dir '$WORK_DIR' --status"
  echo "  4. Stop cleanly:           $0 --work-dir '$WORK_DIR' --stop"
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

  "$CTL" --session-dir "$SESS" package install "$pkg" "$ver" >/dev/null
  backInst=$("$CTL" --session-dir "$SESS" --json module create "$backMod" \
    --package "${pkg}@${ver}" --placement sandbox | "$JQ" -r '.result.instance // .instance // empty')
  viewInst=$("$CTL" --session-dir "$SESS" --json module create "$viewMod" \
    --package "${pkg}@${ver}" --placement "$VIEW_PLACEMENT" | "$JQ" -r '.result.instance // .instance // empty')
  [ -n "$backInst" ] && [ -n "$viewInst" ] || { echo "Error: module create failed for $pkg" >&2; exit 1; }

  if [ "$IS_FORM_B" = "1" ]; then
    "$CTL" --session-dir "$SESS" module configure-install "$viewMod" \
      --instance "$viewInst" \
      --host-program qt-host \
      --resource-subdir "$viewMod" \
      --resource-config-field resource_folder \
      --permission logos-core-nim.host-ambient >/dev/null
    FORM_B_ADMITS+=("${viewMod}:${viewInst}")
  else
    "$CTL" --session-dir "$SESS" module configure-install "$viewMod" \
      --instance "$viewInst" \
      --host-program qt-view-host \
      --resource-subdir "$viewMod" \
      --resource-config-field resource_folder \
      --host-channel "surface:basecamp_shell+display" \
      --permission logos-core-nim.display >/dev/null
  fi

  "$CTL" --session-dir "$SESS" module grant-provider "$viewInst" "$backInst" \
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
    "$CTL" --session-dir "$SESS" group admit ui "$vmod" --signer "$PUB_HEX" --instance "$vinst" >/dev/null
  done
  "$LAUNCHER" --relaunch-ui-group --session-dir "$SESS" --user-dir "$USER_DIR" --development-trust --timeout-ms 45000 &
  RELAUNCH_PID=$!
  "$CTL" --session-dir "$SESS" group stop ui >/dev/null
  wait "$RELAUNCH_PID"
  "$CTL" --session-dir "$SESS" --json call basecamp_shell wait_window \
    --instance shell --contract "$LINK_ROOT" timeout_ms=30000 >/dev/null
fi

echo ""
echo "=================================================================="
echo "Logos Basecamp is RUNNING with all 8 Q5 apps installed!"
echo "  Mode:        $MODE (network: $NETWORK, Form B: $IS_FORM_B)"
echo "  Session dir: $SESS"
echo "  User dir:    $USER_DIR"
echo "  Status:      $0 --work-dir '$WORK_DIR' --status"
echo "  Stop:        $0 --work-dir '$WORK_DIR' --stop"
echo "=================================================================="

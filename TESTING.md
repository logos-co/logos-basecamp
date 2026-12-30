# Testing & Running Basecamp with All Modules

This guide explains how to build and launch **Logos Basecamp** with all **8 Q5 UI apps** and all **live protocol
modules** (`storage`, `lez_rln`, `rln`, `membership_alloc`, `delivery`, `blockchain`, `openmetrics`, `chat`,
`lez_core`, `lez_indexer`) — either in one command using [`scripts/run-full-stack.sh`](scripts/run-full-stack.sh) or
step by step by hand — plus how to run the automated verification suites.

> [!NOTE]
> **Test Key:** `scripts/run-full-stack.sh` takes the apps from the test catalogue (`.#test-catalogue`). Its key is in
> this repository, private half too (`nix/catalogue/test.key`), so everybody can sign with it. The script trusts it with
> `--development` in the session under `--work-dir` (default `/tmp/lcn-bc`) only. It never modifies your default Basecamp
> user directory or production trust anchors. Do not trust this key in a session that you work with.

---

## 1. One-Command Full-Stack Launcher (`scripts/run-full-stack.sh`)

```bash
# Fastest: Basecamp + all 8 Q5 UI apps (no protocol node)
./scripts/run-full-stack.sh --apps-only

# Full stack on offline loopback devnet (Basecamp + all 8 Q5 apps + all protocol modules)
./scripts/run-full-stack.sh --network devnet

# Full stack on live public Testnet v0.4 / logos.test
./scripts/run-full-stack.sh --network testnet-0.4

# Linux non-Wayland Form B build (.#app-form-b) on devnet or testnet-0.4
./scripts/run-full-stack.sh --form-b --network devnet

# Load the local Q5 catalog only, then click Install in Package Manager / App Manager:
./scripts/run-full-stack.sh --no-install --network devnet
# After installing apps in the UI, wire their backend -> protocol / consent / intents grants:
./scripts/run-full-stack.sh --grant-installed

# Check in the running session that an app shows what the node says
./scripts/run-full-stack.sh --check-node-app

# Inspect or stop the running session
./scripts/run-full-stack.sh --status
./scripts/run-full-stack.sh --stop
```

### What `scripts/run-full-stack.sh` automates

1. Builds Basecamp (`.#app` on macOS and Linux Form A; `.#app-form-b` with `--form-b` on Linux).
2. Builds the test catalogue with the 6 user Q5 apps (`.#test-catalogue`, or the folder in `CATALOGUE_OUT`) and checks
   every package in it with Basecamp's own `bin/lcn-pkg verify`. The build has checked each format-1 view stub
   (`lcn-viewstub digest`) and QML tree (`logos-qml-check --view-dir`).
3. Generates Basecamp's `--config-only` `daemon-config.cbor` in an isolated `--work-dir` (`$WORK_DIR/s` session dir,
   `$WORK_DIR/u` user dir — kept short for macOS's 104-byte Unix socket limit).
4. Unless `--apps-only` is set, builds `lcn-node`, `chat-module`, `lez-core-module`, and `lez-indexer-module` from
   `--node-flake` (default `github:logos-co/logos-node-nim`), merges the live protocol modules, runtime settings,
   `storage` config patch, extra modules, and `lcn_call` `issue` rule widening via first-class `logosctl` config
   builders (`daemon config merge`, `daemon config set-runtime`, `daemon config module-config --patch-json`,
   `daemon config add-module`, and `policy add-rule --file --merge-into-existing`), initializes the session, and
   validates with `logosctl daemon config check`. The session stops as `lcn-node` alone does: the script also takes
   its stop limits and `orchestration.preparations`, so that `storage`, `delivery` and `openmetrics` end their work
   before the shutdown. The lines `[MERGE]` name what the merge leaves out of `lcn-node`'s configuration.
   `logosctl call` keeps the rights that it has with `lcn-node`: in this session the command line can also spend and
   use the node's keys. It still can never open Basecamp's prompt for a secret (`consent_prompt`).
5. Registers the test key (`logosctl trust anchor add ... --development ...`), copies catalog objects
   into `<session>/state/local-store/` (`0600`), starts `logosd` + `basecamp_shell`, and loads the catalog
   (`logosctl catalog reload --storage local --file ...`, auto-computing the BLAKE3 digest).
6. Unless `--no-install` is set, installs all 6 user Q5 apps via `logosctl` (`package install`, split `--placement`
   `module create`, `D1` `module configure-install`, `Option A2` `module grant-provider <view> <backend>`), issues
   least-privilege `<app>_backend -> <protocol>` / `consent_prompt` / narrowed `intents_module` / 5 read-only
   `blockchain` method grants online via `logosctl grant issue --contract @file.lcnbd --method ...`, and on Form B
   (macOS & Linux `--form-b`) admits all 6 views to group `"ui"` (`logosctl group admit ui`) and restarts it once
   (`logosctl group stop ui --start-again`). Each `[GRANT]` line names the grants that were made. In a session
   with a node a contract that is missing ends the script; with `--apps-only` the line names what the session lacks.

The script stops what it started when it does not get to its end (an error, Ctrl+C): `lcn-node`, and `logosd` with the
session. After a complete run `logosd` stays, until `--stop`.

> [!NOTE]
> **What `devnet` is here:** a chain of one node on this machine, with no real peers: the blockchain module makes every
> block itself, storage has no bootstrap node, and nothing answers at the address of the LEZ sequencer. A run shows that
> the modules and apps work together, not that they work with a network; for that take `--network testnet-0.4`.

### Script options

| Flag | Default | Description |
|---|---|---|
| `--with-node` / `--apps-only` | `--with-node` | Include live protocol modules from `lcn-node`, or run Basecamp + Q5 apps only |
| `--network devnet\|testnet-0.4` | `devnet` | Network profile passed to `lcn-node` (`devnet` = offline loopback, `testnet-0.4` = live `logos.test`) |
| `--form-b` | off | Linux only: build and run non-Wayland Form B (`.#app-form-b`) |
| `--no-install` | off | Load the local catalog into Package Manager / App Manager without pre-installing apps |
| `--grant-installed` | — | Discover installed `<app>_backend` instances in the running session and issue their protocol grants online |
| `--work-dir DIR` | `/tmp/lcn-bc` | Isolated working/session root (keep short on macOS). An existing one must be your own directory and no link: the script runs programs from it, and stops otherwise |
| `--node-flake REF` | `github:logos-co/logos-node-nim` | Flake ref for `lcn-node` and protocol modules (pass a local repo path to test local module changes) |
| `--basecamp-flake REF` | this repo | Flake ref for Basecamp |
| `--check-node-app` | — | In a running session with a node: open the blockchain app through the shell and compare what it shows with the node's own answer, twice (the second time after the node's next block, for which it waits up to 5 s on `devnet` and 60 s on `testnet-0.4`), then once more with the blockchain module stopped (it is started again) |
| `--status` / `--stop` | — | Inspect or stop the session under `--work-dir`; `--stop` ends with the status of `daemon stop` |

---

## 2. Manual Step-by-Step Instructions

### Step 1: Build Basecamp

```bash
# Default build (Linux Form A multi-process Wayland / macOS Form B shared "ui" host group)
nix build .#app -o ./out-basecamp

# Linux non-Wayland Form B (single-process UI matching macOS, zero Wayland)
nix build .#app-form-b -o ./out-basecamp

# Optional distributable bundles:
nix build .#bin-macos-app -o ./out-macos          # macOS .app
nix build .#bin-appimage -o ./out-appimage        # Linux Form A AppImage
nix build .#bin-appimage-form-b -o ./out-appimage # Linux Form B AppImage
nix build .#packages.x86_64-windows.bin-bundle-dir -o ./out-win  # Windows UCRT (from x86_64-linux)
```

`./out-basecamp` ships `LogosBasecamp`, `logosd`, `logosctl`, `lcn-pkg`, `lcn-qt-host` (+ `lcn-qt-view-host` on Linux Form A),
`libbasecamp_shell`, `main_ui`, `logos-module-host`, companion modules (`logos_package_manager`, `lcn_local_store`,
`https_fetch`, `intents_module`) and both built-in Q5 apps (`package_manager_ui`, `app_manager_ui`). It holds no other
app: those come from a catalogue.

### Step 2: Quickest Standalone Launch (Managed Mode)

```bash
./out-basecamp/bin/LogosBasecamp --development-trust
```

This starts a local `logosd` session with `basecamp_shell` and the two built-in installer apps (`package_manager_ui`
and `app_manager_ui`), and shuts `logosd` down cleanly when you quit.

### Step 3: Build the Test Catalogue of All 6 User Q5 Apps

```bash
nix build .#test-catalogue -o ./out-catalogue
cat ./out-catalogue/README.txt

# Each package's name, version and object, read with Basecamp's own lcn-pkg
bash nix/catalogue/check-catalogue.sh ./out-basecamp/bin/lcn-pkg nix/catalogue/test.pub ./out-catalogue \
  logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui
```

The short way from here is Basecamp's own button: start it as in step 2, open **Settings > Package Repositories > Add an offline
catalogue** and choose `out-catalogue`. The sheet says that the catalogue is for tests and shows the fingerprint from `README.txt`. After
"Trust and add" the six apps are in the App Manager. The steps below do the same with `logosctl`.

*(Optional)* The protocol modules as packages, in a catalogue of their own and signed with a key that you make. A session has
one catalogue at a time:

```bash
nix run github:logos-co/logos-core-nim#lcn-pkg -- keygen --out:/tmp/lcn-bc/dev.key
nix run github:logos-co/logos-node-nim#pack-all -- --key /tmp/lcn-bc/dev.key --kid local-dev-key --out /tmp/lcn-bc/pack
```

### Step 4: Initialize Trust, Stage Objects, Launch, and Reload Catalog

`logosctl trust anchor add` works both **offline** (before `logosd` starts) and **auto-online** while `logosd` runs:

```bash
SESS=/tmp/lcn-bc/s
USER_DIR=/tmp/lcn-bc/u

# 1. Generate Basecamp's daemon-config.cbor and initialize the session via logosctl init
./out-basecamp/bin/LogosBasecamp --config-only \
  --session-dir "$SESS" --user-dir "$USER_DIR" --node-mode managed --development-trust
cp "$SESS/daemon-config.cbor" /tmp/lcn-bc/basecamp-config.cbor
rm -rf "$SESS"
./out-basecamp/bin/logosctl --session-dir "$SESS" init \
  --config "@/tmp/lcn-bc/basecamp-config.cbor" --development

# 2. Register trust anchor & stage local-store objects
mkdir -p "$SESS/state/local-store"
read -r KID PUB_HEX < nix/catalogue/test.pub
./out-basecamp/bin/logosctl --session-dir "$SESS" trust anchor add \
  --kid "$KID" --key "$PUB_HEX" --development \
  logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui
cp -L ./out-catalogue/objects/* "$SESS/state/local-store/"
chmod 0600 "$SESS/state/local-store/"*

# 3. Start logosd + basecamp_shell and load the catalogue (auto-computes BLAKE3 digest)
./out-basecamp/bin/logosctl --session-dir "$SESS" daemon start --wait-ready
./out-basecamp/bin/logosctl --session-dir "$SESS" catalog reload \
  --storage local --file ./out-catalogue/catalog.cbor
```

### Step 5: Install & Open Apps

- **In the UI:** Open **Package Manager** or **App Manager** in the sidebar and click **Install**. Basecamp runs
  `ViewPackageVerifier` + `StoreOrder` (`package install`, split placement pin, `create_module`, `D1`
  `configure-module-install`, and `Option A2` `grant-provider-access` from `<app>_view` to `<app>_backend`).
- **On Form B (macOS, Windows, Linux `.#app-form-b`):** The install admits `<app>_view` to group `"ui"` (`D2`
  `admit-group-member`, `G1476`), and the app opens in the running window (`G1477`). Only a window whose program an ended app could not leave
  has to restart first (**`WindowRestartDialog`**, "Not now" or "Restart window"). After the yes `logosd` restarts group `"ui"` alone (G1474), and running backends stay alive.
- **Inspect & modify live state without restarting `logosd`:**
  ```bash
  ./out-basecamp/bin/logosctl --session-dir "$SESS" status
  ./out-basecamp/bin/logosctl --session-dir "$SESS" module ls
  ./out-basecamp/bin/logosctl --session-dir "$SESS" route ls
  ./out-basecamp/bin/logosctl --session-dir "$SESS" group ls ui   # Form B only

  # Live policy, grant, trust, remote-trust, module config, and permission administration:
  ./out-basecamp/bin/logosctl --session-dir "$SESS" policy show
  ./out-basecamp/bin/logosctl --session-dir "$SESS" policy revision
  ./out-basecamp/bin/logosctl --session-dir "$SESS" grant ls
  ./out-basecamp/bin/logosctl --session-dir "$SESS" trust show
  ./out-basecamp/bin/logosctl --session-dir "$SESS" remote trust show
  ./out-basecamp/bin/logosctl --session-dir "$SESS" config stage <instance> --json '{"key":"value"}'
  ./out-basecamp/bin/logosctl --session-dir "$SESS" permissions set <instance> --fs-read /path/to/dir
  ```

### Offline Config Builder Workflow (`logosctl` Track B)

All offline daemon-config, policy, permission, and trust operations use `logosctl` directly (validated through `checkDaemonConfig` / `prepareDaemon` / CDDL schemas before atomic `0600` write):

```bash
# Merge a Basecamp config with an lcn-node config, patch storage roots, and add extra modules:
logosctl daemon config merge --base @basecamp-config.cbor --overlay @node-config.cbor \
  --modules storage,lez_rln,rln,membership_alloc,delivery,blockchain,openmetrics \
  --host-program plain --module-host /path/to/logos-module-host --startup-deadline-ms 300000 \
  --exclude-policy-subjects logosctl --auto-start --widen-issuer lcn_call --out merged.cbor
logosctl daemon config set-runtime --file merged.cbor --startup-deadline-ms 300000 \
  --module-host /path/to/logos-module-host --add-host-program "plain=/path/to/logos-module-host:HOME,SSL_CERT_DIR,SSL_CERT_FILE,TMPDIR"
logosctl daemon config module-config --file merged.cbor storage --patch-json '{"files":{"import_roots":["/tmp/files"],"export_roots":["/tmp/files"]}}'
logosctl daemon config add-module --file merged.cbor --instance chat --module chat_module --lib /path/to/libchat_module.so \
  --contract @chat_module.lcnbd --config-decl @configuration-declaration.cbor --config-json '{"log_level":"info"}' \
  --state-assignment chat --placement process --host-program plain --auto-start --after delivery --permission logos-core-nim.host-ambient
logosctl policy add-rule --file merged.cbor --merge-into-existing --kind issue --subject-instance lcn_call \
  --recipient-any --ttl any --contract @chat_module.lcnbd --provider chat --action discover --action establish-route --action renew-route --action call --action subscribe-event
```

---

## 3. Automated Test Suites & CI Gates

```bash
# Full verification suite for the current host platform
nix flake check --no-update-lock-file

# Unit, QML, mock, and QML guard checks
nix build .#b1-unit-tests .#unit-tests .#qml-tests .#mock-tests .#sandbox-test .#evil-app-same -L

# Contract, theme, symbol, single-image, and linkage gates
nix build .#generated-current .#symbol-gate .#link-gate .#shell-single-image-gate .#qml-debugger-test -L

# Linux Form A & Form B live E2E + floor gates (x86_64-linux / aarch64-linux)
nix build .#b1-e2e-test .#b2-e2e-test .#b2-form-b-e2e-test -L
nix build .#glibc-gate .#host-sonames-gate .#host-sonames-gate-form-b .#no-wayland-gate-form-b -L
nix build .#direct-static-modules -L

# Windows x86_64 UCRT cross-build gates (from x86_64-linux)
nix build .#packages.x86_64-windows.ucrt-gate \
          .#packages.x86_64-windows.symbol-gate \
          .#packages.x86_64-windows.symbol-gate-negative \
          .#packages.x86_64-windows.win-tests -L
```

On native Windows 11, run `tests/windows/run-basecamp-win-e2e.ps1` against the extracted
`packages.x86_64-windows.bin-bundle-dir` output, and `tests/windows/run-launcher-win.ps1 -BundleDir <that folder>`:
it starts Basecamp for persons whose folder has a space, an accent or Cyrillic letters, and with a `logosd` that is slow or
hangs. While the `ucrt-gate` names
programs without a UTF-8 manifest, give it `-ManifestsBeside` too.

### What CI runs, and when

Every check runs in one job of `.github/workflows/checks.yml`, at one level for each system. The table is in `ci/levels.py`:

| Level | When | What |
|---|---|---|
| `push` | a push to `master`, a pull request | x86-64 Linux without the launcher's tests and with one of Form B's, the AppImage on Ubuntu 26.04, macOS unit tests and the app, the Windows installer |
| `nightly` | 03:00 UTC on `master` | arm64 Linux, the launcher, the rest of Form B, the offline catalogue, macOS with a real `logosd`, the test programs for Windows |
| `full` | a push to `release/**`, before the release is made | both |

Each push says whether the last night was red or was stopped, as a warning of its job `plan`; it stops nothing.

Any level by hand, on any branch: `gh workflow run nightly.yml --ref <branch> -f level=push`.

A new check in `flake.nix` needs a place in `checks.yml`. Until it has one, and whenever a workflow or a file in `ci/` names something
that the flake does not have, this is red:

```bash
nix build .#checks.x86_64-linux.ci-workflows -L   # or aarch64-linux, aarch64-darwin: the same check
```

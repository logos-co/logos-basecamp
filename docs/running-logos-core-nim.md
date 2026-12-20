# Running Logos Basecamp on `logos-core-nim`

This guide explains how to build, run, and test the `logos-core-nim` port of **Logos Basecamp** together with `logosd` (`logosd-nim`), the companion modules, protocol modules (`storage`, `lez_rln`, `rln`, `membership_alloc`, `membership_allocation`, `delivery`, `blockchain`, `openmetrics`, `chat`, `lez_core`, `lez_indexer`), and all eight ported Q5 UI apps.

---

## 1. Architecture Overview

On the `logos-core-nim` branch, Logos Basecamp is a modular Qt6 desktop shell (`basecamp_shell` running inside `lcn-qt-host`) with zero linkage to the legacy core, QtRO, or legacy SDKs (enforced by Nix `symbol-gate`, `link-gate`, and `shell-single-image-gate` checks):

- **Host Shell (`LogosBasecamp` launcher + `lcn-qt-host` + `basecamp_shell`)**: The lightweight zero-Qt `LogosBasecamp` launcher configures and starts `logosd` and delivers deep links; `basecamp_shell` renders the shell chrome inside `lcn-qt-host` (which holds the process's single `LcnQt::guard_widgets` and `Logos::DesignSystem` image) and mounts Q5 `qt-host.presentation.1` app views.
  - **Linux Form A (Wayland multi-process, default):** Each app view runs in a separate Landlock + seccomp (`NoNewPrivs=1`, `Seccomp=2`, zero `Qt6::Widgets`) `lcn-qt-view-host` process rendering over a socketless `SCM_RIGHTS` Wayland fd into `basecamp_shell`'s embedded `FormACompositor`.
  - **Linux Form B (non-Wayland, single-process `"ui"` host group, opt-in `#app-form-b` / `#bin-appimage-form-b`):** Works identically to macOS Form B — `basecamp_shell`, built-in Q5 views, and user-admitted third-party Q5 views share ONE `lcn-qt-host --group ui` process over X11/XCB (or XWayland) with zero `Qt6::WaylandCompositor`, zero `qtwayland`, and zero `lcn-qt-view-host`, while backends remain sandboxed (`NoNewPrivs=1`, `Seccomp=2`).
  - **macOS / Windows Form B (shared `"ui"` host group):** `basecamp_shell`, built-in Q5 views, and user-admitted third-party Q5 views (approved via `TrustedWindowShareDialog` -> `D2` `admit-group-member`) share one `lcn-qt-host --group ui` process via `FormBSurfaceRegistry` + `QQuickWidget`.
- **Daemon & Runtime (`logosd` + `logosctl`)**: Runs core protocol modules and sandboxed UI backends in isolated `logos-module-host` processes, enforces Capability Authority grants and S1 routes (`<view> -> <backend>`, `<backend> -> <protocol>`), and exposes administration on `logosctl.sock` and `lcn_call.sock`.
- **Built-in vs. User-Installed Q5 Apps (`share/logos-basecamp/preinstalled/*.lgx`)**:
  - `package_manager_ui` and `app_manager_ui` are staged as built-in Q5 apps (`share/logos-basecamp/builtins/`) with untouched format-1 view stubs verified via `liblcn_stubcheck` / `lcn-viewstub digest`, `logos-qml-check --view-dir`, and read-only `B2-C4` `logos_package_manager` access.
  - Feature apps (`logos-storage-ui`, `logos-delivery-demo`, `logos-blockchain-ui`, `openmetrics-ui`, `logos-chat-ui`, and `logos-lez-wallet-ui` / `LEZ App`) are packaged as multi-module Q5 `.lgx` bundles (`app-lgx`) containing a Qt-free C++20 backend, an untouched format-1 view stub, and a pure `Logos.View 1.0` QML view folder (zero Qt6 paths in the `.lgx` closure). All 8 Q5 `.lgx` archives are staged in `share/logos-basecamp/preinstalled/`.
- **Host-Mediated Secrets & File Powerbox**: Sensitive credential entry (RLN keystore unlock in `logos-delivery-demo`, LEZ wallet unlock/create/restore in `logos-lez-wallet-ui`) uses the `O4` `consent_prompt` interface on `basecamp_shell` (`basecamp.sensitive.prompt` has been removed `[G1285]`); sandboxed file picking uses the host Powerbox (`ViewHost` file picker).

---

## 2. Repository & Branch Map

The `logos-basecamp` flake on `logos-core-nim` locks all of the repositories below in `flake.lock`, so it builds standalone from GitHub without any `--override-input` flags.

### Core Platform, Daemon, SDKs & Host Shell (`logos-co/*`)

| Repository | Branch | Role |
|---|---|---|
| [`logos-co/logos-core-nim`](https://github.com/logos-co/logos-core-nim) | `master` | Logos Core runtime, Capability Authority, `lcn-pkg`, `logos-module-host` |
| [`logos-co/logosd-nim`](https://github.com/logos-co/logosd-nim) | `master` | Daemon (`logosd`), `logosctl`, `basecamp_view` (`ui_views`), `lcn_call`, `package_manager`, `lcn_local_store` |
| [`logos-co/logos-sdk-cpp`](https://github.com/logos-co/logos-sdk-cpp) | `master` | C++20 module SDK (includes per-process random-nonce `RouteSet::fresh_request_key()`) |
| [`logos-co/logos-basecamp`](https://github.com/logos-co/logos-basecamp) | `logos-core-nim` | Logos Basecamp Qt6 host shell |
| [`logos-co/logos-view-module`](https://github.com/logos-co/logos-view-module) | `logos-core-nim` | Qt-free C++20 `CborListSource` and `lcn_ui_model.cddl` |
| [`logos-co/logos-view-module-runtime`](https://github.com/logos-co/logos-view-module-runtime) | `logos-core-nim` | `LogosSdkQt::qt`, `LogosQmlBridge` v2, `QmlSandbox`, `logos-qt-gen` |
| [`logos-co/logos-module-builder`](https://github.com/logos-co/logos-module-builder) | `logos-core-nim` | Nix `mkLogosUiLgxPackage.nix` builder for LGX v1 UI apps |
| [`logos-co/basecamp-installer-common`](https://github.com/logos-co/basecamp-installer-common) | `logos-core-nim` | Split Qt-free core (SLH-DSA-SHA2-192s, BLAKE3-256, ICU) and Qt6 host layer |
| [`logos-co/https-fetch-module`](https://github.com/logos-co/https-fetch-module) | `main` | Companion `https_fetch_module` implementing `lcn.storage_fetch` |
| [`logos-co/logos-node-nim`](https://github.com/logos-co/logos-node-nim) | `main` | 7-module node launcher (`lcn-node`: Storage, LEZ RLN, RLN, Membership Alloc, Delivery, Blockchain, OpenMetrics) |

### Ported Modules & UI Apps (`dlipicar/*` forks)

| Repository | Branch | App / Backend |
|---|---|---|
| [`dlipicar/logos-intents-module`](https://github.com/dlipicar/logos-intents-module) | `logos-core-nim` | `intents_module` (Qt-free C++20 intent router) |
| [`dlipicar/logos-chat-module`](https://github.com/dlipicar/logos-chat-module) | `logos-core-nim` | `chat_module` (native `logos-sdk-rust` `cdylib` wrapping `libchat` over `delivery_module` v1) |
| [`dlipicar/logos-membership-allocation-module`](https://github.com/dlipicar/logos-membership-allocation-module) | `logos-core-module` | `membership_allocation_module` (RLN membership allocation server over `lez_rln_module`) |
| [`dlipicar/logos-execution-zone-module`](https://github.com/dlipicar/logos-execution-zone-module) | `logos-core-module` | `lez_core` (LEZ core wallet/sequencer/bridge C++20 module) |
| [`dlipicar/lez-indexer-module`](https://github.com/dlipicar/lez-indexer-module) | `logos-core-module` | `lez_indexer_module` (LEZ v0.3.1 indexer C++20 module) |
| [`dlipicar/logos-package-manager-ui`](https://github.com/dlipicar/logos-package-manager-ui) | `logos-core-nim` | `package_manager_ui` / `package_manager_ui_{backend,view}` (built-in Q5 app) |
| [`dlipicar/logos-app-manager-ui`](https://github.com/dlipicar/logos-app-manager-ui) | `logos-core-nim` | `app_manager_ui` / `app_manager_ui_{backend,view}` (built-in Q5 app) |
| [`dlipicar/logos-storage-ui`](https://github.com/dlipicar/logos-storage-ui) | `logos-core-nim` | `logos-storage-ui` / `storage_ui_{backend,view}` (Logos Storage Vault UI) |
| [`dlipicar/logos-delivery-demo`](https://github.com/dlipicar/logos-delivery-demo) | `logos-core-nim` | `logos-delivery-demo` / `delivery_demo_{backend,view}` (official Delivery Demo UI + RLN + `O4` `consent_prompt`) |
| [`dlipicar/logos-blockchain-ui`](https://github.com/dlipicar/logos-blockchain-ui) | `logos-core-nim` | `logos-blockchain-ui` / `blockchain_ui_{backend,view}` (official 6-tab Blockchain Node UI) |
| [`dlipicar/openmetrics-ui`](https://github.com/dlipicar/openmetrics-ui) | `logos-core-nim` | `openmetrics-ui` / `openmetrics_ui_{backend,view}` (live OpenMetrics sparkline dashboard) |
| [`dlipicar/logos-chat-ui`](https://github.com/dlipicar/logos-chat-ui) | `logos-core-nim` | `logos-chat-ui` / `chat_ui_{backend,view}` (official Logos Chat UI — DirectV1 + GroupV3 e2e messaging) |
| [`dlipicar/logos-execution-zone-wallet-ui`](https://github.com/dlipicar/logos-execution-zone-wallet-ui) | `logos-core-nim` | `logos-lez-wallet-ui` / `lez_wallet_ui_{backend,view}` (LEZ App — Wallet, Explorer, Sequencer + `O4` `consent_prompt`) |

---

## 3. Prerequisites

- **Nix** with flakes enabled (`experimental-features = nix-command flakes`).
- Supported targets: `aarch64-darwin` (Apple Silicon macOS), `x86_64-linux`, `aarch64-linux`.
- *(Optional)* Accept the Logos public binary cache when prompted (or pass `--accept-flake-config`) to avoid rebuilding Qt6/LLVM from source:
  - Substituter: `https://cache.nix.logos.co/public`
  - Public key: `public:zaDAOkd+E3cQyFm9J7qejQYd9HoLJc1SJvnk68hNWeI=`

---

## 4. Quick Start (Managed Local Mode)

To build and launch Logos Basecamp directly from GitHub in **Managed mode** (it automatically spawns its own bundled `logosd` with `ui_views` (`basecamp_shell`), `package_manager`, `lcn_local_store`, `https_fetch`, `intents_module`, and the embedded Package Manager & App Manager UIs):

```bash
nix run github:logos-co/logos-basecamp/logos-core-nim
```

### Building Distributable Bundles

```bash
# macOS .app bundle (aarch64-darwin)
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-macos-app
open ./result/LogosBasecamp.app
# Or launch with CLI flags from a terminal:
./result/LogosBasecamp.app/Contents/MacOS/LogosBasecamp --new-instance

# Linux Wayland multi-process Form A (default — maximum view isolation)
nix run github:logos-co/logos-basecamp/logos-core-nim
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-appimage
./result/*.AppImage

# Linux non-Wayland Form B (single-process UI matching macOS, zero Wayland/qtwayland)
nix run github:logos-co/logos-basecamp/logos-core-nim#app-form-b
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-appimage-form-b
./result/*.AppImage

# Portable directory bundles (macOS or Linux Form A / Linux Form B)
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-bundle-dir
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-bundle-dir-form-b
./result/bin/LogosBasecamp

# Mock-backend mode (UI preview without starting logosd)
nix run github:logos-co/logos-basecamp/logos-core-nim#app-mock
```

---

## 5. Running the Full Stack (All 7 Ported Apps + Live 8-Module Node)

To run Logos Basecamp connected to all eight core/protocol modules (`storage`, `lez_rln`, `rln`, `membership_alloc`, `delivery`, `blockchain`, `openmetrics`, and `chat`) alongside all seven ported UI apps—either on an offline local devnet or connected to live **Testnet v0.4** peers—attach Basecamp to a `logos-node-nim` (`lcn-node`) session in **External Local mode** (`--session-dir`).

### Step 1: Build the Components

All packages can be built directly from GitHub:

```bash
# 1. Basecamp bundle + logosd with ui_views (includes libbasecamp_view and liblcn_call)
nix build github:logos-co/logos-basecamp/logos-core-nim#app -o ./out-basecamp
# On macOS you can also build the .app bundle:
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-macos-app -o ./out-basecamp-app
nix build github:logos-co/logosd-nim/master#logosd -o ./out-logosd
nix build github:logos-co/logosd-nim/master#logosctl -o ./out-logosctl

# 2. Logos Chat core module (native logos-sdk-rust cdylib wrapping libchat)
nix build github:dlipicar/logos-chat-module/logos-core-nim -o ./out-chat-module

# 3. The 8 ported Q5 LGX v1 UI app packages (`#app-lgx`)
nix build github:dlipicar/logos-package-manager-ui/logos-core-nim#app-lgx -o ./out-pm-ui
nix build github:dlipicar/logos-app-manager-ui/logos-core-nim#app-lgx -o ./out-app-mgr-ui
nix build github:dlipicar/logos-storage-ui/logos-core-nim#app-lgx -o ./out-storage-ui
nix build github:dlipicar/logos-delivery-demo/logos-core-nim#app-lgx -o ./out-delivery-demo
nix build github:dlipicar/logos-blockchain-ui/logos-core-nim#app-lgx -o ./out-blockchain-ui
nix build github:dlipicar/openmetrics-ui/logos-core-nim#app-lgx -o ./out-openmetrics-ui
nix build github:dlipicar/logos-chat-ui/logos-core-nim#app-lgx -o ./out-chat-ui
nix build github:dlipicar/logos-execution-zone-wallet-ui/logos-core-nim#app-lgx -o ./out-lez-wallet-ui
```

> **macOS note:** Keep session paths short (for example `/tmp/lcn-bc/t/session`) so Unix domain socket paths under `<session>/run/` stay well below macOS's 104-byte `SUN_LEN` limit.

### Step 2: Initialize the 7-Module Node Session

Use `lcn-node` to generate the initial 7-module `daemon-config.cbor`, keys, contract roots, and state directories, then stop it (`Ctrl+C`) once the 7 core modules reach `ready`:

```bash
# Testnet v0.4 profile (default ports: storage 8070, delivery 30303/9000, blockchain 3000/3400, openmetrics 127.0.0.1:9464)
nix run github:logos-co/logos-node-nim -- --network testnet-0.4 --data-dir /tmp/lcn-bc/t

# Or for an offline loopback-only devnet:
# nix run github:logos-co/logos-node-nim -- --network devnet --data-dir /tmp/lcn-bc/d
```

This creates `/tmp/lcn-bc/t/session/daemon-config.cbor` with the 7 core modules (`storage`, `lez_rln`, `rln`, `membership_alloc`, `delivery`, `blockchain`, `openmetrics`) configured.

### Step 3: Stage the 5 User-Installed UI Apps

`package_manager_ui` and `app_manager_ui` are already embedded inside `./out-basecamp` (`plugins/`) and `./out-basecamp-app` (`LogosBasecamp.app/Contents/plugins/`).

For the 5 feature apps (`storage_ui`, `delivery_demo`, `blockchain_ui`, `openmetrics_ui`, `chat_ui`), unpack each LGX v1 package's staged variant into `<user-dir>/plugins/<app_id>/` with the layout expected by `InstalledIntegrity::examine()` and `IntentRegistry`. Copy only these files, not the variant's `lib/`: the backend is installed by package (step 4, item 4), and Basecamp refuses to load a view whose folder holds native code (logos-qt-host's `refuseViewFolders`, `tests/installed_app_folders_test.cpp`):

```text
<user-dir>/plugins/<app_id>/
├── Main.qml                  # and all other files from staged/variants/<vid>/resources/*
├── <other QML/JS/SVG assets>
├── ui/
│   ├── basecamp-app.cbor     # from staged/variants/<vid>/data/basecamp-app.cbor
│   └── <backend>.lcnbd       # from staged/variants/<vid>/data/<backend>.lcnbd
└── artifacts.cbor            # canonical CBOR array of { id, kind, local_path, hash (BLAKE3-256) }
```

> Do **not** place copies of `package_manager_ui` or `app_manager_ui` inside `<user-dir>/plugins/`—Basecamp's built-in anti-hijack check loads those two exclusively from its own bundle.

### Step 4: Patch `daemon-config.cbor` to Add `ui_views`, Companion Modules, and UI Backends

Back up `daemon-config.cbor` and add the following entries (preserving canonical deterministic CBOR map/set ordering and `0600` file permissions, with `0700` state directories under `<session>/state/modules/<instance>`):

1. **Align `runtime.module_host`**:
   - Set `runtime.module_host` to `./out-logosd/libexec/logos-core/logos-module-host` so the module-host IPC wire version matches the `logosd` binary you run.
2. **Enable `ui_views`** (a session with the withdrawn `ui_bridge` block is refused; replace it):
   - Add the top-level `ui_views` block: `artifact` with id `basecamp_view` pointing at `./out-logosd/lib/logos-core/libbasecamp_view.{dylib,so}` (with its BLAKE3-256 hash), `auto_start: true`, and `in_process`, the apps whose views may run inside Logos Basecamp's own process (at least `package_manager_ui` and `app_manager_ui`). A view in Basecamp's process, or in a Linux view host that is not yet confined, has Basecamp's authority, so an app not listed there is not opened. **For a marked app, its screens are not confined: they can do what you can, such as read and write your files, start programs and reach the network.** For one, Qt has file writes the QML sandbox cannot see (`TextEdit`'s `textDocument`, `Canvas.save`, `grabToImage`'s `saveToFile`), so mark only apps you trust with your account. `socket_dir` is optional (`basecamp-shell.sock` is in `<session>/run` without it).
   - Upgrade `permissions.profile` to `"logos-core-nim.permission-profile.v2"`.
3. **Add companion modules & `chat_module`** (from `./out-logosd/lib/logos-core/`, `./out-basecamp/lib/logos-core/`, and `./out-chat-module/lib/`):
   - `local_store` (`liblcn_local_store.{dylib,so}`) — initialized with an empty valid `logos-core-nim.catalog.v1` CBOR document under `<session>/state/local_store/<blake3-hex>`.
   - `package_manager` (`liblogos_package_manager.{dylib,so}`).
   - `https_fetch` (`liblogos_https_fetch_module.{dylib,so}`).
   - `intents_module` (`liblogos_intents_module.{dylib,so}`).
   - `chat` (`libchat_module.{dylib,so}`, `placement: "process"`, `permissions: [logos-core-nim.host-ambient]` so `libchat` can reach the contact registry at `https://devnet.chat-kc.logos.co` or `LOGOS_CHAT_CONTACT_REGISTRY_URL`, `configuration` from `./out-chat-module/configuration-declaration.cbor`, `provisioned_configuration: {}`, `primary_contract` root `3712b6419baacacb1b8748bcdbb0c49e3e5707211d67efb497ef5d84a7ca1a9d`).
4. **Install the UI apps by package** (`logosctl module create --package`; G975). A backend added to
   daemon-config by hand has no view instance, and Basecamp refuses its app ("has no view pairing; install it
   again").
   - Sign each feature app's staged package and put it, with a catalog of them, in the local store, as
     `live-daemon-test` does: `lcn-pkg sign`, `lcn-pkg lgx pack`, then `lcn-pkg repo-sync --dir:<repo>
     --storage:local --sequence:N --objects-dir:<local_store root>`. Point `package_manager.catalog` at the
     catalog's digest (on a running node, ctl `reload-package-catalog`).
   - With logosd stopped, add the publisher's anchor: `logosctl --session-dir <session> trust anchor add --kid KID
     --key HEX <package>…`.
   - With logosd running, for each app: `logosctl package install NAME VERSION`, then `logosctl module create
     BACKEND --package NAME@VERSION --expect-commitment ROOT --request-key KEY`, ROOT being
     `result.inspection.manifest_commitment.value_root` of `logosctl --json package inspect NAME VERSION`. logosd
     creates the backend and the app's view instance and records the pair; `logosctl view-pairs --json` lists the
     pairs, as Basecamp reads them. Start the backend with `logosctl module start BACKEND --instance ID`. An
     installed backend runs in `process` placement: logosd does not place installed apps in `sandbox` yet.
   - Basecamp's own apps (`package_manager_ui`, `app_manager_ui`) are not installed this way yet. Basecamp refuses
     them ("has no view pairing") until it is decided how their views reach their backends.
   - Append the companion modules and `chat` to `orchestration.start`.
5. **Add least-privilege Capability Authority policy rules (`policy.rules`)**:
   - `basecamp_shell`'s and the view instances' authority is logosd's own (rules S16 to S18 and the pairing's grant); add nothing for them.
   - Grant `lcn_call` (the Module Inspector's path) `provider-access` (`discover`, `call`, `establish-route`, `renew-route`, `subscribe-event`) to the modules the Inspector may call, an operator `inspect` rule so its `list_grants` shows the grants, and a `revoke` rule (`targets: "issued"`). The `list_grants` call itself is logosd's rule S15 (G978). Keep the operator rule for `logosctl`'s `update_permission_settings`.
   - Grant `chat` `publish-event` on `chat_module`, `runtime-control` route methods (`establish_route`, `renew_route`, `close_route`, `list_modules`), and `provider-access` (`discover`, `call`, `establish-route`, `renew-route`, `subscribe-event`) to `delivery`.
   - Grant each UI backend `publish-event` on its own primary contract, `runtime-control` route methods (`establish_route`, `renew_route`, `close_route`, `list_modules`), and `provider-access` strictly to the core module(s) it talks to:
     - `storage_ui_backend` → `storage`
     - `delivery_demo_backend` → `delivery`, `rln`, `lez_rln`, `membership_alloc`
     - `blockchain_ui_backend` → `blockchain`
     - `openmetrics_ui_backend` → `openmetrics`, plus `lcn.metrics_source` on `{storage, delivery, blockchain}`
     - `chat_ui_backend` → `chat`
     - `package_manager_ui_backend` & `app_manager_ui_backend` → `package_manager`, `intents_module`, `https_fetch`, and `lcn.storage_fetch` on `{https_fetch, local_store}`

#### Optional: Connecting to Live Testnet v0.4 Bootstrap Peers

If you initialized with `--network testnet-0.4` and want live peer connectivity from behind a desktop NAT, update the `provisioned_configuration` CBOR of the three network modules in `daemon-config.cbor`:

- **Storage (`storage`)**:
  - Fetch live SPRs from `https://fleets.logos.co/logos-test/storage-network.json` (pass `User-Agent: curl/8.7.1`) and populate `network.bootstrap` with the returned `spr` strings.
- **Delivery (`delivery`)**:
  - Fetch the `logos.test` → `logos-node-delivery` entries from `https://fleets.logos.co/data.json`, format each as `/ip4/<Address>/tcp/<ServicePort>/p2p/<ServiceMeta.peer_id>`, and set `static_nodes`.
  - Set `mode = "edge"` (Filter + LightPush, works cleanly behind home NAT) and omit `rln` / `mix_rln` from `delivery`'s startup config while `https://testnet.lez.logos.co/` returns `null` for the older `testnet-0.4` RLN config account.
- **Blockchain (`blockchain`)**:
  - Set `network.initial_peers` to the Testnet v0.4 QUIC bootstrap peers:
    ```text
    /ip4/65.109.51.37/udp/3000/quic-v1/p2p/12D3KooWFrouXfmrR4nsLMtE7wu15DoMJ6VtoUtHinREZCvbWHar
    /ip4/65.109.51.37/udp/3001/quic-v1/p2p/12D3KooWJRGau8M1rjT7R5e4YYsgdFhsMX35nRDtMwCDjxQkXAHz
    /ip4/65.109.51.37/udp/3002/quic-v1/p2p/12D3KooWQXJavMDTRscjauFSgVAB1VLB6Rzpy2uY5SU9Tk7927tb
    /ip4/65.109.51.37/udp/50001/quic-v1/p2p/12D3KooWSQc7CcGtvWDPF1yCbBthFnQjprfCVHmfmNDUrSmqQsU1
    ```

### Step 5: Start `logosd` and Launch Logos Basecamp

In terminal 1, start `logosd`:

```bash
./out-logosd/bin/logosd --session-dir /tmp/lcn-bc/t/session
```

Verify that all modules reach `ready` (`logosd` built-ins + 7 core modules + `chat` + 4 companion modules + `basecamp_shell`, and each installed UI backend once started; `lcn_call` starts on first use, and an app's view instance when the app is opened):

```bash
./out-logosctl/bin/logosctl --session-dir /tmp/lcn-bc/t/session module ls
```

In terminal 2, launch Logos Basecamp attached to that session:

```bash
# macOS .app bundle
./out-basecamp-app/LogosBasecamp.app/Contents/MacOS/LogosBasecamp \
  --session-dir /tmp/lcn-bc/t/session \
  --user-dir /tmp/lcn-bc/user \
  --new-instance

# Or Linux / direct binary
./out-basecamp/bin/LogosBasecamp \
  --session-dir /tmp/lcn-bc/t/session \
  --user-dir /tmp/lcn-bc/user \
  --new-instance
```

What you should see once connected:
- **Storage**: Vault UI with live peers (50+ on `testnet-0.4`), quota/space metrics, sandboxed Powerbox file upload, and CID manifest fetch with byte progress.
- **Delivery Demo**: Official Logos Delivery Demo UI with `CONNECTED` status, `HEX`/`UTF-8` payload format switcher, unified Event Log, Messaging & Reliable Channels panels, and RLN & Testnet Allocation section (with host-mediated `basecamp.sensitive.prompt` unlock).
- **Blockchain**: Official 6-tab Blockchain Node UI (`Node`, `Rewards`, `Explorer`, `Wallet`, `Mining`, `Settings`) syncing live slots and peers.
- **Metrics (`openmetrics_ui`)**: Live OpenMetrics sparkline charts scraping `http://127.0.0.1:9464/metrics` and `lcn.metrics_source`.
- **Chat (`chat_ui` + `chat_module`)**: Official Logos Chat UI with persistent SQLCipher account address published to the contact registry (`https://devnet.chat-kc.logos.co`), live `Online` status adopting the shared `delivery` node, 1:1 DirectV1 and GroupV3 conversations, e2e-encrypted messaging, group member roster & invites, display name editing, and F12 DevTools (Errors, session logs, and GroupV3 epoch debug JSON).
- **Package Manager & App Manager**: Embedded built-in apps managing installed packages and running modules.
- **Module Inspector**: Live inspection of all 26 instances, routes, capabilities, and parsed CDDL surface interfaces.

---

## 6. Connecting to a Remote `logosd` Node

Logos Basecamp can also connect to a remote `logosd` runtime over TLS instead of running a local daemon:

```bash
LogosBasecamp \
  --node-mode remote \
  --remote-endpoint <host>:<port> \
  --remote-node-name <node-label> \
  --remote-runtime-id <runtime-id>
```

You can also switch between **Managed**, **External Local**, and **Remote** modes from the in-app **Settings → Node Connection** view.

---

## 7. Local Development & Input Overrides

To test local changes in any SDK, runtime library, or UI app fork against `logos-basecamp`, use Nix `--override-input` with `git+file://`:

```bash
# Example: build Logos Basecamp with a local checkout of logos-storage-ui
nix build .#app \
  --override-input logos-storage-ui "git+file:///path/to/logos-storage-ui?rev=$(git -C /path/to/logos-storage-ui rev-parse HEAD)"

# Example: build an individual UI app LGX v1 bundle locally
cd /path/to/logos-storage-ui
nix build .#default
```

---

## 8. Running Tests & QML Inspector

### Automated Nix Checks

```bash
# Host shell unit tests (55 tests), QML tests, mock tests, and sandbox checks
nix build github:logos-co/logos-basecamp/logos-core-nim#unit-tests
nix build github:logos-co/logos-basecamp/logos-core-nim#qml-tests
nix build github:logos-co/logos-basecamp/logos-core-nim#mock-tests
nix build github:logos-co/logos-basecamp/logos-core-nim#sandbox-test

# Linkage & symbol-hygiene gates (verify zero legacy core/QtRO linkage)
nix build github:logos-co/logos-basecamp/logos-core-nim#symbol-gate
nix build github:logos-co/logos-basecamp/logos-core-nim#link-gate
nix build github:logos-co/logos-basecamp/logos-core-nim#checks.$(nix eval --raw --impure --expr builtins.currentSystem).theme-literals

# End-to-end tests against a live logosd + all 6 ported UI apps
nix build github:logos-co/logos-basecamp/logos-core-nim#live-daemon-test
nix build github:logos-co/logos-basecamp/logos-core-nim#phase5-e2e-test

# Linux only: Wayland view isolation test
nix build github:logos-co/logos-basecamp/logos-core-nim#wayland-isolation-test
```

### Live QML Inspection (`app-inspector` + `logos-qt-mcp`)

To launch Basecamp with the QML Inspector enabled for automated UI inspection or debugging:

```bash
nix build github:logos-co/logos-basecamp/logos-core-nim#app-inspector -o ./out-inspector
nix build github:logos-co/logos-basecamp/logos-core-nim#logos-qt-mcp -o ./out-qt-mcp

./out-inspector/bin/LogosBasecamp \
  --session-dir /tmp/lcn-bc/t/session \
  --user-dir /tmp/lcn-bc/user \
  --new-instance
```

---

## 9. CLI Options Reference

| Flag | Description |
|---|---|
| `-u, --user-dir <path>` | Override the Basecamp data directory (isolates `plugins/`, `modules/`, `module_data/`, logs) |
| `--session-dir <path>` | Attach to an already-running local `logosd` session directory (External Local mode) |
| `--development-trust` | Managed mode only, when Basecamp initializes a new node session: turn development trust on (`logosctl init --development`). The node is then **non-production**. Off unless given; needed for apps built with `devSign = true` |
| `--node-mode <mode>` | Connection mode: `managed` (default), `external`, or `remote` |
| `--remote-endpoint <host:port>` | Remote `logosd` endpoint when `--node-mode remote` |
| `--remote-node-name <name>` | Display label for the remote node |
| `--remote-runtime-id <id>` | Expected remote runtime identity |
| `--uri <uri>` | Dispatch a deep-link URI on launch |
| `--new-instance` | Allow launching alongside another running Logos Basecamp instance |
| `--intents-attention <mode>` | Configure intent attention behavior |
| `--module <name>` | Open a specific module/app directly |
| `--modules-dir <path>` | Override modules search path |
| `--qml-source <path>` | Load an alternate QML entry point |
| `--width <px>` / `--height <px>` | Initial window dimensions |

---

## 10. Troubleshooting

- **`logos-module-host: a frame does not decode` (exit 70) on `logosd` startup**:
  - Cause: `runtime.module_host` inside `daemon-config.cbor` points to an older `logosd` build than the `logosd` binary being executed.
  - Fix: Update `runtime.module_host` in `daemon-config.cbor` to `<your-logosd>/libexec/logos-core/logos-module-host`.
- **Delivery stays `Failed` when connecting to `testnet-0.4`**:
  - Cause: The testnet LEZ sequencer currently returns `null` for the older `testnet-0.4` RLN config account, aborting `mix_rln` startup.
  - Fix: Remove `rln` and `mix_rln` from `delivery`'s `provisioned_configuration` and set `mode = "edge"` with live `logos.test` `static_nodes`.
- **Blockchain stays stuck in `loaded` after a long offline gap**:
  - Cause: Replaying tens of thousands of RocksDB blocks on startup can exceed the startup timeout.
  - Fix: Stop `logosd` and clear `<session>/state/modules/blockchain/node` (keeping `keystore.yaml` and `prover/` intact), then restart `logosd`.
- **macOS `unix socket path too long` errors**:
  - Cause: macOS limits `sockaddr_un.sun_path` to 104 bytes.
  - Fix: Use a short `--session-dir` path such as `/tmp/lcn-bc/t/session`. In managed mode Basecamp picks the node's session itself (`<data dir>/node`, or `~/.lcn-bc/<8 hex>` when that is too long) and says so in its log; if even that does not fit, start it with a shorter `--user-dir`.
- **Managed mode refuses to start: "holds files but no runtime state"**:
  - Cause: the node's session directory (`<data dir>/node` or `~/.lcn-bc/<8 hex>`) exists and is not empty, but has no `state/store/runtime-state.cbor`. Basecamp never deletes it.
  - Fix: move the directory aside (or repair it with `logosctl`), then start Basecamp again.
- **UI app fails to load with an integrity error**:
  - Cause: A QML, JS, SVG, or CBOR file inside `<user-dir>/plugins/<app_id>/` was modified without updating `artifacts.cbor`.
  - Fix: Re-stage the app from its Nix LGX build output and regenerate canonical BLAKE3-256 hashes in `artifacts.cbor`.

# Running Logos Basecamp

This guide explains how to build, run, connect, and test **Logos Basecamp** together with `logosd` (`logosd-nim`), `lcn-node` (`logos-node-nim`), all 10 protocol modules (`storage`, `lez_rln`, `rln`, `membership_alloc`, `membership_allocation`, `delivery`, `blockchain`, `openmetrics`, `chat`, `lez_core`, `lez_indexer`), and all 8 Q5 UI apps.

For internal architecture diagrams, Form A vs. Form B details, and `Backend <-> View Module <-> QML` interfaces, see [**`ARCHITECTURE.md`**](../ARCHITECTURE.md).

---

## 1. Repository & Branch Map

The `logos-basecamp` flake locks every dependency below in `flake.lock`, so it builds standalone from GitHub without `--override-input`.

### Core Platform, Daemon, SDKs & Shell (`logos-co/*`)

| Repository | Branch | Role |
|---|---|---|
| [`logos-co/logos-core-nim`](https://github.com/logos-co/logos-core-nim) | `master` | Logos Core runtime, Capability Authority, `lcn-pkg`, `logos-module-host` |
| [`logos-co/logosd-nim`](https://github.com/logos-co/logosd-nim) | `master` | Daemon (`logosd`), `logosctl`, `lcn_call`, `logos_package_manager`, `lcn_local_store`, `D1`/`D2` host-group & install-config ops |
| [`logos-co/logos-qt-host`](https://github.com/logos-co/logos-qt-host) | `master` | `lcn-qt-host`, `lcn-qt-view-host`, `liblcn_qml_adapter` (`Logos.View 1.0`), `lcn-view-kit`, `logos-qml-check`, `LcnQt::guard`, `LcnQt::embed` (Form A & Form B), `Logos.ViewKit` |
| [`logos-co/logos-sdk-cpp`](https://github.com/logos-co/logos-sdk-cpp) | `master` | C++20 module SDK (`RouteSet`, deterministic CBOR, `logos-cpp-gen`) |
| [`logos-co/logos-ui-contracts`](https://github.com/logos-co/logos-ui-contracts) | `master` | Shared UI contracts including `O4` `consent_prompt` |
| [`logos-co/logos-basecamp`](https://github.com/logos-co/logos-basecamp) | `logos-core-nim` | Zero-Qt launcher, `basecamp_shell`, `main_ui`, Form A & Form B builds |
| [`logos-co/logos-module-builder`](https://github.com/logos-co/logos-module-builder) | `logos-core-nim` | Nix `mkLogosAppLgxPackage` builder for multi-module Q5 `.lgx` apps |
| [`logos-co/basecamp-installer-common`](https://github.com/logos-co/basecamp-installer-common) | `logos-core-nim` | Split Qt-free core (SLH-DSA-SHA2-192s, BLAKE3-256, Q5 app classification) and Qt 6 host layer |
| [`logos-co/https-fetch-module`](https://github.com/logos-co/https-fetch-module) | `main` | Companion `https_fetch` module implementing `lcn.storage_fetch` |
| [`logos-co/logos-node-nim`](https://github.com/logos-co/logos-node-nim) | `main` | Node launcher (`lcn-node`) & 10-module `pack-all` catalog builder |

### Protocol Modules & Q5 UI Apps (`dlipicar/*` forks)

| Repository | Branch | Modules |
|---|---|---|
| [`dlipicar/logos-intents-module`](https://github.com/dlipicar/logos-intents-module) | `logos-core-nim` | `intents_module` (Qt-free C++20 intent router) |
| [`dlipicar/logos-storage-nim`](https://github.com/dlipicar/logos-storage-nim) | `logos-core-module` | `storage_module` (v0.6.1, contract v3) |
| [`dlipicar/logos-delivery`](https://github.com/dlipicar/logos-delivery) | `logos-core-module` | `delivery_module` (v0.42.0, contract v1) |
| [`dlipicar/logos-blockchain`](https://github.com/dlipicar/logos-blockchain) | `lcn/blockchain-module` | `blockchain_module` (0.4.4, contract v3) |
| [`dlipicar/logos-rln-modules`](https://github.com/dlipicar/logos-rln-modules) | `logos-core-module` | `lez_rln_module` (v6.3.2 / LEZ v0.4.1) & `rln_module` |
| [`dlipicar/logos-membership-allocation-client-module`](https://github.com/dlipicar/logos-membership-allocation-client-module) | `logos-core-module` | `membership_allocation_client_module` |
| [`dlipicar/logos-membership-allocation-module`](https://github.com/dlipicar/logos-membership-allocation-module) | `logos-core-module` | `membership_allocation_module` (RLN allocator server) |
| [`dlipicar/openmetrics-module`](https://github.com/dlipicar/openmetrics-module) | `logos-core-module` | `openmetrics_module` |
| [`dlipicar/logos-chat-module`](https://github.com/dlipicar/logos-chat-module) | `logos-core-nim` | `chat_module` (Rust `logos-sdk-rust` wrapping `libchat`) |
| [`dlipicar/logos-execution-zone-module`](https://github.com/dlipicar/logos-execution-zone-module) | `logos-core-module` | `lez_core` (v0.8.1 LEZ wallet/sequencer/bridge) |
| [`dlipicar/lez-indexer-module`](https://github.com/dlipicar/lez-indexer-module) | `logos-core-module` | `lez_indexer_module` (v1.2.2) |
| [`dlipicar/logos-package-manager-ui`](https://github.com/dlipicar/logos-package-manager-ui) | `logos-core-nim` | `logos-package-manager-ui` (`package_manager_ui_{backend,view}`, built-in Q5 app) |
| [`dlipicar/logos-app-manager-ui`](https://github.com/dlipicar/logos-app-manager-ui) | `logos-core-nim` | `logos-app-manager-ui` (`app_manager_ui_{backend,view}`, built-in Q5 app) |
| [`dlipicar/logos-storage-ui`](https://github.com/dlipicar/logos-storage-ui) | `logos-core-nim` | `logos-storage-ui` (`storage_ui_{backend,view}`) |
| [`dlipicar/logos-delivery-demo`](https://github.com/dlipicar/logos-delivery-demo) | `logos-core-nim` | `logos-delivery-demo` (`delivery_demo_{backend,view}`) |
| [`dlipicar/logos-blockchain-ui`](https://github.com/dlipicar/logos-blockchain-ui) | `logos-core-nim` | `logos-blockchain-ui` (`blockchain_ui_{backend,view}`) |
| [`dlipicar/openmetrics-ui`](https://github.com/dlipicar/openmetrics-ui) | `logos-core-nim` | `openmetrics-ui` (`openmetrics_ui_{backend,view}`) |
| [`dlipicar/logos-chat-ui`](https://github.com/dlipicar/logos-chat-ui) | `logos-core-nim` | `logos-chat-ui` (`chat_ui_{backend,view}`) |
| [`dlipicar/logos-execution-zone-wallet-ui`](https://github.com/dlipicar/logos-execution-zone-wallet-ui) | `logos-core-nim` | `logos-lez-wallet-ui` (`lez_wallet_ui_{backend,view}`, LEZ App) |

---

## 2. Prerequisites

- **Nix** with flakes enabled (`experimental-features = nix-command flakes`).
- Supported targets: `aarch64-darwin` (macOS 14.4+), `x86_64-linux`, `aarch64-linux`, and `x86_64-windows` (cross-built on `x86_64-linux`, executed natively on Windows 11).
- *(Optional)* Accept the Logos public binary cache (`--accept-flake-config`):
  - Substituter: `https://cache.nix.logos.co/public`
  - Public key: `public:zaDAOkd+E3cQyFm9J7qejQYd9HoLJc1SJvnk68hNWeI=`

---

## 3. Quick Start (Managed Mode)

In **Managed mode**, `LogosBasecamp` initializes a local `logosd` session with `basecamp_shell`, `logos_package_manager`, `lcn_local_store`, `https_fetch`, `intents_module`, and the two built-in Q5 apps (`package_manager_ui`, `app_manager_ui`), starts `lcn-qt-host`, and tears `logosd` down cleanly when you quit.

```bash
# Default build (Linux Form A Wayland multi-process / macOS Form B shared ui group)
nix run github:logos-co/logos-basecamp/logos-core-nim

# Linux non-Wayland Form B (single-process UI matching macOS, zero Wayland)
nix run github:logos-co/logos-basecamp/logos-core-nim#app-form-b
```

### Distributable Bundles

```bash
# macOS .app bundle (aarch64-darwin)
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-macos-app
open ./result/LogosBasecamp.app
# Or launch with flags:
./result/LogosBasecamp.app/Contents/MacOS/LogosBasecamp --development-trust

# Linux Wayland Form A (default)
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-bundle-dir
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-appimage
./result/*.AppImage

# Linux non-Wayland Form B (zero Wayland)
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-bundle-dir-form-b
nix build github:logos-co/logos-basecamp/logos-core-nim#bin-appimage-form-b
./result/*.AppImage

# Windows x86_64 UCRT (cross-built on x86_64-linux)
nix build github:logos-co/logos-basecamp/logos-core-nim#packages.x86_64-windows.bin-bundle-dir
nix build github:logos-co/logos-basecamp/logos-core-nim#packages.x86_64-windows.bin-installer
# On Windows a package runs only from a folder that no other account can change: not directly under C:\, but in your own user
# folder, or where the setup program puts it (G1480).

# Mock-backend mode (UI preview without logosd)
nix run github:logos-co/logos-basecamp/logos-core-nim#app-mock
```

---

## 4. Running with a Live `lcn-node` Session & Installing Q5 Apps

To run Basecamp alongside live protocol modules (`storage`, `delivery`, `blockchain`, `rln`, `lez_rln`, `membership_alloc`, `membership_allocation`, `openmetrics`, `chat`, `lez_core`, `lez_indexer`) — either on an offline devnet or connected to **Testnet v0.4 / `logos.test`** — combine `logos-node-nim` (`lcn-node`) with Basecamp.

### Step 1: Build Basecamp, `lcn-node`, and Q5 App Packages

```bash
# Basecamp (use #app-form-b on Linux for non-Wayland Form B, or #bin-macos-app on macOS)
nix build github:logos-co/logos-basecamp/logos-core-nim#app -o ./out-basecamp

# The six user apps as a catalogue for this system, signed with the test key that everybody has (tests only)
nix build github:logos-co/logos-basecamp/logos-core-nim#test-catalogue -o ./out-catalogue

# A single Q5 package from its fork: staged/ has the unsigned files; the .lgx is signed with a key that the build throws away
nix build github:dlipicar/logos-storage-ui/logos-core-nim#app-lgx -o ./out-storage-ui
nix build github:dlipicar/logos-delivery-demo/logos-core-nim#app-lgx -o ./out-delivery-demo
nix build github:dlipicar/logos-blockchain-ui/logos-core-nim#app-lgx -o ./out-blockchain-ui
nix build github:dlipicar/openmetrics-ui/logos-core-nim#app-lgx -o ./out-openmetrics-ui
nix build github:dlipicar/logos-chat-ui/logos-core-nim#app-lgx -o ./out-chat-ui
nix build github:dlipicar/logos-execution-zone-wallet-ui/logos-core-nim#app-lgx -o ./out-lez-wallet-ui
```

### Step 2: Run `lcn-node` (Testnet v0.4 or Devnet)

```bash
# Live Testnet v0.4 node (Storage, LEZ RLN v6.3.2, RLN, Membership Alloc, Delivery, Blockchain, OpenMetrics)
nix run github:logos-co/logos-node-nim -- --network testnet-0.4 --data-dir /tmp/lcn-bc/t

# Or pack all 10 protocol modules into signed .lgx bundles + local catalog:
nix run github:logos-co/logos-core-nim#lcn-pkg -- keygen --out:./dev.key
nix run github:logos-co/logos-node-nim#pack-all -- --key ./dev.key --kid dev --out /tmp/lcn-bc/pack
```

> **macOS note:** Keep session paths short (such as `/tmp/lcn-bc/t/session`) so Unix domain socket paths stay below macOS's 104-byte `SUN_LEN` limit.

### Step 3: Stage & Install Q5 Apps via `StoreOrder` / `logosctl`

User Q5 apps are installed as signed multi-module `.lgx` packages through `logos_package_manager` and `logosctl` (or interactively via the built-in **Package Manager** / **App Manager** apps). On Windows a package needs a Windows variant (`windows-x86_64`), and nothing limits what the program of an installed app can reach there.

1. In Basecamp, open **Settings > Package Repositories > Add an offline catalogue** and choose the catalogue's folder. With `logosctl` instead: copy the catalogue's `objects/` into `<session>/state/local-store/`, trust its key (`logosctl trust anchor add --development ...` for the test key, which is in `nix/catalogue/test.pub`) and load the catalogue (`logosctl catalog reload --storage local --file ./out-catalogue/catalog.cbor`). [TESTING.md](../TESTING.md) has the commands.
2. Install via Basecamp's **Package Manager** or **App Manager**:
   - `ViewPackageVerifier` validates the format-1 view stub digest (`liblcn_stubcheck`), `view.cbor`, and QML resources (`O_NOFOLLOW`) before installation commits.
   - `StoreOrder` installs the package, pins `<app>_backend` (`sandbox` on Linux/macOS, `process` on Windows) and `<app>_view` (`sandbox` on Linux Form A, `process` on Form B), creates both module instances, applies `D1` `configure-module-install` on `<app>_view` (protected `resource_folder` + `"surface"` channel in Form A, zero `host_channels` in Form B), and issues the `Option A2` `grant-provider-access` route grant from `<app>_view` to `<app>_backend`.
3. **Form B first opening (macOS, Windows, and Linux Form B):** The install itself admits `<app>_view` into host group `"ui"` (`D2` `admit-group-member`, G1476); the yes to the install sheet is the consent. The app opens in the running window (G1477), and the other open apps stay. If an app that has ended could not leave the window's program, the window takes no new app, and opening one shows **`WindowRestartDialog`** ("Not now" or "Restart window"). After the yes `logosd` stops `"ui"` and starts it again (G1474), and the backends keep running. The window closes and comes back with the app open. If it is not back within a minute, start Logos Basecamp again.

### Step 4: Launch Basecamp Against a Session

```bash
# Attach in External Local mode to a prepared session (Linux Form A / Form B)
./out-basecamp/bin/LogosBasecamp \
  --node-mode external \
  --session-dir /tmp/lcn-bc/t/session \
  --user-dir /tmp/lcn-bc/user \
  --development-trust

# Inspect live modules, routes, and Form B host group status
./out-basecamp/bin/logosctl --session-dir /tmp/lcn-bc/t/session status
./out-basecamp/bin/logosctl --session-dir /tmp/lcn-bc/t/session module ls
./out-basecamp/bin/logosctl --session-dir /tmp/lcn-bc/t/session route ls
./out-basecamp/bin/logosctl --session-dir /tmp/lcn-bc/t/session group ls ui   # Form B only
```

### Live Features Across All 8 Q5 Apps

- **Package Manager & App Manager (built-in):** Browse catalogs, inspect signatures/dependencies, and trigger shell-confirmed installs/uninstalls.
- **Logos Storage (Vault):** Live `logos.test` peers, storage quota, sandboxed Powerbox file uploads (`Host.pickFile` + chunked transfer), and CID manifest downloads (`Host.saveFile`).
- **Logos Delivery Demo:** Live Peer ID, Multiaddrs, ENR, messaging, reliable channels, and RLN keystore unlock mediated through `O4` `consent_prompt` on `basecamp_shell`.
- **Logos Blockchain:** 6-tab node explorer (`Node`, `Rewards`, `Explorer`, `Wallet`, `Mining`, `Settings`) syncing live slots and peers.
- **OpenMetrics:** Live sparkline charts scraping `openmetrics_module` and `lcn.metrics_source`.
- **Logos Chat:** Persistent encrypted account, DirectV1 & GroupV3 conversations over `chat_module` and `delivery_module`.
- **LEZ App (`logos-lez-wallet-ui`):** Public/private accounts, Explorer, Sequencer, and `O4` `consent_prompt` wallet unlock/create/restore over `lez_core` and read-only `blockchain_module`.

---

## 5. Connecting to a Remote `logosd` Node

```bash
LogosBasecamp \
  --node-mode remote \
  --remote-endpoint <host>:<port> \
  --remote-node-name <node-label> \
  --remote-runtime-id <runtime-uuid>
```

You can also switch between **Managed**, **External Local**, and **Remote** modes in **Settings -> Node Connection**. In remote mode, local-only operations (`consent_prompt`, `[G327]`) are refused fail-closed.

---

## 6. Local Development & Flake Input Overrides

```bash
# Test a branch or commit of any UI app against Basecamp
nix build '.#app' \
  --override-input logos-storage-ui "github:dlipicar/logos-storage-ui/<branch-or-rev>"

# Build a single Q5 app .lgx package locally
cd /path/to/logos-storage-ui
nix build '.#app-lgx'
```

---

## 7. Automated Tests & Verification Suites

```bash
# Full check suite (64 checks on x86_64-linux, 31 checks on aarch64-darwin)
nix flake check --no-update-lock-file

# Core unit, QML, mock, and sandbox checks
nix build '.#b1-unit-tests' -L
nix build '.#unit-tests' -L
nix build '.#qml-tests' -L
nix build '.#mock-tests' -L
nix build '.#sandbox-test' -L
nix build '.#evil-app-same' -L
nix build '.#generated-current' -L
nix build '.#installer-revisions' -L

# Hygiene, single-image, and portability gates
nix build '.#symbol-gate' '.#symbol-gate-negative' -L
nix build '.#link-gate' '.#link-gate-negative' -L
nix build '.#shell-single-image-gate' '.#shell-single-image-gate-bundle' '.#shell-single-image-gate-negative' -L
nix build '.#qml-debugger-test' -L

# Linux-specific gates & live end-to-end suites (Form A + Form B)
nix build '.#glibc-gate' '.#host-sonames-gate' -L
nix build '.#b1-e2e-test' -L
nix build '.#b2-e2e-test' -L
nix build '.#symbol-gate-form-b' '.#link-gate-form-b' '.#shell-single-image-gate-form-b' '.#shell-single-image-gate-bundle-form-b' -L
nix build '.#glibc-gate-form-b' '.#host-sonames-gate-form-b' '.#no-wayland-gate-form-b' -L
nix build '.#b2-form-b-e2e-test' -L
nix build '.#direct-static-modules' -L

# Windows cross-build gates (from x86_64-linux)
nix build '.#packages.x86_64-windows.ucrt-gate' '.#packages.x86_64-windows.symbol-gate' '.#packages.x86_64-windows.symbol-gate-negative' '.#packages.x86_64-windows.win-tests' -L
```

On Windows 11, run the native E2E and NSIS smoke script against the built bundle, test directory, and installer:

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\windows\run-basecamp-win-e2e.ps1 `
  -BundleDir <path-to-bin-bundle-dir> `
  -TestsDir <path-to-win-tests\bin> `
  -InstallerExe <path-to-setup.exe>
powershell -NoProfile -ExecutionPolicy Bypass -File tests\windows\run-launcher-win.ps1 `
  -BundleDir <path-to-bin-bundle-dir> -ManifestsBeside
```

The second one starts Basecamp for persons whose folder has a space, an accent or Cyrillic letters. `-ManifestsBeside`
is for the programs that the `ucrt-gate` lists as having no UTF-8 manifest yet. It also puts copies of the package where other
accounts could change it. `-SecondDisk` and `-DiskWithoutLists` name a disk with NTFS and one with exFAT for more of these rows. The unit
programs' script takes `-DiskWithoutLists` too, and `-DiskAtFolder` for the folder at which a disk without a letter comes in.

The setup program has a script of its own. (What it makes above the chosen folder stays after a removal, empty and for the person alone.) It takes a setup program with another name, so that an installed Basecamp stays as it is:

```bash
nix build '.#packages.x86_64-windows.test-installer' -L
```

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File tests\windows\run-setup-win.ps1 -Setup <path-to-setup.exe>
```

Installing, opening, managing and removing apps has a test of its own, with the package that the installer put in place. Build its
folder, copy it to the Windows machine and run it there:

```bash
nix build '.#packages.x86_64-windows.win-apps-test' -L
```

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File run-basecamp-win-apps.ps1
```

It has the steps of the Linux check `intents-e2e-test` and presses keys as a person does. So somebody has to be logged in with the
screen unlocked, and has to leave the computer alone while it runs. It takes a new folder, `-WorkDir`, and leaves the person's own
session alone.

### Live QML Inspector (`app-inspector` + `logos-qt-mcp`)

```bash
nix build github:logos-co/logos-basecamp/logos-core-nim#app-inspector -o ./out-inspector
nix build github:logos-co/logos-basecamp/logos-core-nim#logos-qt-mcp -o ./out-qt-mcp
./out-inspector/bin/LogosBasecamp --development-trust
```

---

## 8. CLI Options Reference

Matches `launcher/main.cpp`:

| Flag | Description |
|---|---|
| `--session-dir <dir>` | Override the `logosd` session directory (External Local mode or custom Managed session). Keep it, and the user data directory, out of a folder that a cloud service syncs: other computers write there, and Basecamp does not check what the sync program brings from them |
| `--user-dir <dir>` | Override the Basecamp user data directory. On Windows this has to be a folder on a disk with NTFS, and Basecamp takes the rights of all other accounts away, for the folder and what is in it. One that has other things in it than Basecamp's is refused (section 9) |
| `--node-mode, --mode <mode>` | Connection mode: `managed` (default), `external`, or `remote` |
| `--remote-endpoint <addr>` | Remote `logosd` endpoint (`remote` mode) |
| `--remote-node-name <name>` | Display label for the remote node (`remote` mode) |
| `--remote-runtime-id <id>` | Expected remote runtime UUID (`remote` mode) |
| `--development-trust, --dev-trust` | Initialize `trust.cbor` with `development = true` (`NON-PRODUCTION`) |
| `--uri <basecamp://...>` | Deliver a `basecamp://` deep link (also accepted as a positional argument) |
| `--new-instance` | Start an isolated instance session |
| `--intents-attention <mode>` | Intent attention policy: `bundled`, `interactive`, or `immediate` |
| `--width <px>` / `--height <px>` | Initial shell window dimensions |
| `--timeout-ms <ms>` | How long a start waits while nothing gets on (default `180000`). As long as `logosd` takes steps, a start has no limit. If you raised `startup_deadline_ms`, `stop_deadline_ms` or `apply_deadline_ms` in its configuration above two minutes, give more here than that |
| `--no-wait-window` | Skip `basecamp_shell.wait_window` RPC after `logosd` becomes ready |
| `--start-fresh <module>` | Give up the former state of this built-in part. For a start that ended with "The stored state of … is neither under … nor under …" or "… is not under … any more". It stops in the same way when you removed that state yourself with `logosctl state purge` and a later package has the part again: the session does not say who removed it |
| `--config-only` | Write `daemon-config.cbor` and `trust.cbor` and exit `0` |
| `--help, -h` | Print CLI usage |

---

## 9. Troubleshooting

- **`logos-module-host: a frame does not decode` (exit 70) on `logosd` startup:**
  - `runtime.module_host` in `daemon-config.cbor` points to a different `logosd` build than the running `logosd`. Use the bundled `libexec/logos-core/logos-module-host` from the same build.
- **View stub rejected at load (`is not on the trusted-native list ... and is not a view stub`):**
  - The format-1 view stub was modified, stripped, or built for a different platform. Rebuild with `lcn-view-kit` (`dontStrip`/`dontPatchELF`/`dontFixDarwinDylibNames`) so the stub bytes match `lcn-viewstub digest`.
- **Form B third-party view refuses to start:**
  - Basecamp starts a view only as a member of host group `"ui"`. The install admits it, and opening the app does so if the install could not (G1476). If `logosd` answers `restart_required`, or core says that the host "predates the group's current definition", the running window cannot take it and `"ui"` needs a restart (by hand: `logosctl --session-dir <dir> group stop ui --start-again`). Inspect group state with `logosctl --session-dir <dir> group ls ui`.
- **Keeping an app out of the window:**
  - `logosctl group remove ui <app>_view` does not: opening the app, by a link too, admits it again. Give a deny rule, or uninstall the app.
- **macOS or Windows `unix socket path too long` errors:**
  - macOS limits `sockaddr_un.sun_path` to 104 bytes and Windows to 108 bytes. Use a short `--session-dir` (e.g., `/tmp/lcn-bc/s` on macOS or `%LOCALAPPDATA%\lcn-bc\s` on Windows).
- **Managed mode refuses to start ("holds files but no runtime state"):**
  - The session directory is non-empty without `state/store/runtime-state.cbor`. Basecamp never deletes unknown files; move the directory aside or pass a fresh `--session-dir`.
- **"… can be changed by another account …, and something is in it already", or "… belongs to another account …" (Windows):**
  - The folder of the session or of Basecamp's data gives other accounts of the computer the right to write, or another account made it, and it is not empty. Basecamp does not start on it, since another account could have put something there. That is so for a folder that somebody else copied or restored for you, and for one that you copied to a second disk. A new or an empty folder is made private by itself.
  - Choose another folder, with `--user-dir` for Basecamp's data or `--session-dir` for the session. Or, if everything in it is yours, run the line that the message names, in a usual command prompt and not as an administrator. It copies everything into a new folder that only your account can use, and changes nothing where one of its four commands fails. Links in it are not copied. The former folder stays beside the new one, with `-before` after its name; remove it when Basecamp works with the new one. If Windows refuses the first command, a program still has a file of the folder open, or your account may not rename it: choose another one then. For a moment the new folder has the rights of the folder above it. On a disk where others can write, and with people on this computer whom you do not trust, choose a folder in your own profile instead.
- **"… has things in it that are not Basecamp's" (Windows):**
  - `--user-dir` names a folder that holds something else, as Documents would. Basecamp would take the rights of all other accounts away there, so it asks for a folder of its own. If all of it is Basecamp's data after all, the commands of the message copy it into a folder of its own.
- **"… is on a disk that does not keep whose a folder is" (Windows):**
  - A memory stick with exFAT or FAT32, or some network folders: every account that can use the disk could change Basecamp's data. Choose a folder on a disk with NTFS.
- **An app from a web address does not install, "the route to the binding's provider is not established":**
  - The module that downloads, `https_fetch`, does not run. `logosctl module list` has its state and why it failed. A rule or a permission that was set on it stays, also with an update. Apps of the local store install without it.
- **An app from a web address does not install, or the list of apps from a server stays empty, and the network works:**
  - Nobody that this computer trusts may vouch for the server. In a company or a school that reads its people's traffic that is so for every server. The message says that it may be so, and not whether it is; the log says neither yet.
  - On Windows the certificates count that Windows trusts, a company's among them.
  - On Linux and macOS: if `SSL_CERT_FILE` or `SSL_CERT_DIR` is set where Basecamp is started, only what they name (the folder made with `openssl rehash`). Otherwise the system's list: `/etc/ssl/cert.pem` on macOS; on Linux the first of `/etc/ssl/certs/ca-certificates.crt`, `/etc/pki/tls/certs/ca-bundle.crt`, `/etc/ssl/ca-bundle.pem` and `/etc/ssl/cert.pem`.
  - On macOS certificates in the keychain do not count. For a company's own, start Basecamp from a terminal with `SSL_CERT_FILE` naming a file that holds it and the public ones. A start from the Dock does not get the variable.
- **"This session was last used by a newer Logos Basecamp":**
  - The session's stored state has a form that this package cannot read. Nothing was changed. Start the newer package, or pass another `--session-dir`.
- **"Left out, since this version does not take what was set", after an update:**
  - What a person set on a built-in part (`logosctl config stage`, `permissions set`, or in Settings) goes over to the updated one, one key or permission at a time. This version does not know the named one, or takes other values for it. For a setting the version's own value holds now, and a permission is denied. Set it again if you need it. A later version that takes the former value has it back.
- **"One of your rules is for a contract that … had in another version", or "for a module that …":**
  - The app's new version has no contract or module of the name that the rule is about. It may have the same one under another name, and no rule covers that name. The window has the rule, the former name and the names that the app has now.
  - Change the rule in `own-changes` or put `#` before it, then restart Basecamp. The app stays closed until then, over every start.
  - A rule by the name of a module or a contract is for that one and no other, also not for one that a later version of the app adds.
  - To forbid something that the app does, whatever its modules are called, name its package: `--subject-package=<package>` in place of `--subject-module=<module>`. To forbid that it is started or stopped, use `--target-package=<package>` in place of `--target-module=<module>`. The window starts an app as `logosctl` does, so a rule that `logosctl` may not start it keeps it closed in the window too. The window and the log have such a line, to be copied. It is for a package of that name from another publisher too. A line with an option twice, with `:` for `=` or with a tab gets none.
  - A rule against using the app (`--contract`, `--provider-module`) is for the contract or module that it names. No rule covers all that an app provides, and a rule on an interface that the app implements is not looked at here: the app opens with it. After a new version, look at what the app has (`logosctl module list`), and give the rule for that too.
- **"… : this version has a module or a contract that no version before it had":**
  - The app opens, and your rule goes on for the module or contract that it names. It does not cover the new one. `logs/logosd.log` has the rule, the new name, and the line for the whole app where there is one.
  - Settings says so until a rule of yours names the new one too, or until the rule for the other one is out. If you want no rule for it, nothing is to do.
- **"A rule of yours forbids something about the contract …" or "about the module …", or the same in Settings:**
  - Basecamp finds that contract or module in none of the apps that it has listed, so the rule holds none of these back. An app that the list does not take stays closed. Take the rule out, or give it again for the right contract. If the app is there and its rule is still wanted, the list of the session's apps (`known-apps.cbor`) lost the version that the rule is for.
  - "The list of this session's apps is not used", and Basecamp does not start: with such a rule nobody can tell which app it is for. The message names the rule and both ways out.
- **"Basecamp cannot read what your rules cover. Your apps open after a restart of Basecamp.":**
  - Another version of Basecamp wrote `own-changes-state.cbor`, or the file is damaged. The next start writes it again.
- **"The settings of … cannot be read":**
  - An update reads them before it changes anything, so that no restriction is lost. The message has `logosctl`'s reason; `logosctl --session-dir <dir> state show` gives the same answer.
- **"logosd ended", after an update:**
  - The session has its former configuration again, unless stored state had moved to the new one; the message says which. The former package still starts then. `logs/logosd-starting.log` has `logosd`'s reason.
- **Blockchain warm restart takes longer than default startup timeout:**
  - Replaying a large chain state on restart can take long; raise `runtime.startup_deadline_ms` when starting against a large synced chain. Basecamp's own start waits for its window alone.

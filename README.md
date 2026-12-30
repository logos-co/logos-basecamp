# Logos Basecamp

Logos Basecamp is the desktop application shell for the Logos modular platform (`logos-core-nim`, `logosd-nim`, and `logos-qt-host`). Every shell screen, application view, application backend, companion service, and protocol node runs as a Logos Core module governed by `logosd`'s Runtime Control, Module Loader, and Capability Authority.

For the full architecture — process topology, **Form A** vs. **Form B**, how **"UI as a module"** (`qt-host.presentation.2`) is materialized, and how **`Backend <-> View Module (QmlAdapter / Logos.View 1.0) <-> QML`** communicate — see [**`ARCHITECTURE.md`**](ARCHITECTURE.md).

---

## Presentation Modes & Platforms

| Platform | Default Form | Outputs |
|---|---|---|
| **Linux (Wayland multi-process, default)** | **Form A** — each app view runs in a separate Landlock + seccomp `lcn-qt-view-host` process | `.#app` (default), `.#bin-bundle-dir`, `.#bin-appimage` |
| **Linux (non-Wayland, opt-in)** | **Form B** — `basecamp_shell` + admitted views share one `lcn-qt-host --group ui` process (zero Wayland; backends stay sandboxed) | `.#app-form-b`, `.#bin-bundle-dir-form-b`, `.#bin-appimage-form-b` |
| **macOS (Apple Silicon, macOS 14.4+)** | **Form B** — shared `lcn-qt-host --group ui` process, sandboxed backends | `.#app`, `.#bin-bundle-dir`, `.#bin-macos-app` |
| **Windows (`x86_64-windows`, UCRT)** | **Form B** — shared `lcn-qt-host.exe --group ui` process, `process`-placed backends | `.#packages.x86_64-windows.bin-bundle-dir`, `.#packages.x86_64-windows.bin-installer` |

**On Windows, Logos Basecamp cannot limit an app.** The program of an installed app can do everything that you can do on the computer. The install dialog says so. An app can be installed there only if its package has a Windows variant (`windows-x86_64`). Only the App Manager and the Package Manager, which are built in, have one so far.

Basecamp builds against `logos-qt-host`'s pinned Qt **6.12.1** (`LcnQt::guard_widgets`, `Logos::DesignSystem`, and `Logos.ViewKit`).

---

## Quick Start (Nix)

> **Optional binary cache:** Pass `--accept-flake-config` (or trust `https://cache.nix.logos.co/public` with key `public:zaDAOkd+E3cQyFm9J7qejQYd9HoLJc1SJvnk68hNWeI=`) to avoid compiling Qt 6 and LLVM from source. In `zsh`, quote flake targets containing `#` (e.g., `'.#app'`).

### Local Development Builds

```bash
# Default build (Linux Form A / macOS Form B)
nix run .
# or:
nix build '.#app' && ./result/bin/LogosBasecamp

# Linux non-Wayland Form B (single-process UI matching macOS, zero Wayland)
nix run '.#app-form-b'
# or:
nix build '.#app-form-b' && ./result/bin/LogosBasecamp

# Mock-backend build (UI preview against fixture data without logosd)
nix run '.#app-mock'
```

### Portable & Distributable Bundles

Portable bundles carry their own runtime libraries with no `/nix/store` references at runtime:

```bash
# macOS .app bundle (aarch64-darwin, macOS 14.4+)
nix build '.#bin-macos-app'
open ./result/LogosBasecamp.app

# Linux Wayland Form A (default)
nix build '.#bin-bundle-dir'      # self-contained directory bundle
nix build '.#bin-appimage'        # single-file AppImage (./result/*.AppImage)

# Linux non-Wayland Form B (zero Wayland)
nix build '.#bin-bundle-dir-form-b'
nix build '.#bin-appimage-form-b'

# Windows x86_64 UCRT cross-build (from x86_64-linux)
nix build '.#packages.x86_64-windows.bin-bundle-dir'
nix build '.#packages.x86_64-windows.bin-installer'
```

### Linux Host Library Requirements

Portable Linux bundles link only against the closed host-library set verified by `host-sonames-gate` (Ubuntu 26.04 / glibc 2.43 floor):

- **Linux Form A** ([`nix/host-libraries.txt`](nix/host-libraries.txt)): `libc6`, `libstdc++6`, `libgcc-s1`, `libegl1`, `libglx0`, `libopengl0`, `libdrm2`, `libgbm1`, `libvulkan1`, `libfontconfig1`, `libfreetype6`, `libfribidi0`, `libharfbuzz0b`, `libx11-6`, `libx11-xcb1`, `libxcb1`, `libwayland-client0`, plus runtime packages `fontconfig-config`, `fonts-dejavu-core`, `ca-certificates`, `fuse3` (for AppImage).
- **Linux Form B** ([`nix/host-libraries-form-b.txt`](nix/host-libraries-form-b.txt)): Identical to Form A **without** `libwayland-client0` (zero Wayland libraries required or carried).

---

## Apps

Basecamp comes with **2 built-in apps**, in `share/logos-basecamp/builtins/` (verified via `liblcn_stubcheck` at startup):

| App | Package | Modules (`backend` + `view`) |
|---|---|---|
| **Package Manager** | `logos-package-manager-ui` | `package_manager_ui_backend` + `package_manager_ui_view` |
| **App Manager** | `logos-app-manager-ui` | `app_manager_ui_backend` + `app_manager_ui_view` |

Every other app is installed from a catalogue. Six are in the **offline catalogue**, a folder of its own beside Basecamp (G1479):

| App | Package | Modules (`backend` + `view`) |
|---|---|---|
| **Logos Storage (Vault)** | `logos-storage-ui` | `storage_ui_backend` + `storage_ui_view` |
| **Logos Delivery Demo** | `logos-delivery-demo` | `delivery_demo_backend` + `delivery_demo_view` |
| **Logos Blockchain** | `logos-blockchain-ui` | `blockchain_ui_backend` + `blockchain_ui_view` |
| **OpenMetrics** | `openmetrics-ui` | `openmetrics_ui_backend` + `openmetrics_ui_view` |
| **Logos Chat** | `logos-chat-ui` | `chat_ui_backend` + `chat_ui_view` |
| **LEZ App (Wallet & Explorer)** | `logos-lez-wallet-ui` | `lez_wallet_ui_backend` + `lez_wallet_ui_view` |

```bash
# For this system, signed with the test key that everybody has: for tests only
nix build '.#test-catalogue'

# For several systems: the unsigned apps are built on each one from the same commit, then joined and signed on one machine
nix build '.#catalogue-stages' -o stages-linux
nix run '.#make-catalogue' -- --list stages-linux/      # the commit and a digest for each app: compare the whole list with another build's
nix run '.#make-catalogue' -- --out ./catalogue --pub KEY.pub --key KEY stages-linux/ stages-macos/
```

In Basecamp: **Settings > Package Repositories > Add an offline catalogue**, then choose the folder. Basecamp checks every package, shows the
publisher's fingerprint and the names of the apps, and asks once. After that the apps are in the App Manager, to install one by one.
"Remove the catalogue" takes them off the list again; what you installed stays. [TESTING.md](TESTING.md) has the way by `logosctl`, which
[`scripts/run-full-stack.sh`](scripts/run-full-stack.sh) goes.

---

## Node Connection Modes & CLI Options

`LogosBasecamp` is a lightweight zero-Qt launcher (`launcher/main.cpp`) that prepares or attaches to `logosd`, waits for `basecamp_shell.wait_window`, delivers any `basecamp://` deep link over stdin (`url=@-`), and exits.
A start that fails, or that a person ends with Ctrl+C, stops the `logosd` that it began, and never one that ran before. The launcher of an AppImage stays while its session runs, so that Ctrl+C in its terminal stops the session; a closed terminal ends the launcher alone.

- **Managed mode (default):** Basecamp owns a local `logosd` session, writes `daemon-config.cbor` and `trust.cbor`, starts `basecamp_shell`, and shuts `logosd` down cleanly when you quit. After an update of Basecamp the next start renews the session's configuration: a built-in part that changed goes on under a new instance name (`intents`, then `intents_g2`) with its stored state, and the window and `logs/launcher.log` say so. When another version is started while Basecamp runs, the running window says so: quit it to use the other one.
- **External Local mode (`--session-dir <dir>`):** Attaches to an already-running local `logosd` (for example a live `lcn-node` session); quitting Basecamp stops only the UI and leaves `logosd` running.
- **Remote mode (`--node-mode remote`):** Connects over mTLS (`logos_remote`); local-only operations such as `consent_prompt` are refused fail-closed.

```text
Usage: LogosBasecamp [options] [basecamp://...]
Options:
  --session-dir <dir>         logosd session directory
  --user-dir <dir>            Basecamp user data directory
  --node-mode, --mode <managed|external|remote>
  --remote-endpoint <addr>    Remote node endpoint (remote mode)
  --remote-node-name <name>   Remote node name (remote mode)
  --remote-runtime-id <id>    Remote runtime UUID (remote mode)
  --development-trust, --dev-trust  Initialize trust.cbor with development=true
  --uri <basecamp://...>      Deliver a basecamp:// link
  --new-instance              Start an isolated instance session
  --intents-attention <mode>  bundled | interactive | immediate
  --width <px>                Initial shell window width
  --height <px>               Initial shell window height
  --timeout-ms <ms>           How long a start waits while nothing gets on (default 180000)
  --no-wait-window            Skip wait_window RPC after daemon ready
  --start-fresh <module>      Give up the former state of this built-in part, when an update cannot find it
  --config-only               Write daemon-config.cbor & trust.cbor and exit 0
  --help, -h                  Show this help
```

> **Development trust:** `--development-trust` enables development trust anchors (`logosctl init --development`) for packages signed with development keys; the session is clearly marked `NON-PRODUCTION`.

---

## Hot Reloading Shell QML (`DEV_QML_PATH`)

Set `DEV_QML_PATH=$PWD/src` when launching a local build from a checkout to live-reload shell QML under `src/Basecamp/` without rebuilding (`src/ShellDevQml.{h,cpp}`). Set `LOGOS_QML_HOT_RELOAD=0` to load from `src/` without watching. `DEV_QML_PATH` is never enabled by default because shell QML runs outside the app-view sandbox.

---

## Testing & Verification

```bash
# Run the full Nix check suite for your host platform (64 checks on Linux, 31 on macOS)
nix flake check --no-update-lock-file

# Targeted checks
nix build '.#b1-unit-tests' -L
nix build '.#unit-tests' -L
nix build '.#qml-tests' -L
nix build '.#sandbox-test' -L
nix build '.#symbol-gate' '.#link-gate' '.#shell-single-image-gate' -L

# Linux end-to-end & Form B zero-Wayland gates
nix build '.#b2-e2e-test' -L                 # All 8 Q5 apps, Linux Form A (Wayland)
nix build '.#b2-form-b-e2e-test' -L          # All 8 Q5 apps, Linux Form B (zero Wayland)
nix build '.#no-wayland-gate-form-b' -L      # Zero *wayland* audit + planted negative control
nix build '.#host-sonames-gate-form-b' -L    # Exact 22 host libraries, zero libwayland-client.so.0
nix build '.#direct-static-modules' -L       # direct_static C++20 co-link check

# Windows x86_64 UCRT gates (cross-built on x86_64-linux; run tests/windows/run-basecamp-win-e2e.ps1 on Windows 11)
nix build '.#packages.x86_64-windows.ucrt-gate' '.#packages.x86_64-windows.symbol-gate' '.#packages.x86_64-windows.win-tests' -L
```

### Live QML Inspection (`app-inspector` + `logos-qt-mcp`)

```bash
nix build '.#app-inspector' -o ./result-inspector
nix build '.#logos-qt-mcp' -o ./result-mcp
./result-inspector/bin/LogosBasecamp
```

---

## Documentation

- [**`ARCHITECTURE.md`**](ARCHITECTURE.md) — Full architecture, Form A & Form B, "UI as a module" (`qt-host.presentation.2`), and `Backend <-> View Module <-> QML` communication.
- [**`TESTING.md`**](TESTING.md) — One-command full-stack launcher (`scripts/run-full-stack.sh`), manual build/install steps for all 8 Q5 apps and protocol modules, and automated CI gates.
- [**`docs/running-logos-core-nim.md`**](docs/running-logos-core-nim.md) — Step-by-step build, launch, `lcn-node` integration, Testnet v0.4 peering, and troubleshooting guide.
- [**`docs/presentation-profile.md`**](docs/presentation-profile.md) — Normative `qt-host.presentation.2` platform integration, trusted dialogs, host-group trade-offs, and security limits.
- [**`docs/app-to-app-intents.md`**](docs/app-to-app-intents.md) — Capability-based app-to-app intents and `basecamp://` deep-link rules.
- [**`docs/spec.md`**](docs/spec.md) & [**`docs/project.md`**](docs/project.md) — Functional specification and repository/module layout.
- [**`docs/index.md`**](docs/index.md) — Documentation index.

## Licensing

Dual-licensed under [Apache 2.0](LICENSE-APACHE-v2) and [MIT](LICENSE-MIT).

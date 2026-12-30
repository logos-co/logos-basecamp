# Project Description

This document describes the `logos-basecamp` codebase layout, technology stack, flake dependencies, C++20 / QML
architecture, and automated verification suites. For conceptual architecture, Form A vs. Form B, "UI as a module",
and communication diagrams, see [ARCHITECTURE.md](../ARCHITECTURE.md).

## Repository Structure

```text
logos-basecamp/
├── ARCHITECTURE.md                     # Authoritative architecture guide (Form A/B, Q5, QML<->View<->Backend)
├── README.md                           # Overview, quick-start builds, CLI flags, verification gates
├── CLAUDE.md                           # Developer guide (hot reload, C++ components, testing, QML rules)
├── AGENTS.md                           # Pointer to CLAUDE.md and ARCHITECTURE.md
├── CONTRIBUTING.md                     # Branching, commits, build/test expectations
├── CMakeLists.txt                      # Root CMake entry point
├── flake.nix / flake.lock              # Reproducible Nix builds, bundles, and verification gates
├── contracts/                          # Shell CDDL contracts & generated C++20 bindings
│   ├── basecamp_shell.cddl             # Shell control contract (shutdown, health)
│   ├── basecamp_shell_link.cddl        # Deep-link delivery contract (open_link via stdin)
│   ├── basecamp_shell_config.cddl      # Shell protected configuration contract
│   ├── kept/                           # basecamp_shell_link as it was first: two methods whose shape never changes
│   └── generated/                      # Generated C++20 contract headers (verified by generated-current)
├── launcher/                           # Lightweight LogosBasecamp launcher executable
│   ├── main.cpp                        # CLI parsing, logosd supervision, shell start, link delivery
│   ├── DaemonConfigBuilder.{h,cpp}     # Generates daemon-config.cbor & trust.cbor (host groups, Form A/B, grants)
│   ├── SessionRenewal.{h,cpp}          # What a start makes of a session that exists: names, transfers, the person's settings
│   ├── RenewSession.{h,cpp}            # The same on the session's files, through logosctl, and the way back
│   ├── Progress.{h,cpp}                # Whether the logosd of a session gets on, seen in its files
│   ├── StillStarting.{h,cpp}           # The window of a start that takes long: one for all starts that wait
│   ├── StartupNotice.{h,cpp}           # Shows a message to a person who has no terminal
│   ├── notice/                         # basecamp-notice: that window on Linux
│   ├── LinkDelivery.{h,cpp}            # Sends basecamp:// links via logosctl call (url=@- stdin)
│   └── macos_launcher.{h,mm}           # macOS: links and "Quit" while a start runs, and its window
├── shell/                              # basecamp_shell Logos module (loaded by lcn-qt-host)
│   ├── BasecampShellModule.{h,cpp}     # Module entry points, shell contracts, lcn-qt-host callbacks
│   └── ShellRuntimeAdapter.{h,cpp}     # Bridges logosd Runtime Control / Module Loader to MainUIBackend
├── app/                                # Shell backend, view managers, package orchestration & services
│   ├── window.{h,cpp}                  # Main window hosting main_ui plugin and trusted dialogs (app/main.cpp is the standalone .#app-mock entry point)
│   ├── MainUIBackend.{h,cpp}           # QML-facing facade (navigation, models, intents, packages, apps)
│   ├── ShellHostAdapter.{h,cpp}        # IShellHost implementation over MainUIBackend
│   ├── CoreModuleManager.{h,cpp}       # Module start/stop/refresh/stats via ICoreRuntime / logosd
│   ├── UIPluginManager.{h,cpp}         # App lifecycle, view-to-backend mapping, unload cascades
│   ├── PackageCoordinator.{h,cpp}      # Confirmation dialogs, trust checks, catalog & keyring coordination
│   ├── ConfirmationQueue.{h,cpp}       # Serializes package mutations and ticketed follow-ups
│   ├── IntentRegistry.{h,cpp}          # Capability registry & shell intent declarations
│   ├── IntentBroker.{h,cpp}            # Policy & state machine for intent resolution/dispatch
│   ├── ShellIntents.{h,cpp}            # Shell-provided intents & kWebReachableIntents allowlist
│   ├── BasecampEmbedder.h              # Embedder identifiers passed to LcnQt::guard
│   ├── interfaces/                     # IShellHost, IShellView, ICoreRuntime, DefaultApps.h
│   ├── lcn/                            # logos-core-nim / logosd integration
│   │   ├── DaemonCtlClient.{h,cpp}     # Typed logosctl control-plane client
│   │   ├── LcnCallClient.{h,cpp}       # Typed logosctl call client (stdin payloads)
│   │   ├── LcnCoreRuntime.{h,cpp}      # ICoreRuntime backed by logosd
│   │   ├── ConsentPromptService.{h,cpp}# consent_prompt provider (queuing, S2 foreground, cooldown, zeroing)
│   │   ├── ViewPackageVerifier.{h,cpp} # Pre-write Q5 .lgx stub & QML verifier (refuses qt_view.config defaults)
│   │   ├── StoreOrder.{h,cpp}          # Atomic inspect -> approve -> install -> verify -> pin -> D1 -> grant
│   │   ├── UninstallOrder.{h,cpp}      # Ordered instance stop + package removal
│   │   ├── BuiltInGrants.{h,cpp}       # After an update: apps' grants go over to the present built-ins, the former ones go
│   │   ├── GrantBuilder.{h,cpp}        # Runtime capability grant generation (Option A2)
│   │   ├── BuiltInPairs.{h,cpp}        # Bundled Q5 app backend/view pairs
│   │   ├── OfflineCatalogue.{h,cpp}    # Checks a catalogue's folder, adds and removes it (G1479)
│   │   └── ShellClient.{h,cpp}         # Client bindings for shell contracts
│   ├── views/                          # Presentation surface managers & file pickers
│   │   ├── FormAViewManager.{h,cpp}    # Linux Form A Wayland surface manager (FormACompositor integration)
│   │   ├── FormBViewManager.{h,cpp}    # Form B shared "ui" host-group surface manager (lcn_form_b_host_v1)
│   │   ├── FilePick.{h,cpp}            # Window-modal trusted Qt Widgets file open/save dialogs
│   │   ├── ViewHostConfinement.{h,cpp} # Confinement probe helpers
│   │   └── IViewSurfaceHost.h          # Abstract surface embedding interface
│   ├── intents/                        # intents_module presenter
│   │   ├── IntentsModuleHost.{h,cpp}   # Claims intents_module, pulls pending intents, dispatches choosers
│   │   └── IntentsEventFeed.{h,cpp}    # Event-driven + 15 s fallback polling of list_pending_intents
│   ├── links/                          # Deep-link parsing, coordination & OS scheme registration
│   ├── dialogs/                        # Trusted Qt Widgets dialogs (ConsentPromptDialog, SecretInputWidget, WindowRestartDialog, TrustedCatalogue, TrustedInstall/Uninstall/IntentChooser/Approval/Notice dialogs)
│   └── utils/                          # Logging, InstallTrust, PublisherKeyring, HostProfile, PlanBasis
├── src/                                # main_ui Qt plugin (Qt-only, zero Logos runtime symbols)
│   ├── MainShellView.{h,cpp}           # IShellView plugin entry point
│   ├── MainContainer.{h,cpp}           # Sidebar + stacked content + docked WorkspaceArea
│   ├── WorkspaceArea.{h,cpp}           # Docked app workspace and surface embedding
│   ├── ShellDevQml.{h,cpp}             # DEV_QML_PATH hot-reload interceptor for shell QML
│   ├── ShortcutBridge.{h,cpp}          # Window-scoped shortcut forwarding
│   └── Basecamp/                       # Feature-axis QML modules (Sidebar, Settings, Shell, Common, Installer, Icons)
├── mock/                               # Fixture-backed mock runtime (.#app-mock, .#mock-tests)
├── shell-preview/                      # Standalone CMake UI-only preview harness (IShellHost + FixtureBackend)
├── qt-ios/                             # Experimental mobile prototype (out of scope for desktop releases)
├── nix/                                # Nix derivations, bundlers, Windows cross-build, and CI gates
└── tests/                              # C++ unit tests, QML tests, sandbox tests, B1/B2 E2E & Windows E2E
```

## Technology Stack & External Flake Inputs

| Component | Purpose |
|---|---|
| **C++20** | Launcher, `basecamp_shell`, `main_ui`, view managers, and test suites |
| **CMake + Ninja** | Build system invoked through Nix derivations |
| **Qt 6.12.1** (`Widgets`, `Quick`, `Qml`, `QuickWidgets`, `QuickControls2`, plus `WaylandCompositor` in Linux Form A) | Shell UI, trusted Widgets dialogs, QML view engine, Form A compositor |
| **Nix Flakes** | Reproducible builds, cross-compilation (Windows UCRT), portable bundling, and verification gates |

### Core Flake Inputs

| Flake Input | Role |
|---|---|
| **`logos-core-nim`** | Core Logos runtime, Module Loader, Capability Authority, OS confinement (Landlock/seccomp on Linux, Seatbelt on macOS), and `lcn-pkg` |
| **`logosd-nim`** | Persistent node daemon (`logosd`) and control CLI (`logosctl`), host-group supervision, `D1` protected config, `D2` admission, `lcn_call` |
| **`logos-qt-host`** | `lcn-qt-host`, `lcn-qt-view-host` (Linux Form A), `liblcn_qml_adapter`, `liblcn_stubcheck`, `LcnQt::guard` / `LcnQt::guard_widgets`, `LcnQt::embed` / `LcnQt::embed-form-b`, `lcn-view-kit`, and `logos-qml-check` |
| **`logos-sdk-cpp`** | C++20 module SDK (`S1` `RouteSet`, deterministic CBOR, `secure_zero`, `cppGen` code generator) |
| **`logos-ui-contracts`** | Canonical CDDL contracts (`consent_prompt`, `qt_view`, host services) |
| **`basecamp-installer-common`** | Shared trust judgement (`Trust.h`, `Trust.js`), approval verification (`Approval.h`), and installer UI wording |
| **`logos-design-system`** | Centralized `Theme`, `ThemeManager`, and reusable QML controls |
| **`logos-intents-module`** | Core `intents_module` implementing capability intent brokering for backends and modules |
| **`https-fetch-module`** | Sandboxed HTTPS fetcher used by package catalog and download flows |
| **`logos-qt-mcp`** | Optional QML Inspector MCP server and test helper for developer debugging |

### Q5 Apps

Every desktop build has the two managers built in. The other apps are in the offline catalogue, a folder of its own (G1479):

- **Built-in shell-section apps:** `logos-package-manager-ui` (`package_manager_ui`), `logos-app-manager-ui` (`app_manager_ui`)
- **Apps of the offline catalogue:** `logos-storage-ui` (`storage_ui`), `logos-chat-ui` (`chat_ui`), `openmetrics-ui` (`openmetrics_ui`), `logos-blockchain-ui` (`blockchain_ui`), `logos-delivery-demo` (`delivery_demo`), `logos-lez-wallet-ui` (`lez_wallet_ui`)

## Core Components

### 1. Launcher (`launcher/`)

`LogosBasecamp` is a small native executable that never links `basecamp_shell` or `main_ui`:

- Parses CLI flags (`--session-dir`, `--user-dir`, `--node-mode`, `--development-trust`, `--intents-attention`,
  `--remote-endpoint`, `--remote-node-name`, `--remote-runtime-id`, `--config-only`, `--start-fresh`,
  `--width`, `--height`, `--timeout-ms`, and optional `basecamp://` URL).
- Generates `daemon-config.cbor` (and `trust.cbor`) via `DaemonConfigBuilder` (configuring Form A or Form B host
  groups, `disclaim_responsibility` on `"qt-host"` for macOS, `WAYLAND_DISPLAY` / Wayland-only `QT_QPA_PLATFORM`
  stripping on Linux Form B, bundled packages, and explicit grants).
- Starts or attaches to `logosd`, starts `basecamp_shell` (`module start basecamp_shell --instance shell`), delivers
  any `basecamp://` link via `LinkDelivery` (`logosctl call ... url=@-`), and exits once the shell window is ready.

### 2. Shell Module (`shell/` + `app/`)

`libbasecamp_shell.{so,dylib}` / `basecamp_shell.dll` runs inside `lcn-qt-host`:

- **`BasecampShellModule` / `ShellRuntimeAdapter`:** Implements the `basecamp_shell`, `basecamp_shell_link`, and
  `consent_prompt` contracts, binds to `lcn-qt-host`'s C ABI (`lcn_trusted_qt_host_v1` and, in Form B,
  `lcn_form_b_host_v1`), and wires runtime events into `Window` and `MainUIBackend`.
- **`Window` & `MainUIBackend`:** Loads `main_ui` via `IShellView` / `IShellHost` (single-image invariant: `main_ui`
  links zero Logos runtime symbols and zero duplicate copies of `LcnQt::guard_widgets` or `Logos::DesignSystem`).
  `MainUIBackend` owns `CoreModuleManager`, `UIPluginManager`, and `PackageCoordinator` as Qt children (reverse-order
  teardown guarantees `PackageCoordinator` stops emitting before `UIPluginManager` detaches views and
  `CoreModuleManager` closes runtime handles).
  The lists that the pages show (installed apps, apps to install, modules and their load) are read on threads beside the window
  (`logos::lcn::runOffThread`), one reading of each at a time, so that a `logosd` or a Package Manager that says nothing does not
  stop the window. The pages show what was read last, and a `basecamp://app/` link waits for a list from after it came.
- **`FormAViewManager` / `FormBViewManager`:** Manages view surface lifecycles:
  - In **Form A**, embeds Wayland surfaces received by `FormACompositor` over the Runtime-created `"surface"`
    socketpair and enforces `wl_shm` `SIGBUS` handling and trusted-dialog keyboard focus revocation.
  - In **Form B**, queries `getExecutionSummaryPackageAsync` (fail-closed) and `queryUiGroupAsync`, runs `D2`
    `admit-group-member` for an installed view that is no member yet (G1476), shows `WindowRestartDialog` where the running window
    cannot take the app (G1478), has `logosd` restart it (`stop-group` with `start_again`, G1474), and attaches/detaches in-process surfaces synchronously
    (`Qt::DirectConnection`) before releasing `FormBSurfaceHandle`.
- **`ViewPackageVerifier`, `StoreOrder`, `UninstallOrder`:** Validates Q5 `.lgx` packages prior to installation
  (format-1 stub hash, `QmlChecker`, refusal of package defaults for `qt_view.config`) and performs confirmed installs
  and uninstalls through `logosctl` / `lcn_call`, pinning the exact approved manifest root and configuring
  `resource_folder` via protected configuration (`configure-module-install`).
- **`ConsentPromptService`:** Serves `consent_prompt` requests from local backends with bounded queues (1 per caller,
  16 globally), foreground-first S2 queuing, 3-refusal/60 s -> 30 s cooldown, and `secure_zero` secret erasure.
- **`IntentsModuleHost` & `IntentsEventFeed`:** Claims `intents_module`, observes `intent_requested_event` /
  `intent_resolved_event` (with a 15 s fallback poll of `list_pending_intents`), presents choosers and confirmations,
  and handles shell-owned intents.

### 3. Shell UI Plugin (`src/`)

`main_ui` is a pure Qt/QML plugin with zero Logos runtime symbols (enforced by `symbol-gate` and
`shell-single-image-gate`):

- **`MainShellView` / `MainContainer` / `WorkspaceArea`:** Assembles `SidebarPanel.qml`, `ContentViews.qml`, docked
  app surfaces, and `OverlayDialogs.qml`.
- **Feature-axis QML modules (`src/Basecamp/`):** `Sidebar`, `Settings`, `Shell`, `Common`, `Installer` (synced from
  `basecamp-installer-common`), and `Icons`.
- **`ShellDevQml`:** Enables `DEV_QML_PATH=$PWD/src` live hot-reloading of shell QML during UI iteration.

### 4. View Guard & Single-Image Invariant

`lcn-qt-host` holds the sole static copy of `LcnQt::guard_widgets` and `Logos::DesignSystem`, exporting
`lcn_trusted_qt_host_v1` (and `lcn_form_b_host_v1` in Form B). `libbasecamp_shell`, `main_ui`, and `LcnQt::embed`
link `LcnQt::guard_headers` only. The `shell-single-image-gate`, `shell-single-image-gate-bundle`,
`shell-single-image-gate-form-b`, and `shell-single-image-gate-negative` Nix checks verify this invariant across both
dev and portable bundles.

## Verification & Quality Gates

Run the full verification suite for the current platform with `nix flake check`, or run individual derivations:

| Check / Target | What it verifies |
|---|---|
| `unit-tests`, `b1-unit-tests` | C++20 unit tests for shell backend, `DaemonConfigBuilder`, `StoreOrder`, `ConsentPromptService`, `ViewPackageVerifier`, `FormA`/`FormB` managers, `IntentBroker`, `IntentsModuleHost`, `ConfirmationQueue`, `InstallTrust` |
| `qml-tests`, `mock-tests` | Shell QML tests and fixture-backed `ICoreRuntime` tests |
| `sandbox-test`, `evil-app-same` | QML guard regression suite (`tst_qml_sandbox`, `tst_logos_reach`) and byte-exact sync of shared adversarial views with `logos-qt-host` |
| `generated-current` | Checked-in `contracts/generated/` headers match `contracts/*.cddl` |
| `theme-literals`, `installer-revisions` | Zero hardcoded colors/sizes in `src/Basecamp/` and exact alignment with `basecamp-installer-common` (`scripts/sync-installer-common.sh`) |
| `symbol-gate`, `symbol-gate-form-b`, `symbol-gate-negative` | `main_ui` and shell boundaries carry zero forbidden runtime symbols |
| `shell-single-image-gate*` | Single static image of `LcnQt::guard_widgets` and `Logos::DesignSystem` inside `lcn-qt-host` |
| `link-gate`, `link-gate-form-b`, `link-gate-negative` | Shared library linkage audit |
| `qml-debugger-test` | Release bundles ship with Qt's QML debugger/preview disabled |
| `glibc-gate*`, `glibc-repoint-test` (Linux) | Linux portable bundles stay within the Ubuntu 26.04 glibc symbol floor |
| `host-sonames-gate*`, `no-wayland-gate-form-b` (Linux) | Host shared-library closures match `nix/host-libraries.txt` (Form A) and `nix/host-libraries-form-b.txt` (Form B), with zero Wayland libraries or `lcn-qt-view-host` in Form B |
| `offline-catalogue-e2e-test` (Linux) | The settings' "Offline catalogue" on a session of the package: the button, the sheet, an app installed from it, a restart, the way back (G1479) |
| `b1-e2e-test`, `b2-e2e-test`, `b2-form-b-e2e-test` (Linux) | Live end-to-end tests launching `LogosBasecamp`, `logosd`, `basecamp_shell`, and all 8 Q5 apps in Form A and Form B |
| `launcher-end-test`, `launcher-end-form-b-test` (Linux) | How a start ends, by Ctrl+C or by a failure: the `logosd` that it began goes with it, and only that one |
| `launcher-waits-test` (Linux) | How long a start waits: as long as its `logosd` gets on, no longer once that hangs, with one window for all starts; a second start and a link meanwhile |
| `launcher-views-test` (Linux) | A package without the built-in apps' view libraries, as the signed macOS app is: the launcher makes them in the session, each start has them right, and what is said when they cannot be written |
| `direct-static-modules` (Linux) | Multi-module C++20 `direct_static` co-link verification |
| `packages.x86_64-windows.*` | Windows UCRT cross-build (`ucrt-gate`, `symbol-gate`, `symbol-gate-negative`, `bin-bundle-dir`, `bin-installer`, `win-tests`) plus native Windows 11 E2E (`tests/windows/run-basecamp-win-e2e.ps1`; for apps `win-apps-test`) |

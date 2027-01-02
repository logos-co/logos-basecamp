# Logos Basecamp — Product Specification

## Overall Description

Logos Basecamp is the desktop application shell for the Logos modular platform, built on `logos-core-nim`, `logosd`,
and `logos-qt-host` under the `qt-host.presentation.2` presentation profile.

Every runtime component in Basecamp — the shell itself (`basecamp_shell`), every app's UI (`<app>_view`), every app's
backend (`<app>_backend`), and every protocol/system service — is a Logos module managed by `logosd` and executed in
a runtime-controlled Module Host process.

Basecamp is designed to:

- Provide a unified desktop shell (`basecamp_shell`, presenting the `main_ui` Qt plugin) with sidebar navigation,
  docked app workspace, Welcome screen, and Settings / Inspector views
- Host modular apps packaged as multi-module Q5 `.lgx` bundles, where each app pairs a sandboxed Qt-free backend
  module (`<app>_backend`) with a declarative QML view module (`<app>_view`) containing zero Qt6 libraries
- Isolate view surfaces per platform: multi-process sandboxed views over an embedded Wayland compositor on Linux
  Form A (default), or a shared `"ui"` host group that an app joins by its install on macOS, Windows, and opt-in Linux
  Form B (`#app-form-b`)
- Present trusted, window-modal Qt Widgets dialogs for package confirmations, publisher trust, a restart of the
  window (Form B), file pickers/save targets, intent choosers, and backend secret prompts (`consent_prompt`)
- Restrict QML view engines with `LcnQt::guard` as a second line of defense alongside OS process confinement
- Distribute self-contained portable bundles across Linux (AppImage / bundle dir), macOS (`.app` bundle), and Windows
  (UCRT bundle dir / NSIS installer)

For detailed architectural diagrams and exact C/CBOR/QML interfaces, see [ARCHITECTURE.md](../ARCHITECTURE.md).

## Definitions & Acronyms

| Term | Definition |
|---|---|
| **Logos Module** | A contract-typed component packaged in an `.lgx` archive and managed by `logosd` / `logos-core-nim` (discovery, pinning, realization, capability grants, lifecycle). |
| **Protocol / Core Module** | A headless Logos module providing shared platform services (e.g., `storage_module`, `delivery_module`, `blockchain_module`, `chat_module`, `lez_core`, `intents_module`, `https_fetch_module`). |
| **App (Q5 Bundle)** | A multi-module `.lgx` package delivering a user-facing application: an optional Qt-free `<app>_backend` module plus a `<app>_view` module (`view.cbor`, `backend.lcnbd`, `backend.schema.cbor`, QML/SVG assets, and a format-1 native stub). |
| **`basecamp_shell`** | The desktop embedder module hosted inside `lcn-qt-host`. Owns the main window, `main_ui` QML shell chrome, view surface composition (Form A or Form B), trusted dialogs, `consent_prompt`, `intents_module` presentation, and `StoreOrder` execution. |
| **`LogosBasecamp`** | The lightweight launcher binary (`launcher/`). Bootstraps `logosd` (in Managed mode), ensures `basecamp_shell` is running, delivers `basecamp://` links over stdin, and exits once the shell window is up. A start that does not come that far stops the `logosd` it began. |
| **Form A** | Multi-process view presentation (Linux default): `basecamp_shell` runs in `lcn-qt-host` with an embedded Wayland compositor (`FormACompositor`), and every view runs in its own sandboxed `lcn-qt-view-host` process. |
| **Form B** | Shared host-group view presentation (macOS, Windows, and opt-in Linux `#app-form-b`): `basecamp_shell` and operator-trusted views share the `"ui"` host group inside `lcn-qt-host --group ui`. |
| **LGX** | Logos Package Format — a signed archive (`manifest.cbor` + COSE SLH-DSA-SHA2-192s signature + platform variants) carrying one or more Logos modules. |
| **Sidebar** | The left-hand navigation panel showing pinned apps, open apps, and system screens (Welcome, Applications, Package Manager, Settings). |
| **Workspace** | The docked multi-app content area where active app views are embedded and switched. |
| **Portable Build** | A self-contained bundle with relocatable dependencies and audited host library closures (`bin-bundle-dir`, `bin-appimage`, `bin-macos-app`, Windows `bin-installer`). |

## Domain Model

### Uniform Module Model

Basecamp has a single runtime unit: the **Logos module**, supervised by `logosd`:

1. **Shell module (`basecamp_shell`)**: Loaded inside `lcn-qt-host` (`process` placement). Renders the desktop frame
   via the Qt-only `main_ui` plugin, implements `basecamp_shell`, `basecamp_shell_link`, and `consent_prompt`, and
   mediates all user decisions.
2. **Backend modules (`<app>_backend` and protocol modules)**: Qt-free C++20 / Nim / Rust modules executed in
   `logos-module-host` (`sandbox` placement on Linux and macOS; `process` placement on Windows). All inter-module RPC
   and event streams use deterministic CBOR over Runtime-enforced capability grants (`Option A2`).
3. **View modules (`<app>_view`)**: Thin format-1 native stubs plus declarative QML resources verified against
   `qt-host.presentation.2`. At runtime, `lcn_qml_adapter` loads the QML into a guarded `QQmlEngine`, exposes the
   contract-generated `Backend` and `Host` objects (`Logos.View 1.0`), and renders into the shell via Form A or Form B.

### Navigation Model

- **Top / Middle Sidebar (Workspace):** Launchable and open user apps (e.g., Storage, Delivery Demo, Chat, Blockchain,
  OpenMetrics, LEZ Wallet). Clicking an icon launches (or focuses) the app's view and backend; closing removes its
  dock and stops its view instance, and then the other modules of its package (G1547).
- **Built-in App Sections:** Applications (`app_manager_ui`) and Package Manager (`package_manager_ui`) are Q5 apps
  hoisted into dedicated shell sections.
- **Bottom Sidebar (System Views):** Welcome, Applications, Package Manager, and Settings (Repositories, Apps
  Inspector, Module Inspector, Appearance, Trusted Publishers).

### App & Module Lifecycle

1. **Discovery & Verification:** Basecamp reads installed packages and running instances from `logosd` via
   `logosctl` / `DaemonCtlClient`. Before any view `.lgx` is installed, `ViewPackageVerifier` validates its format-1
   stub BLAKE3-256 digest, runs `QmlChecker` on every QML file, and refuses any package declaring a default for
   `qt_view.config`.
2. **Admission & Starting:**
   - Opening an app starts its `<app>_backend` (if not already running) and its `<app>_view` instance via `logosd`.
   - On **Linux Form A**, `logosd` spawns an isolated, Landlock/seccomp-confined `lcn-qt-view-host` and hands both
     `basecamp_shell` and the view host a `"surface"` socketpair.
   - On **Form B** (macOS, Windows, Linux Form B), the approved install admits the view to the `"ui"` host group, and its
     sheet says what an app in the window's program can do. `basecamp_shell` admits an installed view that is no member yet
     when it is opened. The running window takes the app. If it cannot, `basecamp_shell` asks for a restart (`WindowRestartDialog`) and
     relaunches only the `"ui"` host group while `logosd` and backends stay running.
3. **Active Interaction:** QML interacts with `<app>_backend` strictly through `Logos.View 1.0` (`Backend` properties,
   async `ViewCall` methods, `ViewListModel` snapshot+delta lists) and with shell-mediated host services (`Host`
   file picker, save target, image provider). Secrets never enter QML — backends invoke `consent_prompt` directly on
   `basecamp_shell`.
4. **Stopping:** Closing an app tab stops the `<app>_view` instance (detaching its surface synchronously in Form B or
   tearing down its `lcn-qt-view-host` in Form A). Shared protocol modules continue running independently in `logosd`.

## Features & Requirements

### Component & Package Management

- Browse, install, inspect, and uninstall apps and protocol modules via the built-in App Manager (`app_manager_ui`)
  and Package Manager (`package_manager_ui`) apps
- Confirm every package mutation through shell-owned trusted dialogs (`basecamp.confirm_install`,
  `basecamp.confirm_uninstall`, `basecamp.confirm_upgrade`), restricted strictly to the installer slots
- Execute confirmed package mutations in `basecamp_shell` (`StoreOrder`: inspect -> approve -> install -> verify
  commitment -> `set-package-pin` -> `create_module` -> `configure-module-install` -> grant provider access)
- Add and remove the offline catalogue of apps, and see the trusted publisher keys (`PublisherKeyring`), from Settings (G1479)
- Inspect running modules, start/stop instances, and view live resource telemetry in the Module Inspector and Apps
  Inspector

### QML View Guard (`LcnQt::guard`)

Every view engine is configured with `lcn::qt::sandbox::configure()` (`LcnQt::guard` from `logos-qt-host`) as a
second line of defense alongside process confinement:

- **Network:** `DenyAllNAMFactory` denies all direct HTTP/HTTPS and external requests from QML. Apps perform all
  networking through their sandboxed backend modules.
- **Filesystem:** `RestrictedUrlInterceptor` allows only `qrc:` resources and files inside the view's verified
  `resource_folder` and Qt's allowlisted module directories, failing closed on anomalous/unresolvable paths.
- **Qt Modules:** Only `QtQuick`, `QtQml` (with submodules), `QML`, and `Qt.labs.qmlmodels` are allowed. File- and
  OS-exposing modules (`QtCore`, `Qt.labs.folderlistmodel`, `QtQuick.Dialogs`, `QtQuick.LocalStorage`,
  `Qt.labs.settings`, `Qt.labs.platform`) and network/web modules (`QtWebView`, `QtWebEngine`, `QtNetwork`) are
  refused. `refusedModulesInProcess()` asserts before every view load that no refused module is loaded in the host.
- **Native Code:** View directories are kept off the native-plugin search path (`pluginPathList` set to `.`), and
  `QQmlDirParser` rejects any `qmldir` declaring an untrusted native `plugin` (including Unicode-spaced directives and
  symlinked `qmldir` tricks). Before loading any view shared library, `liblcn_stubcheck` verifies the binary matches
  the exact format-1 stub template.
- **Opener, Windows, Drops, Console & Logs:** `Qt.openUrlExternally` always returns `false`; view-created top-level
  windows and native menus are refused (`refuseViewWindows`, `refuseNativeMenus`); drops onto view windows are refused;
  console calls run with safe JS frames (`ViewConsoleFrames`); view log output is tagged (`basecamp.view: "<label>"`)
  and rate/size-bounded (`ViewLog`).
- **Trusted Dialogs:** Window-modal Qt Widgets dialogs using `lcn/qt/TrustedDialog.h` clear half-typed shortcuts on
  activation, claim key events before view shortcuts can match, and inhibit view-window activation (plus Wayland
  keyboard focus revocation in Form A).

**Known boundary note:** QML sandboxing alone is a second line, not an OS boundary (`TextEdit`, `Canvas.save`, and
`grabToImage` bypass URL interception). On Linux Form A, the Landlock/seccomp `lcn-qt-view-host` process is the OS
boundary; on Form B platforms (macOS, Windows, Linux Form B), operator trust into `"ui"` is required before any
third-party view opens (see [Presentation profile](presentation-profile.md) §5 and §8).

### Backend Secret Prompts (`consent_prompt`)

- Backends request secrets from the user over the `consent_prompt` contract implemented by `basecamp_shell`.
- `ConsentPromptService` enforces bounded queues (1 pending per caller, 16 globally), foreground-first presentation
  (background callers surface a sidebar badge until focused), and per-caller refusal cooldowns (3 refusals in 60 s ->
  30 s cooldown).
- Secrets are captured in an undo-free `SecretInputWidget`, returned directly to the requesting backend in a marked
  sensitive response, and erased with `logos::sdk::secure_zero`. Remote nodes cannot trigger local secret prompts.

### App-to-App Intents & Deep Links

- Backends and modules request capabilities via `intents_module`, with `basecamp_shell` acting as the presenter for
  consent choosers, provider activation, shell-provided intents, and auto-return navigation.
- External `basecamp://` links are delivered by `LogosBasecamp` to `basecamp_shell_link.open_link` via stdin (`url=@-`,
  never argv) and routed to Basecamp's web-reachable intents (`ShellIntents::kWebReachableIntents`).
- See [App-to-app intents](app-to-app-intents.md) for the complete protocol, error codes, and invariants.

### Desktop Integration & Distribution

- Managed, External, and Remote node modes (`--node-mode managed|external|remote`)
- Clean Quit routing (`stop-group("ui")` in Form B; graceful shutdown of `basecamp_shell` without triggering crash
  restarts in `logosd`)
- Portable builds across:
  - **Linux (`x86_64`, `aarch64`)**: Form A default (`bin-bundle-dir`, `bin-appimage`) and Form B opt-in
    (`bin-bundle-dir-form-b`, `bin-appimage-form-b`)
  - **macOS (`aarch64-darwin`)**: Form B (`bin-bundle-dir`, `bin-macos-app`)
  - **Windows (`x86_64-windows` cross-built from Linux)**: Form B UCRT (`bin-bundle-dir`, `bin-installer`)

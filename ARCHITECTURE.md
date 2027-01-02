# Logos Basecamp Architecture

Logos Basecamp is a modular Qt 6 desktop shell built directly on `logos-core-nim`, `logosd-nim`, and `logos-qt-host` under the `qt-host.presentation.2` presentation profile. Every component — the shell itself, every application's view, every application's backend, every companion service, and every protocol node — is a Logos Core module governed by `logosd`'s Runtime Control, Module Loader, and Capability Authority.

---

## 1. System Overview & Process Topology

Logos Basecamp separates startup/activation, daemon supervision, shell presentation, app view rendering, and business logic into distinct binaries and OS processes:

```mermaid
flowchart TB
    USER["User / Desktop OS / Browser Link"] -->|"launches or opens basecamp://..."| LAUNCHER["LogosBasecamp Launcher (zero-Qt)"]
    LAUNCHER -->|"writes 0600 daemon-config.cbor, starts logosd, delivers open_link via stdin"| LOGOSD

    subgraph DaemonDomain["Daemon Domain (logosd-nim)"]
        LOGOSD["logosd (Logos Core Runtime, Orchestrator, Capability Authority, Runtime Control)"]
        KEYH["logos_keyholder (isolated runtime key custody)"]
        REMOTE["logos_remote (PQ TLS 1.3 remote transport)"]
        CTL["logosctl (admin socket: logosctl.sock)"]
        CALL["lcn_call (CLI invocation socket: lcn_call.sock)"]
        LOGOSD --- KEYH
        LOGOSD --- REMOTE
        LOGOSD --- CTL
        LOGOSD --- CALL
    end

    subgraph QtHostDomain["Qt Shell Host Process (bin/lcn-qt-host)"]
        QTHOST["lcn-qt-host (single static LcnQt::guard_widgets + Logos::DesignSystem + Logos.ViewKit)"]
        SHELL["libbasecamp_shell (trusted-native module, instance: shell)"]
        MAINUI["plugins/main_ui (Qt-only shell chrome, zero Logos symbols)"]
        EMBED["Embedder Layer: FormAViewManager (Linux Form A) or FormBViewManager (Form B)"]
        QTHOST --- SHELL
        SHELL --- MAINUI
        SHELL --- EMBED
    end

    subgraph FormAViewDomain["Linux Form A View Hosts (1 per open app)"]
        VHOST["bin/lcn-qt-view-host (Landlock + seccomp, NoNewPrivs=1, Seccomp=2, zero Qt6::Widgets)"]
        STUB_A["Format-1 view stub -> liblcn_qml_adapter.so -> QmlAdapter (Logos.View 1.0)"]
        QML_A["App QML (Main.qml + view.cbor + backend.lcnbd)"]
        VHOST --- STUB_A
        STUB_A --- QML_A
    end

    subgraph FormBViewDomain["Form B In-Group Views (macOS, Windows, Linux opt-in)"]
        STUB_B["Format-1 view stub inside lcn-qt-host --group ui -> liblcn_qml_adapter -> QmlAdapter"]
        QML_B["App QML mounted via QQuickWidget (FormBSurfaceRegistry)"]
        STUB_B --- QML_B
    end

    subgraph CompanionHosts["Companion Modules (logos-module-host)"]
        PM["logos_package_manager"]
        LSTORE["lcn_local_store"]
        HFETCH["https_fetch"]
        INTENTS["intents_module"]
    end

    subgraph BackendHosts["UI App Backends (logos-module-host)"]
        UBACK["<app>_backend (Qt-free C++20, sandbox on Linux/macOS, process on Windows)"]
    end

    subgraph ProtocolHosts["Core Protocol Modules (logos-module-host)"]
        PROTO["storage, delivery, blockchain, rln, lez_rln, membership_alloc, membership_allocation, openmetrics, chat, lez_core, lez_indexer"]
    end

    LOGOSD <-->|"Runtime IPC (S1 routes, RC)"| QTHOST
    LOGOSD <-->|"Runtime IPC (S1 routes)"| VHOST
    EMBED <-->|"Form A: C2 surface channel + SCM_RIGHTS Wayland fd"| VHOST
    EMBED <-->|"Form B: lcn_form_b_host_v1 C ABI in-process"| STUB_B
    LOGOSD <--> CompanionHosts
    LOGOSD <--> BackendHosts
    LOGOSD <--> ProtocolHosts
```

### Process Ownership & Supervision Matrix

| Binary / Process | Spawned & Supervised By | Placement / Isolation | Role & IPC |
|---|---|---|---|
| **`LogosBasecamp`** (`bin/LogosBasecamp`) | User, desktop `.desktop` / LaunchServices / or `HKCU` handler | Lightweight zero-Qt launcher; exits once window is ready | Verifies built-in format-1 view stubs (`liblcn_stubcheck`), makes those that the package does not have (the macOS app), writes `daemon-config.cbor` & `trust.cbor` in Managed mode, starts `logosd` / `basecamp_shell`, waits on `wait_window`, delivers `basecamp://` links via stdin (`url=@-`), and exits. |
| **`logosd`** (`bin/logosd`) | Managed mode: `LogosBasecamp`; External mode: external supervisor (`lcn-node`); Remote mode: remote host | `0700` session dir, `0600` config & Unix domain sockets | Owns Runtime Control, Capability Authority, Package Manager orchestration, Module Loader, `logosctl.sock`, and `lcn_call.sock`. |
| **`logos_keyholder`** & **`logos_remote`** | `logosd` | Dedicated child helper processes | Isolated runtime key custody and post-quantum TLS 1.3 (`X25519MLKEM768` + `ML-DSA-65`) remote transport (`--node-mode remote`). |
| **`lcn-qt-host`** (`bin/lcn-qt-host`) | `logosd` Module Loader (`host_programs["qt-host"]`) | `placement: "process"` (solo on Linux Form A; `--group ui` on Form B) | Hosts `libbasecamp_shell` (verified via beside-program `trusted-native.list` + `embedder-module`). Owns the single static image of `LcnQt::guard_widgets`, `Logos::DesignSystem`, and `Logos.ViewKit`. |
| **`lcn-qt-view-host`** (`bin/lcn-qt-view-host`, Linux Form A only) | `logosd` Module Loader (`host_programs["qt-view-host"]`) | `placement: "sandbox"` (Landlock + seccomp, `NoNewPrivs=1`, `Seccomp=2`, zero `Qt6::Widgets`) | Hosts one Q5 `<app>_view` module per process. Renders via `QQuickRenderControl` (`QT_QPA_PLATFORM=offscreen`) over an embedded Wayland `socketpair` fd delivered on the `C2` `"surface"` channel. |
| **`logos-module-host`** (`libexec/logos-core/logos-module-host`) | `logosd` Module Loader (`host_programs["plain"]` / sandbox) | UI backends: `sandbox` on Linux & macOS, `process` on Windows; protocol modules: `process` | Runs Qt-free C++20 / Rust / Nim modules (`<app>_backend`, companion modules, protocol modules) isolated from Qt and from each other. |

### 1.1 Host Programs: `lcn-qt-host` vs. `logos-module-host` (and `lcn-qt-view-host`)

**All host processes — `logos-module-host`, `lcn-qt-host`, and Linux Form A's `lcn-qt-view-host` — are spawned and supervised exclusively by `logosd`'s Module Loader.** Neither `LogosBasecamp` nor `basecamp_shell` spawns module host processes directly.

Each host program provides a distinct execution environment tailored to the kind of Logos module loaded inside it:

| Property | `logos-module-host` | `lcn-qt-host` | `lcn-qt-view-host` *(Linux Form A only)* |
|---|---|---|---|
| **Origin** | `logos-core-nim` (`libexec/logos-core/`) | `logos-qt-host` (`bin/`) | `logos-qt-host` (`bin/`) |
| **Runtime Environment** | **Zero Qt** — plain headless module host | Full Qt 6.12.1 `QApplication`, Qt Widgets, QML, single static `LcnQt::guard_widgets`, `Logos::DesignSystem`, `Logos.ViewKit`, and `liblcn_qml_adapter` | `QGuiApplication`, QML, `LcnQt::guard`, and `liblcn_qml_adapter` (**zero** `Qt6::Widgets`, `QT_QPA_PLATFORM=offscreen`) |
| **Modules Loaded** | Headless native modules: `<app>_backend` (C++20), companion services (`intents_module`, `https_fetch`, `logos_package_manager`), and protocol modules (`chat_module`, `delivery_module`, `storage_module`, `rln_module`, `blockchain_module`, `lez_core`, ...) | `basecamp_shell` (admitted via beside-program `trusted-native.list` + `embedder-module`). On **Form B** (macOS, Windows, Linux `#app-form-b`), also loads all admitted `<app>_view` format-1 stubs in `--group ui`. | A single built-in or third-party `<app>_view` format-1 stub (refuses arbitrary native libraries via `liblcn_stubcheck`). |
| **Modules per Process** | **1 module instance per process** | **Form A:** 1 module (`basecamp_shell`). **Form B:** multiple module instances sharing one process (`--group ui`). | **1 view module instance per process** |
| **Placement & Confinement** | `sandbox` for UI backends on Linux/macOS (`process` on Windows); `process` for protocol modules | `process` (requires desktop display access and trusted Widgets dialogs) | `sandbox` (Landlock + seccomp, empty `env`, no ambient `DISPLAY`/`WAYLAND_DISPLAY`; renders over `C2` `"surface"` channel + `SCM_RIGHTS` Wayland fd) |
| **Host C ABI Surface** | Standard Logos Core `liblcn_member` ABI only | `liblcn_member` ABI **plus** `lcn_trusted_qt_host_v1` (GUI dispatch, trusted dialogs, Form A channel hook) and `lcn_form_b_host_v1` (Form B surface registry & quit hook) | `liblcn_member` ABI + Form A view channel hook (`liblcn_qml_adapter` only) |

#### Who Decides Which Host Launches and What It Loads

Host selection and process spawning are governed by three layers — never chosen by an untrusted app:

1. **Daemon configuration (`launcher/DaemonConfigBuilder.cpp` -> `daemon-config.cbor`):**
   - Registers the allowed host binaries under `runtime.host_programs`: default/`"plain"` (`logos-module-host`), `"qt-host"` (`lcn-qt-host`, with GUI env vars and macOS `disclaim_responsibility: true`), and `"qt-view-host"` on Linux Form A (`lcn-qt-view-host`, with an empty `env` allowlist).
   - Statically assigns `basecamp_shell` (`instance: "shell"`) to `"qt-host"`, defines host group `"ui"` on Form B (`program: "qt-host"`, `bootstrap_member: "shell"`, `allow_solo_fallback: false`), and assigns built-in Q5 views (`package_manager_ui_view`, `app_manager_ui_view`) to `"qt-view-host"` (Linux Form A) or `"ui"` / `"qt-host"` (Form B).
2. **Package install & admission (`app/lcn/StoreOrder.cpp` + `D1` / `D2` over `logosctl.sock`):**
   - `set-package-pin` records split placement per module (`<app>_backend` in `sandbox` on Linux/macOS or `process` on Windows; `<app>_view` in `sandbox` on Linux Form A or `process` on Form B).
   - `D1` `configure-module-install` binds `<app>_view` to `"qt-view-host"` (Linux Form A, with the `C2` `"surface"` channel) or `"qt-host"` (Form B), plus its protected `resource_folder`. On POSIX, backends default to `logos-module-host`; on Windows, `configure-module-install` also explicitly binds backends to `"plain"` (`logos-module-host.exe`).
   - On Form B, the install's last step is `D2` `admit-group-member`: it adds the app's `<app>_view` to host group `"ui"`. The person's yes to the install sheet is the consent for that (`G1476`).
3. **On-demand launch by `logosd`'s Module Loader:**
   - **Boot:** `logosd` starts configured daemon/protocol modules; `LogosBasecamp` issues `logosctl module start basecamp_shell --instance shell`, causing `logosd` to spawn `lcn-qt-host`.
   - **Opening an app:** `basecamp_shell` (`FormASurfaceHost` / `FormBSurfaceHost`) asks `logosd` over `logosctl.sock` to start `<app>_backend` and `<app>_view`:
     - Starting `<app>_backend` spawns a **new `logos-module-host` process** (if not already running) and loads `lib<app>_backend`.
     - Starting `<app>_view` on **Linux Form A** spawns a **new sandboxed `lcn-qt-view-host` process**, wires its `C2` `"surface"` socketpair to `lcn-qt-host`, and loads the format-1 view stub.
     - Starting `<app>_view` on **Form B** does **not** spawn a new process — `logosd` loads the admitted format-1 stub directly into the **already-running `lcn-qt-host --group ui` process**. A new `lcn-qt-host --group ui` process starts only on initial launch, crash recovery of `"ui"`, or a restart of the window, which an app needs only if the running one cannot take it (`G1477`).
   - **Load-time cross-enforcement:** Even if misrouted, a view stub cannot load into `logos-module-host` because `liblcn_qml_adapter` lives solely under `libexec/lcn-qt-host/` (unreachable by `logos-module-host`), and an arbitrary native backend cannot load into `lcn-qt-host` or `lcn-qt-view-host` because `liblcn_stubcheck` rejects any binary that is neither in `trusted-native.list` nor a byte-exact format-1 view stub.

---

## 2. Basecamp Shell as a Logos Module & App View Composition

Basecamp is not a monolithic desktop binary that embeds the Logos runtime. Instead, `LogosBasecamp` is a zero-Qt launcher that starts or attaches to `logosd`, and **Basecamp's own desktop shell is a Logos C++20 module** (`basecamp_shell`, instance `"shell"`) loaded by `logosd`'s Module Loader into `bin/lcn-qt-host`.

### 2.1 How Basecamp's Shell Runs as a Logos Module

Making the shell a standard Logos module aligns its lifecycle, configuration, capabilities, and shutdown with every other module in the node while preserving strict Qt UI invariants:

1. **Module identity & contracts (`shell/BasecampShellModule.{h,cpp}`):**
   - `libbasecamp_shell.{so,dylib}` / `basecamp_shell.dll` subclasses the `logos-sdk-cpp`-generated `logos::module::BasecampShellBase` and implements three contracts (`contracts/`): `basecamp_shell` (`shell_status`), `basecamp_shell_link` (`open_link`, `wait_window`), and `consent_prompt` (`prompt_secret`).
   - Like any module, it receives typed startup configuration (`basecamp_shell_config::Config`: `ctl_socket`, `user_dir`, `session_dir`, `pm_state_dir`, `node_mode`, `intents_attention`) provisioned by `logosd` from `daemon-config.cbor` — it never parses desktop CLI flags itself.
2. **Before-load admission into `lcn-qt-host`:**
   - `lcn-qt-host` hooks `liblcn_member`'s `before_load` callback with `liblcn_stubcheck` (`LCN_SC_TRUSTED_NATIVE`). Only modules listed in beside-program `trusted-native.list` (read once at startup with `O_NONBLOCK` + `fstat` / `FILE_FLAG_OPEN_REPARSE_POINT`) are allowed to load as native code into the Qt host — in Basecamp, that list contains **`basecamp_shell` alone** (plus `embedder-module` naming `basecamp_shell` as the sole authorized embedder).
3. **Single-image host table handshake (`create_basecamp_shell`):**
   - Inside `_MODULE_init`, `create_basecamp_shell` resolves the C ABI function `lcn_trusted_qt_host_v1()` exported by `lcn-qt-host` (and `lcn_form_b_host_v1()` on Form B) and **fails closed** if the host table is absent, wrong version, or missing `run_on_main` / `trust_dialog`.
   - `BasecampShellModule` never executes synchronous Runtime Control calls inside `_MODULE_init` and never blocks the Qt GUI thread. Instead, it posts UI initialization onto `lcn-qt-host`'s Qt main thread via `hostTable->run_on_main`, constructing `ShellWindowController` and `Window` (`app/window.{h,cpp}`).
4. **Strict Qt-only shell chrome boundary (`IShellView` / `IShellHost`):**
   - `Window` loads `plugins/main_ui` via `QPluginLoader`, casts to `IShellView*`, checks `hostAbiVersion() == IShellHost_abi` (`6`), and hands it a `ShellHostAdapter` (`IShellHost*`).
   - Only `QObject* backendObject()`, `QWidget*`, and Qt value types cross `IShellHost` / `IShellObserver`. Because `main_ui` links Qt alone (zero Logos SDK/runtime symbols, enforced by `symbol-gate` and `shell-single-image-gate`), UI chrome stays cleanly separated from runtime authority and never links a second copy of `LcnQt::guard_widgets` or `Logos::DesignSystem`.
5. **Coroutine-to-GUI bridging & Loader-safe Quit:**
   - Incoming Logos RPCs (`open_link`, `other_version_started`, `prompt_secret`, `session_renewed`, `shell_status`, `wait_window`) run as C++20 coroutines on the SDK executor, marshal work onto the Qt GUI thread with `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`, and resume via `logos::sdk::CompletionCell`.
   - `ShellWindowController::eventFilter` intercepts `QEvent::Quit` (Cmd+Q, the Dock, the end of the computer's session), and takes the window's own Quit (Ctrl+Q, the menus) and (in Form B) `FormBEmbedder::quitRequested` the same way. It **never** lets `QApplication::quit()` exit `lcn-qt-host` directly (which `logosd`'s Module Loader would treat as a crash and restart); instead it calls `ShellRuntimeAdapter::requestQuit()`, which stops open views and issues `shutdown_runtime` (Managed mode) or `stop-group("ui")` / `stop_module("shell")` (External/Remote mode).
   - **The window's X is no Quit** (`G1483`): `Window::closeEvent` hides the window and Basecamp goes on. The icon, the Dock (macOS), a `basecamp://` link and another start of Basecamp bring it back. While it is hidden the session's folder holds `window-hidden` (`app/lcn/HiddenWindow.h`), and `logosd`'s next start of the window, after a crash say, leaves it hidden.
   - **Every dialog of the shell opens through `SheetGate`** (`app/dialogs/SheetGate.h`, `G1483`), which keeps it while the window is hidden and has the icon say that an app waits. With no icon an app's question is refused. `tst_sheet_gate` fails for a dialog that opens itself.

### 2.2 How Individual App Views Are Composed Inside the Shell

Individual apps never build or own top-level desktop windows. `basecamp_shell` composes every app's surface into a single `QMainWindow` (`Window`) through a unified `IViewSurfaceHost` + `IShellObserver` pipeline that works identically for both Form A (Wayland multi-process) and Form B (in-group `QQuickWidget`):

```mermaid
flowchart TB
    subgraph QtHost["lcn-qt-host Process"]
        MOD["BasecampShellModule (instance: shell)"] -->|"run_on_main -> GUI thread"| CTRL["ShellWindowController"]
        CTRL --> WIN["Window (QMainWindow)"]
        CTRL --> RTADAPT["ShellRuntimeAdapter + LcnCoreRuntime (logosctl.sock)"]
        CTRL --> VMAN["FormAViewManager (Linux Form A) or FormBViewManager (Form B)"]

        WIN --> BACK["MainUIBackend -> UIPluginManager"]
        WIN --> ADAPTER["ShellHostAdapter (IShellHost)"]
        ADAPTER <-->|"IShellHost / IShellObserver (QWidget* + QObject*)"| MAINUI

        subgraph MAINUI["plugins/main_ui (Qt-only chrome)"]
            CONT["MainContainer"]
            SIDE["SidebarPanel.qml (left nav + active app highlight)"]
            STACK["QStackedWidget (m_contentStack)"]
            WS["Index 0: WorkspaceArea (QMainWindow + QDockWidget tabs)"]
            SET["Index 1: ContentViews.qml (Settings / Inspectors)"]
            SEC["Index 2+: Hoisted Section Pages (package_manager_ui, app_manager_ui)"]
            CONT --- SIDE
            CONT --- STACK
            STACK --- WS
            STACK --- SET
            STACK --- SEC
        end

        HOST["FormASurfaceHost or FormBSurfaceHost (IViewSurfaceHost container QWidget)"]
        BACK -->|"creates per opened app"| HOST
        HOST -->|"starts <app>_backend & <app>_view async"| RTADAPT
        VMAN -->|"viewSurfaceMounted(module, instance, QWidget*)"| HOST
        HOST -->|"onPluginWindowRequested(container, appName, cameByItself)"| CONT
    end

    FORMA["Linux Form A: FormACompositor surface QWidget (Wayland wl_shm over C2 channel)"] -.->|"mounts in container"| VMAN
    FORMB["Form B: FormBSurfaceHandle -> guarded QQuickWidget (lcn_form_b_host_v1)"] -.->|"mounts in container"| VMAN
```

Step-by-step composition lifecycle when the user opens an app:

1. **Container allocation & slot placement (`UIPluginManager` -> `MainContainer`):**
   - Clicking an app icon in `SidebarPanel.qml` (or navigating to the Applications / Package Manager section) calls `IShellHost::loadUiModule(appName)` -> `UIPluginManager`, which constructs a `FormASurfaceHost` (Linux Form A) or `FormBSurfaceHost` (Form B) via the registered `IViewSurfaceHost` factory.
   - That surface host allocates a zero-margin container `QWidget` (`QVBoxLayout`) and notifies `MainContainer::onPluginWindowRequested(container, appName, cameByItself)` via `IShellObserver`:
     - **Hoisted shell-section apps (`package_manager_ui`, `app_manager_ui`, declared in `DefaultApps.h`):** `MainContainer` inserts `container` directly into its dedicated page in `m_contentStack`, replacing the startup loading placeholder (`Loading Package Manager...` / `Loading App Manager...`).
     - **User workspace apps (`chat_ui`, `storage_ui`, `delivery_demo`, `blockchain_ui`, `openmetrics_ui`, `lez_wallet_ui`):** `MainContainer` hands `container` to `WorkspaceArea::addPluginDock`, which wraps it in a `QDockWidget` and tabifies it (`tabifyDockWidget`) in the workspace tab strip (supporting drag-to-detach and side-by-side layouts while keeping the sidebar and tab bar under shell control).
2. **Backend + view start & surface attachment:**
   - **Form A (Linux default):** `FormASurfaceHost` refreshes module state, starts `<app>_backend` and `<app>_view` asynchronously via `ShellRuntimeAdapter`, and waits for `FormAViewManager::viewSurfaceMounted(moduleName, instanceId, QWidget*)`. When `lcn-qt-view-host` connects on the Runtime-delivered `C2` `"surface"` socketpair and finishes `hello`/`welcome` + `SCM_RIGHTS` Wayland handshake, `FormACompositor` produces a compositor-backed surface `QWidget*` keyed strictly by Runtime-authenticated `(moduleName, instanceId)` — never by view-supplied text. `FormASurfaceHost::attachWidget` inserts that widget into `container` and shows it.
   - **Form B (macOS, Windows, Linux `#app-form-b`):** `FormBSurfaceHost` inspects the view's execution summary (`getExecutionSummaryPackageAsync`, fail-closed) and checks `"ui"` host-group admission (`queryUiGroupAsync`). Built-in and admitted views start at once, and another installed view is admitted first, without a question (`G1476`). The running window takes an app that is new to it (`G1477`). Only if an app that has ended could not leave the window's program, the window has to restart: `WindowRestartDialog` asks when. Once `<app>_view` initializes inside `lcn-qt-host --group ui`, `FormBViewManager` acquires an RAII `FormBSurfaceHandle` holding the view's guarded `QQuickWidget*` and emits `viewSurfaceMounted` -> `FormBSurfaceHost::attachWidget` mounts it inside `container`.
3. **Focus, density, shortcuts, crashes & teardown:**
   - `ShellWindowController::updateActiveView` calls `setActiveView` for the view in front, and for no other: the page of the current section, or the workspace's front tab. It runs when a view is mounted or ends, when the tab changes and when the section changes. That view has `Host.active`, and may open a file dialog; a dialog that is still open when the view loses it is closed, and the view hears `CANCELLED`.
   - Switching tabs emits `WorkspaceArea::activeAppChanged`, and so do closing an app, a change of the layout and, with the apps side by side, a click into another one (its window's focus) -> refreshes `ConsentPromptService`'s canonical foreground app ID (rule S2), as a change of the section does: it is the app that is on screen (`logos::appInFront`), the page's of the current section or, in the workspace, the one in its front tab, mounted last or not, and none in the settings. In the workspace only the workspace itself says which app that is (`UIPluginManager::workspaceApp`): the app asked for last (`currentVisibleApp`) may have no tab, as a manager that an intent opened, or an app whose start failed. It also calls `ShortcutBridge::rebindDeferred()`.
   - Changing UI density propagates via `IShellHost::setViewDensity` into `FormAViewManager` (over the `C2` channel) or `FormBViewManager` (in-process `Host.density`).
   - Opening any trusted Widgets dialog triggers `lcn_trusted_qt_host_v1::trust_dialog` (claiming keyboard input, clearing half-typed shortcuts, inhibiting view activation, and revoking Wayland keyboard focus in Form A via `register_trusted_dialog_observer`).
   - Closing a tab emits `WorkspaceArea::pluginClosed` -> stops `<app>_view` asynchronously (`stop_module`). In Form B, `FormBViewManager` fires `viewSurfaceUnmounted` synchronously (`Qt::DirectConnection`, `G1109`) so the widget is detached before `FormBSurfaceHandle::release()` destroys it. If a Form A view misses its 2 s heartbeat, `viewUnresponsive` surfaces a non-blocking "Stop App" banner; if a backend exits unexpectedly, `onAppStopped` overlays a recoverable stopped panel in that tab.

---

## 3. Presentation Forms: Form A vs. Form B

Basecamp implements the `qt-host.presentation.2` profile in two forms. Linux builds support **both** forms as coexisting flake outputs: **Form A** is the default for maximum view isolation, while **Form B** provides a zero-Wayland single-process UI build matching macOS and Windows.

### Platform Comparison Matrix

| Property | Linux Form A (`#app`, default) | Linux Form B (`#app-form-b`) | macOS Form B (`#bin-macos-app`) | Windows Form B (`#packages.x86_64-windows.bin-bundle-dir`) |
|---|---|---|---|---|
| **UI Host Topology** | `lcn-qt-host` (shell) + 1 `lcn-qt-view-host` per open app | Single `lcn-qt-host --group ui` (shell + admitted views) | Single `lcn-qt-host --group ui` (shell + admitted views) | Single `lcn-qt-host.exe --group ui` (shell + admitted views) |
| **View Placement** | `sandbox` (`NoNewPrivs=1`, `Seccomp=2`, Landlock) | `process` (in `"ui"` host group) | `process` (in `"ui"` host group) | `process` (in `"ui"` host group) |
| **UI Backend Placement** | `sandbox` (`NoNewPrivs=1`, `Seccomp=2`) | `sandbox` (`NoNewPrivs=1`, `Seccomp=2`) | `sandbox` | `process` (unsandboxed; `O11` notice shown) |
| **Permissions Profile** | `logos-core-nim.permission-profile.v2` | `logos-core-nim.permission-profile.v2` | `logos-core-nim.permission-profile.v2` | `logos-core-nim.permission-profile.v2` |
| **View Composition** | Embedded Wayland compositor (`FormACompositor`) over `C2` `"surface"` channel + `SCM_RIGHTS` | In-process `QQuickWidget` via `lcn_form_b_host_v1` + `FormBSurfaceRegistry` | In-process `QQuickWidget` via `lcn_form_b_host_v1` + `FormBSurfaceRegistry` | In-process `QQuickWidget` via `lcn_form_b_host_v1` + `FormBSurfaceRegistry` |
| **Wayland Dependency** | `Qt6::WaylandCompositor`, `libwayland-client.so.0` | **None** (0 Wayland files or `DT_NEEDED`; `WAYLAND_DISPLAY` stripped; Wayland-only `QT_QPA_PLATFORM` suppressed) | None | None |
| **macOS `disclaim_responsibility`** | `false` | `false` | `true` (`[G1101]`) | `false` |
| **Third-Party View Admission** | Automatic after package install (`D1` `configure-module-install` sets `"surface"` channel + `display` perm) | By the package install (`D2` `admit-group-member`, `G1476`), into the running window (`G1477`) | As Linux Form B | As Linux Form B |
| **View Crash Blast Radius** | Isolated to that app's `lcn-qt-view-host` | Ends the shared `"ui"` host (shell restarts; `logosd` & backends survive) | Ends the shared `"ui"` host (shell restarts; `logosd` & backends survive) | Ends the shared `"ui"` host (shell restarts; `logosd` & backends survive) |

### 3.1 Form A (Linux Wayland Multi-Process — Default)

In Form A, each app view runs in a dedicated, Widgets-free, sandboxed `lcn-qt-view-host` process that has no ambient display socket (`DISPLAY` and `WAYLAND_DISPLAY` are absent) and no filesystem write access:

1. **Runtime Channel Delivery (`C2` `"surface"` channel):**
   - At install (or in `daemon-config.cbor` for built-in views), `D1` `configure-module-install` attaches a `host_channels` entry `{ name: "surface", target_module: "basecamp_shell", require_display: true }` to `<app>_view`.
   - When `<app>_view` starts, `logosd`'s Runtime creates an `AF_UNIX` `SOCK_STREAM` socket pair and delivers one end to `lcn-qt-host` (`lcn_trusted_qt_host_v1::register_channel_handler` -> `FormAChannelHost`) and the other end to `lcn-qt-view-host` (`FormAViewHost`), along with the Runtime-authenticated `(peer_module, peer_instance_id)`.
2. **Exact-Slice Control Channel Protocol (`FORM-A-CHANNEL.md`):**
   - Framing is a 4-byte big-endian length `1 <= L <= 65536` followed by RFC 8949 §4.2.1 deterministic CBOR.
   - `SCM_RIGHTS` file descriptors travel strictly **Embedder -> View** (at most 1 fd on `welcome`, `pick_ok`, or `save_ok`, attached exclusively at byte offset 0 of the 4-byte length header). Any descriptor sent by a view causes immediate descriptor cleanup and channel teardown.
   - Handshake: the view sends `hello { versions: [2] }` within a 10 s deadline; the embedder creates an anonymous `socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC)`, attaches `sv[0]` to `FormACompositor` (`wl_client_create`), and returns `welcome { version: 2 }` carrying `SCM_RIGHTS(sv[1])`.
   - Runtime frames: `active`, `density`, 2 s `ping`/`pong` liveness watchdog, Powerbox file pick/save (`pick_req`/`pick_ok`/`pick_err`/`pick_close`, `save_req`/`save_ok`/`save_err`/`save_done`/`save_failed`/`save_commit_ok`/`save_commit_err`), and orderly `withdraw`/`withdraw_ack` (500 ms wall-clock deadline before `_MODULE_destroy` tears down QML).
3. **Compositor Confinement:**
   - `FormACompositor` (`LcnQt::embed`) exposes only the seven minimal Wayland globals (`wl_compositor`, `wl_shm`, `xdg_wm_base`, `wl_seat`, `wl_output`, `wl_subcompositor`, and `lcn_view_keyboard_v1`, by which a view hears the keys of its own focus and can send nothing, `G1484`), software rendering with a `wl_shm` `SIGBUS` guard, first toplevel only, no clipboard, no drag-and-drop, and automatic Wayland keyboard focus revocation whenever a shell trusted dialog opens. Right-clicks (`BTN_RIGHT`) forward to `WaylandViewSurface::handlePointerButton`, which opens in-view `Popup.Item` menus (`Logos.ViewKit`).

### 3.2 Form B (Shared `"ui"` Host Group — macOS, Windows, & Linux `#app-form-b`)

In Form B, `basecamp_shell`, built-in views (`package_manager_ui_view`, `app_manager_ui_view`), and the views of installed apps run inside ONE `lcn-qt-host --group` process defined by `host_groups` in `daemon-config.cbor`:

- `name: "ui"`, `placement: "process"`, `program: "qt-host"`, `bootstrap_member: "shell"`, `allow_solo_fallback: false`, `allow_runtime_admission: true` (matching `pm.allowRuntimePins`), `recovery: { mode: "bootstrap-only" }`.
- **C ABI (`lcn_form_b_host_v1`):** Exported exclusively by `lcn-qt-host` (`include/lcn/form_b_host.h`).
  - Inside `_basecamp_shell_init` on the Qt GUI thread, `FormBViewManager` calls `register_embedder(host_ctx, &cbs, user)`. `lcn-qt-host` verifies via `lcn_current_member_host_data()` that the caller is the single authorized trusted-native embedder named by beside-program `embedder-module` (`basecamp_shell`) and fails closed otherwise.
  - When an admitted view initializes in the group, `FormBSurfaceRegistry` constructs its sandboxed `QQuickWidget` and invokes `on_surface_registered`; `FormBViewManager` calls `acquire_surface(surface_id)` to hold the widget and mount it inside `MainShellView`.
  - On view teardown, `FormBSurfaceRegistry` invokes `on_surface_withdraw` **synchronously** on the Qt GUI thread (`G1109`); `FormBSurfaceHost` detaches the widget and calls `release_surface` before returning so no dangling `QQuickWidget` survives `QmlAdapter` destruction.
  - Desktop Quit (`QEvent::Quit`, Cmd+Q, Dock Quit) routes through `on_quit_requested` -> `ShellRuntimeAdapter::requestQuit()` instead of exiting `app.exec()` directly.
- **Admission of installed apps (`StoreOrder` + `FormBSurfaceHost` + `D2`, `G1476`):**
  0. The approved install admits each view module of the package, by its signer and the manifest root of the sheet. It starts nothing. If that fails, the install stays and the first opening does it (step 4).
  1. When the user opens an app, `FormBSurfaceHost` calls `ShellRuntimeAdapter::getExecutionSummaryPackageAsync(viewInst)` (Runtime Control `get_execution_summary`, `[RUN-0994, RUN-0995]`), failing closed on error.
  2. Offline built-ins have no `selection.package` and start immediately inside group `"ui"`.
  3. Package-backed third-party views have `selection.package.{package, version}`. `FormBSurfaceHost` queries `host-groups("ui")` via `DaemonCtlClient`. If `<app>_view` is in `runtime_admissions` with the package's signer, the shell asks for its start.
  4. If not, the shell calls `admit-group-member` on `logosctl.sock` without a question. The answer decides (`shell/SharedWindowOpening.h`): the app is started, and joins the running host (`G1477`). With `restart_required` the running host cannot take it (`G1478`), and the window has to restart.
  5. While another app is just leaving the host, core refuses the start for the moment ("a member of host group ui is stopping"). The shell asks again every half second, for a little longer than an app may take to leave. If the app that leaves cannot, core says that the running host "predates the group's current definition".
  6. Then, and after `restart_required`, `WindowRestartDialog` says that the window has to restart ("Not now" is the default). An app that the restart was for gets an error instead of a second notice. On the yes, the shell leaves the app's name in the session's folder (`open-after-restart.cbor`) and asks `logosd` for `stop-group("ui")` with `start_again` (`G1474`). `logosd` ends the old window's program and starts the shell again, and the new window reads the name once and opens the app.
- **Linux Form B Zero-Wayland Guarantee:** Compiled with `BASECAMP_LINUX_FORM_B=ON` (`-DLOGOS_LINUX_FORM_B=1`) against `logos-qt-host`'s `lcn-qt-embed-form-b` (`-DLCN_EMBED_FORM_A_WAYLAND=OFF`). `DaemonConfigBuilder` and `launcher/main.cpp` omit `WAYLAND_DISPLAY` from `daemonEnvAllow` and `qtHostEnv` and suppress ambient Wayland-only `QT_QPA_PLATFORM` without an `xcb`/`offscreen` fallback. `dirBundlerFormB` strips Wayland QPA/GTK3 libraries before the glibc step, in the same derivation. Enforced at build time by `host-sonames-gate-form-b` (22 host libs, zero `libwayland-client.so.0`) and `no-wayland-gate-form-b` (zero `*wayland*` files + planted negative control).

---

## 4. How "UI as a Module" Is Materialized

Under `qt-host.presentation.2`, a UI app is not a host-loaded Qt plugin or an ad-hoc directory of QML files. It is a signed, multi-module **LGX v1** package declaring two Logos Core modules:

```text
<app>.lgx  (zero Qt6 store paths in closure)
├── manifest.cose  (SLH-DSA-SHA2-192s / Ed25519 signed manifest naming BOTH modules)
└── variants/<platform>/
    ├── lib/
    │   ├── lib<app>_backend.{so,dylib,dll}   # Qt-free C++20 Logos module (provider + consumer)
    │   └── lib<app>_view.view.{so,dylib,dll} # Deterministic format-1 view stub (consumer-only)
    ├── <app>_view/
    │   ├── view.cbor                         # RFC 8949 §4.2.1 qt_view.metadata v1 (entry, title, ?icon)
    │   ├── Main.qml                          # Pure QML entry point (Logos.View 1.0 + Logos.ViewKit)
    │   ├── <other QML / JS / SVG / PNG>      # Checked at build & install time (O_NOFOLLOW)
    │   ├── backend.lcnbd                     # Binary contract descriptor for <app>_backend
    │   └── backend.schema.cbor               # Canonical CBOR schema for <app>_backend
    └── data/
        └── qt_view_config.cddl               # Startup-only config schema (resource_folder; no default_artifact)
```

### 4.1 Deterministic Format-1 View Stubs (`liblcn_viewstub`)

A view module ships **zero user-authored native code**. Its shared library (`lib<app>_view.view.{so,dylib,dll}`) is synthesized deterministically by `lcn-viewstub` (`STUB-FORMAT.md`) from only `(module_name, format=1, platform)`:

- Exports exactly three Logos Core ABI symbols (`SPEC INTERFACE §4.5`):
  - `logos_<C>_MODULE_name` — returns the NUL-terminated module name in `.rodata`.
  - `logos_<C>_MODULE_init` — loads the module name address into the next ABI argument register and tail-jumps to `lcn_qml_adapter_init`.
  - `logos_<C>_MODULE_destroy` — tail-jumps to `lcn_qml_adapter_destroy`.
  - Never exports `_MODULE_apply_configuration` (no live reconfiguration).
- Eagerly imports `liblcn_qml_adapter.{so,dylib}` / `lcn_qml_adapter.dll` by soname only. That adapter lives exclusively in `libexec/lcn-qt-host/` (never beside `logos-module-host` or on global library paths), so a view stub cannot load into a plain module host.
- All timestamps and build metadata are fixed (and on macOS, an embedded ad-hoc `LC_CODE_SIGNATURE` is emitted directly), so its BLAKE3-256 digest is identical across `lcn-view-kit`, `ViewPackageVerifier`, and `liblcn_stubcheck`. Packaging preserves the stub untouched (`dontStrip`, `dontPatchELF`, `dontFixDarwinDylibNames`).

### 4.2 Before-Load Admission (`liblcn_stubcheck` & Single-Image Invariant)

Every Qt host (`lcn-qt-host` and `lcn-qt-view-host`) hooks `liblcn_member`'s `before_load` callback with `lcn_sc_check`:

1. **View stub check (`LCN_SC_STUB`):** Re-synthesizes the expected format-1 stub bytes for `(module_name, platform)` in microseconds and compares its BLAKE3-256 digest against the Loader-verified digest. Any tampered, stripped, or foreign-platform stub is refused before `dlopen` / `LoadLibrary`.
2. **Trusted-native allowlist (`LCN_SC_TRUSTED_NATIVE`):** Reads beside-program `trusted-native.list` (and optional `embedder-module`) once at startup using `O_NONBLOCK` + `fstat` (and `FILE_FLAG_OPEN_REPARSE_POINT` on Windows) — never from `argv`, environment variables, or daemon config. In Basecamp, only `basecamp_shell` appears on `trusted-native.list` (`bin/trusted-native.list` on Linux/Windows; `Contents/Resources/trusted-native.list` on macOS). Any unlisted native module is rejected before any code runs.
3. **Single-Image Invariant:** `lcn-qt-host` statically links the process's **only** copy of `LcnQt::guard_widgets`, `Logos::DesignSystem`, and `Logos.ViewKit`, and exports `lcn_trusted_qt_host_v1` and `lcn_form_b_host_v1`. Neither `libbasecamp_shell` nor `plugins/main_ui` links a second static copy of `LcnQt::guard` or `Logos::DesignSystem` (enforced by `shell-single-image-gate*`, `symbol-gate*`, and `ucrt-gate`). On macOS `.app` builds, sealing follows strict sign-hash-write-sign ordering (`libbasecamp_shell.dylib` signed -> `scripts/write-shell-digest.py` writes `trusted-native.list`, `embedder-module`, and `shell-digest.json` -> outer `.app` signed and verified with `codesign --verify --deep --strict`).

### 4.3 Build, Verification & Installation Pipeline

```mermaid
flowchart LR
    BUILD["Build Time (lcn-view-kit + logos-qml-check)"] -->|"validates QML/resources, emits format-1 stub + view.cbor, merges backend+view manifest"| LGX["Signed Q5 .lgx Archive"]
    LGX -->|"Package Manager inspect + user consent"| VERIFY["Pre-Write ViewPackageVerifier (O_NOFOLLOW / Win32 no-reparse)"]
    VERIFY -->|"checks stub digest (liblcn_stubcheck) + view.cbor + logos-qml-check rules"| STORE["StoreOrder (LcnCoreRuntime)"]
    STORE -->|"1. package install; 2. set-package-pin; 3. create_module; 4. D1 configure-module-install; 5. Option A2 grants"| READY["Admitted Q5 App Ready to Open"]
```

- **Built-in Q5 apps (`package_manager_ui`, `app_manager_ui`):** Staged in `share/logos-basecamp/builtins/<appId>/` with untouched format-1 view stubs verified fail-closed by `LogosBasecamp` via `liblcn_stubcheck` before starting `logosd` (the macOS app has no such file, since nobody can sign it: the launcher makes it in `<session>/built-in-views/<digest>/`), configured in `daemon-config.cbor` with read-only `logos_package_manager` access (4 read methods + 1 event, zero write methods) and `lcn.storage_fetch` (`stat_object`, `read_object`).
- **All other apps (offline catalogue, `nix/catalogue`):** Basecamp's package holds no `.lgx` on Linux and macOS (G1479). Six apps are in a folder of their own: `catalog.cbor`, `objects/<BLAKE3-256>` and `README.txt` with the fingerprint of the publisher's key. Each is one signed package with the variants of all systems: `logos-storage-ui`, `logos-delivery-demo`, `logos-blockchain-ui`, `openmetrics-ui`, `logos-chat-ui`, and `logos-lez-wallet-ui` (LEZ App). `bin/lcn-pkg`, beside `logosctl`, reads and checks such a folder. The Windows package still carries the `.lgx` files of the two managers.
- **LIFO Uninstall (`UninstallOrder`):** On uninstall, Basecamp strictly reverses installation order: `D2` `remove-group-member` (Form B) -> `clear-module-install` -> retire `<app>_view` -> retire `<app>_backend` -> revoke auto-grants & clear package pins -> `package remove`.

---

## 5. Interfaces & Communication: `Backend <-> View Module <-> QML`

UI backends are **Qt-free C++20** modules running in `logos-module-host`. QML views never link C++ backend headers, never see raw sockets or route handles, and never handle secrets directly. Instead, `liblcn_qml_adapter` (`QmlAdapter`) projects the backend's compiled `.lcnbd` contract into the `Logos.View 1.0` QML module inside the Qt host.

### 5.1 Layered Component Architecture

```mermaid
classDiagram
    class AppQML["App QML (Main.qml)"] {
        +import Logos.View 1.0
        +import Logos.ViewKit
        +Backend.ready / Backend.stateProps / Backend.method()
        +Backend.modelName (QAbstractListModel)
        +Host.active / Host.density / Host.pickFile() / Host.saveFile()
    }

    class QmlAdapter["liblcn_qml_adapter (QmlAdapter + ViewContext)"] {
        +lcn_qml_adapter_init(input, out_ctx, module)
        +lcn_qml_adapter_destroy(ctx, module)
        -QQmlEngine (configured by LcnQt::guard)
        -ViewBackend* backend
        -ViewHost* host
    }

    class ViewBackend["ViewBackend (dynamic QMetaObject from Surface)"] {
        +bool ready
        +state properties (from get_view_state + state events)
        +callMethod(m, params) ViewCall*
        +callTransfer(t, fileOrTarget, params) ViewCall*
        +lazy signals (connectNotify)
        +ViewListModel* models
    }

    class ViewCall["ViewCall (async RPC handle)"] {
        +then(onOk, onErr) Promise
        +progress(cb) ViewCall*
        +cancel() void
    }

    class ViewListModel["ViewListModel (QAbstractListModel)"] {
        +int count / int totalCount / bool ready / QString revision
        +get(row) QVariantMap
        -requestSnapshot() (<m>_snapshot)
        -onDelta() (<m>_delta_event)
    }

    class ViewHost["ViewHost (Logos.View 1.0 Host singleton)"] {
        +bool active / QString density
        +pickFile(opts) ViewCall*
        +saveFile(opts) ViewCall*
        +imageSource(dataUrl) QString
        +releaseImage(src) void
    }

    class HostServices["HostServices (virtual)"] {
        +FormAHostServices (C2 surface channel + SCM_RIGHTS)
        +FormBHostServices (lcn_form_b_host_v1 callbacks)
    }

    class RouteSession["RouteSession (logos-sdk-cpp RouteSet)"] {
        +openRouteAsync() off GUI thread
        +call(method, cbor, sensitive)
        +subscribe(event)
        +close() before G1109 withdraw
    }

    class BackendModule["<app>_backend (Qt-free C++20 in logos-module-host)"] {
        +primary contract (<app>_backend.cddl)
        -logos::sdk::RouteSet protocol_routes
        -logos::sdk::RouteSet consent_route
    }

    AppQML --> ViewBackend : Backend singleton
    AppQML --> ViewHost : Host singleton
    QmlAdapter *-- ViewBackend
    QmlAdapter *-- ViewHost
    ViewBackend --> ViewCall : returns
    ViewBackend *-- ViewListModel : exposes as properties
    ViewBackend --> RouteSession : S1 CBOR RPC & events
    ViewListModel --> RouteSession : snapshot + delta events
    ViewHost --> HostServices : pick / save / active / density
    RouteSession ..> BackendModule : S1 route via logosd CA
```

### 5.2 Contract Projection (`Surface.hpp` -> `ViewBackend`)

When `lcn_qml_adapter_init` loads `<view_module>/backend.lcnbd` and `<view_module>/backend.schema.cbor` (opened with `O_NOFOLLOW`), `Surface.hpp` derives a dynamic `QMetaObject` on `ViewBackend` using camelCase projection of snake_case CDDL names:

- **Readiness & State Properties:** `Backend.ready` flips `true` once the async `S1` route opens and initial `get_view_state` hydrates. State fields are exposed as notify-backed QML properties updated automatically from state-change events.
- **Async Methods (`ViewCall`):** Calling any backend method (for example, `Backend.fetch({ cid: "..." })`) encodes the JS object into deterministic RFC 8949 §4.2.1 CBOR, dispatches asynchronously over `RouteSession` (off the Qt GUI thread), and returns a `ViewCall*` supporting `.then(onOk, onErr)`, `.progress(cb)` (scoped progress events), and `.cancel()`.
- **Reactive List Models (`ViewListModel`):** Any `<model>_snapshot` + `<model>_delta_event` pair in `.lcnbd` is exposed as a `QAbstractListModel` property (`Backend.<model>`) with `count`, `totalCount`, `ready`, `revision`, and `get(row)`. Models start lazily on first read, subscribe to `<model>_delta_event` before requesting `<model>_snapshot`, buffer and replay ordered deltas, batch UI updates, and automatically re-snapshot on revision gaps.
- **Signals & Enums:** Backend events appear as Qt signals subscribed lazily via `connectNotify()`; CDDL string-union enums are exposed as frozen JS enum properties.
- **Chunked File Transfers (`ViewFile` / `ViewSaveTarget`):**
  - **Upload:** QML calls `Host.pickFile(opts)` -> user picks a file in the shell's native `QFileDialog` -> shell opens the file `O_RDONLY` (regular file only) and delivers its fd to `HostServices` -> QML receives a `ViewFile` handle (`id`, `name`, `size`, `close()`) and passes it to a backend transfer method (e.g. `Backend.upload(file, opts)`). `ViewBackend` reads up to `1 MiB` chunks (`kMaxChunkBytes`) from `HostServices::readFile` and streams them over `S1` to `<app>_backend`. Neither QML nor the sandboxed backend ever receives the filesystem path.
  - **Download:** QML calls `Host.saveFile(opts)` -> shell opens a save pipe -> QML receives a `ViewSaveTarget` handle and passes it to a backend download method -> `ViewBackend` streams chunks from `<app>_backend` into `HostServices::writeFile` and calls `commitSave(id, totalBytes)` for atomic commit on the shell side.
- **Sensitive Field Hygiene (`[G1035]` & `[O4]`):**
  - Under `O4`, views **never** initiate credential prompts on backend methods: `Surface.hpp` fails closed if any method declares `sensitive_request` without `_as_typed` (or any transfer init declares `sensitive_request`).
  - For legitimately marked in-app fields (`_as_typed`, `_to_show`, `_as_typed_to_show`), `ViewBackend` wipes encoded/decoded CBOR byte buffers and value trees with `logos::sdk::secure_zero` immediately after use.

### 5.3 End-to-End Request, Transfer & Event Sequence

```mermaid
sequenceDiagram
    autonumber
    participant QML as "App QML (Main.qml)"
    participant VB as "ViewBackend + ViewListModel (QmlAdapter)"
    participant RS as "RouteSession (S1 RouteSet)"
    participant RT as "logosd Runtime + CA"
    participant BACK as "<app>_backend (sandboxed C++20)"
    participant PROTO as "Protocol Module (storage / delivery / blockchain / lez_core)"

    QML->>VB: Backend.fetch({ cid: "..." }).progress(onProg).then(onOk, onErr)
    VB->>VB: Validate against backend.lcnbd, encode deterministic CBOR
    VB->>RS: call("fetch", cborBytes)
    RS->>RT: S1 call over Option A2 grant (<app>_view -> <app>_backend)
    RT->>BACK: Invoke fetch() in logos-module-host
    BACK->>RT: RouteSet::open_route(protocol, fresh_request_key with 128-bit nonce)
    RT->>PROTO: Forward authorized protocol call
    PROTO-->>BACK: Progress + result CBOR
    BACK-->>RT: publish_scoped("fetch_progress", ...) + list delta event
    RT-->>RS: Scoped progress + delta event
    RS-->>VB: Post to Qt GUI thread via QtMainExecutor
    VB-->>QML: onProg(payload) and ViewListModel row updates
    BACK-->>RT: Return fetch_response CBOR
    RT-->>RS: Call completion
    RS-->>VB: Decode CBOR to QJSValue and resolve ViewCall
    VB-->>QML: onOk(result)
```

### 5.4 Backend-to-Protocol Communication & `request_key` Hygiene

Backends call protocol modules (`storage`, `delivery`, `blockchain`, `rln`, `lez_rln`, `membership_alloc`, `membership_allocation`, `openmetrics`, `chat`, `lez_core`, `lez_indexer`) via `logos::sdk::RouteSet` (`logos-sdk-cpp`, or `logos_sdk::consumer::RouteSet` in Rust modules):

- Every `establish_route` uses `RouteSet::fresh_request_key()`, mixing a 128-bit per-process random nonce with a monotonic counter (`sdk-req-<32-hex-nonce>-<seq>`) so a restarted backend never collides with a previously closed route in `logosd`'s idempotency table.
- Access is strictly deny-by-default under `logosd`'s Capability Authority (`daemon-config.cbor` policy rules + `Option A2` `grant-provider-access` grants).

### 5.5 QML Confinement (`LcnQt::guard`)

Every view `QQmlEngine` is configured by `lcn::qt::sandbox::configure()` using `include/lcn/qt/qml_imports.hpp` — the single source of truth shared between runtime `LcnQt::guard` and build-time `logos-qml-check`:

- **Imports:** Only `QtQuick`, `QtQml`, `QML`, `Qt.labs.qmlmodels`, `Logos.View 1.0`, `Logos.ViewKit`, and `Logos.Theme`/`Icons`/`Controls`/`Layouts` are permitted. File/network/dialog/storage modules (`QtCore`, `QtQuick.Dialogs`, `QtQuick.LocalStorage`, `Qt.labs.folderlistmodel`, `Qt.labs.settings`, `Qt.labs.platform`, `QtWebEngine`, `QtWebView`, `QtNetwork`) are refused and verified absent via `refusedModulesInProcess()`.
- **Network & URLs:** `DenyAllNAMFactory` blocks all network requests; `RestrictedUrlInterceptor` allows only `qrc:` and vetted local roots (blocking `..`, symlinks, and native `plugin` directives in untrusted `qmldir` files via `QQmlDirParser`).
- **Windows, Menus, Drops, Opener & Console:** `ViewWindows` blocks view-created `Window`/`ApplicationWindow`/`Popup.Window`; native menus are disabled for views (`Qt::AA_DontUseNativeMenuWindows`, `Qt::AA_DontUseNativeMenuBar`); `ViewDrops` blocks drag-and-drop; `Qt.openUrlExternally` returns `false` across all QML engines and worker threads; `ViewConsoleFrames` guards frame-less console calls; `ViewLog` tags and bounds view output separately from shell logs; `ViewShortcuts` + `lcn_trusted_qt_host_v1::trust_dialog` prevent view shortcuts from capturing keys typed into shell modal dialogs.

---

## 6. Shell Contracts, Host-Mediated Secrets (`O4`), Deep Links & Lifecycle

### 6.1 `basecamp_shell` Contracts (`contracts/`)

`libbasecamp_shell` is a Logos C++20 module loaded into `lcn-qt-host` as instance `"shell"`. It implements three contracts:

| Contract | Methods | Granted Consumers | Purpose |
|---|---|---|---|
| **`basecamp_shell`** (primary) | `shell_status() -> { ready, mode }` | Operator / admin only (never `lcn_call` by default) | Reports shell readiness and active node mode (`managed`, `external`, `remote`). |
| **`basecamp_shell_link`** | `open_link({ url }) -> { accepted, ?reason }`, `wait_window({ ?timeout_ms }) -> { ready }`, `other_version_started({ version }) -> { shown }`, `session_renewed({ version, parts, ?left_out }) -> { shown }` | `lcn_call` (sole contract granted to `lcn_call` on `"shell"`) | Cold/warm `basecamp://` deep-link delivery (`url=@-` via stdin) and startup window readiness barrier. The first two never change their shape, since a launcher of another package calls them (`contracts/kept/`). The other two have the window say that another version was started, and what an update renewed. |
| **`consent_prompt`** (`O4`) | `prompt_secret` (`_sensitive`) | Local installed UI backends only (explicit deny on system services; **never** granted to `lcn_call`) | Host-mediated credential prompts (e.g., `delivery_demo_backend.unlock_keystore`, `lez_wallet_ui_backend.open_wallet`). |

### 6.2 Host-Mediated Secret Entry (`O4` `consent_prompt`)

Secrets never enter QML memory and never traverse view channels:

```mermaid
sequenceDiagram
    autonumber
    participant QML as "App QML (Delivery Demo / LEZ App)"
    participant BACK as "UI Backend (sandboxed)"
    participant RT as "logosd Runtime + CA"
    participant SHELL as "basecamp_shell (ConsentPromptService)"
    participant USER as "User (SecretInputWidget Modal)"

    QML->>BACK: Backend.openWallet() / Backend.unlockKeystore()
    BACK->>BACK: Check remote_mode ([G327]: refuse immediately if remote)
    BACK->>RT: S1 call consent_prompt.prompt_secret (pinned to instance: shell)
    RT->>SHELL: Deliver authenticated caller (runtime_id, module, instance)
    SHELL->>SHELL: Verify local runtime_id, non-system caller, foreground match (rule S2), cooldown & queue bounds
    SHELL->>USER: Show window-modal Qt Widgets dialog (lcn_trusted_qt_host_v1::trust_dialog + SecretInputWidget)
    USER-->>SHELL: Enter passphrase -> Submit (or Cancel)
    SHELL->>SHELL: Encode sensitive CBOR response, secure_zero widget & scratch buffers, emit non-sensitive audit line
    SHELL-->>RT: Sensitive response (secret bytes or failure code)
    RT-->>BACK: Deliver secret exclusively to calling backend
    BACK->>BACK: Unlock keystore / wallet, secure_zero buffer
    BACK-->>QML: Resolve ViewCall ({ ok: true } — zero secret bytes returned)
```

- **Bounds & Security Rules:** At most **1 pending prompt per caller** and **16 globally**; background callers queue behind a sidebar badge until foregrounded (rule S2, matched via canonical claimed-view app IDs across both Form A and Form B); **3 refusals in 60 s trigger a 30 s cooldown**; `remote_mode` callers fail fast (`remote-refused`, `[G327]`) without invoking `consent_prompt`; audit logs record only `(runtime, module, instance, purpose, dialog_shown)` — never secret bytes or failure details.

### 6.3 Deep-Link Activation (`basecamp://`) & Intents (`intents_module`)

- **Activation:** On macOS, the AppKit launcher (`launcher/macos_launcher.mm`) takes `kAEGetURL` as long as it runs and delivers every link once the window is there; later ones arrive at `lcn-qt-host` via `QEvent::FileOpen`. On Linux and Windows, every link starts `LogosBasecamp`, which delivers the URL to `basecamp_shell.open_link` via `logosctl call` reading from **stdin** (`url=@-`) — never in `argv` / `lpCommandLine`. Local socket connections verify peer identity (`SO_PEERCRED` / `LOCAL_PEERCRED` on POSIX; `SIO_AF_UNIX_GETPEERPID` + `OpenProcessToken` + `EqualSid` + liveness re-check on Windows).
- **Routing:** `basecamp://app/<name>` opens an admitted installed app through `MainUIBackend::beginAppLaunch`; `basecamp://intent/<name>?p=<base64url JSON>` submits under untrusted requester `"logos_link"`, honoring `"web": true` opt-in.
- **Intents:** `basecamp_shell` connects to `intents_module` (`instance: "intents"`) over `"shell"`'s `S1` `RouteSet` (`IntentsModuleHost`), presenting chooser dialogs (`IntentChooserQueue`) and handling package confirmation intents (`basecamp.confirm_install`, `basecamp.confirm_upgrade`, `basecamp.confirm_uninstall`) restricted to the built-in installer backends (`package_manager_ui_backend`, `app_manager_ui_backend`) through `ConfirmationQueue` and `StoreOrder`.

### 6.4 Node Modes & Orderly Quit

- **Managed mode (default):** `LogosBasecamp` initializes a session directory (`~/.local/state/logos-basecamp/session` on Linux/macOS, shortened automatically when near `SUN_LEN`; `%LOCALAPPDATA%\lcn-bc\s` on Windows), generates `daemon-config.cbor`, starts `logosd` and `"shell"`, and exits once `wait_window` returns. On Quit, `ShellRuntimeAdapter::requestQuit()` stops all open non-bootstrap views and calls `shutdown_runtime` directly on `logosctl.sock` so `logosd` and all module hosts terminate with zero orphans.
  - **Each start under which no `logosd` runs renews the configuration** (`launcher/SessionRenewal.cpp`, `launcher/RenewSession.cpp`). The package's part is built anew and what the person set stays. `logosd` refuses other bytes or another declaration under an instance name that it knows, so a built-in that changed gets a new name (`shell_g2`), and a `state_transfers` entry moves its state there. `logosd` records a move and then renames the directory. If it ends in between, its next start renames it before anything else, so the launcher counts the state as moved. A state that is under none of its names stops the start: no part begins without one unless the person says so (`--start-fresh`). Everything in Basecamp goes on to know it by its first name (`app/interfaces/InstanceNames.h`).
  - `basecamp-mark.cbor` lies beside `daemon-config.cbor` and holds what was set last, all names, and the configuration before, until a `logosd` answered with the new one. With it, a start takes up an update that ended in the middle, and puts the former configuration back when `logosd` does not start with the new one.
  - `launcher/SessionRenewal.h` has a number, `kStoredForms`. Raise it when a built-in's stored state, the Runtime's store or `logosd`'s configuration takes a form that the packages before cannot read: they then leave the session alone and say so.
  - **After an update the shell carries the apps' grants over** (`app/lcn/BuiltInGrants.cpp`), at every start, since a grant names the provider record of one instance. It reads the grants that `lcn_call` issued, revoked ones too: the newest instance that ever had one for an app decides, so what a person revoked stays revoked, and no app gets what it did not have. An app that was made for a contract that this package does not have keeps its former grant, which Settings still lists, and the window names the app. Then the shell retires the former instances that `basecamp_shell.config` names, and no other: an instance of the same module that a person made stays. A former `shell` or `intents` stays as long as its provider records are not in that list, since the next update needs them.
  - **A session that runs is attached to, also when another package began it,** and nothing is written. The launcher calls the running shell by the name and the link contract in the session's mark. When that session is just ending, it waits for the end and goes on as with one that does not run.
  - **A start that stops says why in a window** (`launcher/StartupNotice.cpp`), unless it was given a terminal: the system's own on macOS and Windows, on Linux `bin/basecamp-notice` (`launcher/notice/`), since the launcher has no Qt.
  - **A start waits as long as `logosd` gets on** (`launcher/Progress.cpp`): that takes minutes after an update on a slow disk, and its Runtime answers nobody while it writes. The launcher looks at the files in the session's folder and in `state/store`, asking nobody: `logosd` replaces one at each of its steps, and none while it is at rest. After 180 s without a step (`--timeout-ms`) it takes `logosd` for hanging, ends it and says so; `logosd`'s own longest limit for a step is 120 s. A `logosd` that has ended, a shell in state `error` and a refusal end a start at once.
  - **After 10 s a window says that Basecamp is still starting** (`launcher/StillStarting.cpp`), with "Quit"; in a terminal it is a line. Starts that wait at the same time have one window, by a lock on `basecamp-starting-<of the session's path>.lock` in the person's folder, and that file grows with each "Quit", which ends them all. A start that finds a `logosd` still starting waits in the same way, and delivers its link afterwards. On macOS the start runs beside the main thread, which alone can take links and show a window.
  - **A start while Basecamp runs already** brings its window back, hidden or in the taskbar alone: the launcher sends the shell the plain link `basecamp://`, which does nothing else (`G1483`).
  - **On Windows the launcher puts Basecamp's window in front** once it is there, at such a start too (`launcher/InFront.cpp`, `G1482`). Windows allows that only to the program that the person's last click or key led to. If they have gone on in another window meanwhile, that one stays in front.
  - **`logosd` may answer the window late:** its Runtime answers nobody while it writes its state to the disk. The window waits 3 s for the first answer, then opens and asks on beside it (`LcnCoreRuntime::askAgain`). Until the answer is there it asks nothing else, so that it never stands still, and says that it does not know yet which apps are installed. The late answer does what an early one does (`BasecampShellModule::onLateAnswer`), and a link that came meanwhile opens its app then.
- **External Local mode (`--session-dir`):** Attaches to an externally supervised `logosd` (for example `lcn-node`). On Quit, stops open views and calls `stop-group("ui")` (Form B) or `stop_module("basecamp_shell", "shell")` (Form A), leaving `logosd` and background protocol nodes running.
- **Remote mode (`--node-mode remote`):** Connects over post-quantum TLS 1.3 (`X25519MLKEM768` + `ML-DSA-65`) via `logos_remote`. Local-only operations (`consent_prompt`, local-only policy classes) are refused fail-closed.

---

## 7. Worked Example: Running Basecamp with Chat UI, Chat Module & Delivery

To see how every layer fits together in a real session, consider a user running Basecamp connected to a Logos node with **Logos Chat** (`logos-chat-ui` Q5 app + `chat_module`) sending an encrypted message over **Logos Delivery** (`delivery_module`) with RLN rate-limiting (`rln_module` + `lez_rln_module`).

### 7.1 Process & Dependency Topology

```mermaid
flowchart TB
    LOGOSD["Process: logosd (Runtime Control, Capability Authority, Module Loader, S1 Router)"]

    subgraph ShellProc["Process: bin/lcn-qt-host (placement: process)"]
        SHELL["basecamp_shell (instance: shell) + plugins/main_ui (WorkspaceArea dock tab)"]
        CHAT_VIEW_B["Form B only: chat_ui_view in --group ui (QQuickWidget via lcn_form_b_host_v1)"]
        SHELL --- CHAT_VIEW_B
    end

    subgraph ViewProcA["Process: bin/lcn-qt-view-host (Linux Form A only, placement: sandbox)"]
        CHAT_VIEW_A["chat_ui_view (format-1 stub -> liblcn_qml_adapter -> ChatStore.qml, zero network/FS write)"]
    end

    subgraph ChatBackendProc["Process: logos-module-host (placement: sandbox on Linux/macOS, process on Windows)"]
        CHAT_BACK["chat_ui_backend (Qt-free C++20: ChatUiEngine + LogosChatClient, zero network)"]
    end

    subgraph ChatModProc["Process: logos-module-host (placement: process)"]
        CHAT_MOD["chat_module (Rust libchat / MLS + encrypted local chat.db)"]
    end

    subgraph DeliveryProc["Process: logos-module-host (placement: process)"]
        DELIVERY["delivery_module (Nim logos-delivery: libp2p / Waku relay, lightpush, filter, store)"]
    end

    subgraph RlnProc["Process: logos-module-host (placement: process)"]
        RLN["rln_module (Rust logos-rln-module: RLN keystore, generate_proof, validate_proof)"]
    end

    subgraph LezRlnProc["Process: logos-module-host (placement: process)"]
        LEZ_RLN["lez_rln_module (Rust: on-chain RLN membership Merkle tree / registry reads)"]
    end

    subgraph AllocProc["Process: logos-module-host (placement: process, optional onboarding)"]
        ALLOC["membership_allocation_client_module (testnet RLN membership allocation)"]
    end

    NET_P2P["P2P Network: Logos Delivery / Waku Relay, Lightpush & Store Peers"]
    NET_RPC["LEZ RLN RPC / On-Chain Registry"]

    LOGOSD <-->|"supervises & routes S1 calls"| ShellProc
    LOGOSD <-->|"supervises & routes S1 calls"| ViewProcA
    LOGOSD <-->|"supervises & routes S1 calls"| ChatBackendProc
    LOGOSD <-->|"supervises & routes S1 calls"| ChatModProc
    LOGOSD <-->|"supervises & routes S1 calls"| DeliveryProc
    LOGOSD <-->|"supervises & routes S1 calls"| RlnProc
    LOGOSD <-->|"supervises & routes S1 calls"| LezRlnProc
    LOGOSD <-->|"supervises & routes S1 calls"| AllocProc

    SHELL <-->|"Form A: C2 surface channel + SCM_RIGHTS Wayland fd"| CHAT_VIEW_A
    CHAT_VIEW_A -->|"S1 grant: chat_ui_view -> chat_ui_backend"| CHAT_BACK
    CHAT_VIEW_B -->|"S1 grant: chat_ui_view -> chat_ui_backend"| CHAT_BACK
    CHAT_BACK -->|"S1 grant: chat_ui_backend -> chat_module"| CHAT_MOD
    CHAT_MOD -->|"S1 grant: chat_module -> delivery_module"| DELIVERY
    DELIVERY -->|"startup prereq & S1 grant: delivery_module -> rln_module"| RLN
    RLN -->|"startup prereq & S1 grant: rln_module -> lez_rln_module"| LEZ_RLN
    ALLOC -.->|"provisions membership for"| RLN

    DELIVERY <-->|"libp2p TCP / QUIC"| NET_P2P
    LEZ_RLN <-->|"HTTPS RPC"| NET_RPC
```

### 7.2 What Runs in Each Process

| Process / Binary | Module(s) Inside | Language & Placement | Direct External Authority |
|---|---|---|---|
| `bin/logosd` (+ `logos_keyholder`) | Daemon / Runtime / Capability Authority / Module Loader | Nim (`0700` session dir) | Admin socket (`logosctl.sock`), `lcn_call.sock`, spawns & routes all module hosts |
| `bin/lcn-qt-host` | `basecamp_shell` (`instance: shell`) + `plugins/main_ui` *(plus `chat_ui_view` in Form B `--group ui`)* | C++20 / Qt 6.12.1 (`process`) | Desktop display, trusted Widgets dialogs, `logosctl.sock`; zero direct P2P networking |
| `bin/lcn-qt-view-host` *(Linux Form A)* | `chat_ui_view` (`Main.qml`, `ChatStore.qml`, `DeliveryTicks.qml` + `liblcn_qml_adapter`) | Format-1 stub + QML (`sandbox`: Landlock + seccomp) | **None:** no network, no ambient `DISPLAY`/`WAYLAND_DISPLAY`, no FS writes; talks only over `C2` surface channel and its `S1` route to `chat_ui_backend` |
| `logos-module-host` #1 | `chat_ui_backend` (`ChatUiEngine` + `LogosChatClient`) | Qt-free C++20 (`sandbox` on Linux/macOS; `process` on Windows) | **None:** no Qt, no network, no local DB; holds in-memory view state & list models (`conversations`, `messages`, `members`), authorized only to call `chat_module` |
| `logos-module-host` #2 | `chat_module` (`logos-chat-module`) | Rust (`process`) | Encrypted local SQLite `chat.db` in its assigned state directory; authorized to call `delivery_module` (plus optional contact registry HTTPS if configured) |
| `logos-module-host` #3 | `delivery_module` (`logos-delivery`) | Nim (`process`) | P2P libp2p TCP/QUIC networking (Waku relay, lightpush, filter, store); ordered after and authorized to call `rln_module` |
| `logos-module-host` #4 | `rln_module` (`logos-rln-module`) | Rust (`process`) | Local RLN keystore + ZK proof generation/validation; ordered after and authorized to call `lez_rln_module` |
| `logos-module-host` #5 | `lez_rln_module` (`logos-lez-rln-module`) | Rust (`process`) | On-chain RLN membership Merkle tree / registry RPC reads |

### 7.3 End-to-End Trace: Sending a Chat Message to Delivery

The sequence below follows a single message from the user pressing **Enter** in Chat's composer (`ChatStore.qml`) through MLS encryption, RLN proof generation, libp2p propagation, and back to the delivery tick in Basecamp's UI:

```mermaid
sequenceDiagram
    autonumber
    participant USER as "User (Basecamp Chat Tab)"
    participant QML as "chat_ui_view (ChatStore.qml + ViewBackend)"
    participant CBACK as "chat_ui_backend (ChatUiEngine)"
    participant CMOD as "chat_module (Rust libchat + chat.db)"
    participant DELIV as "delivery_module (Nim libp2p / Waku)"
    participant RLN as "rln_module (+ lez_rln_module)"
    participant P2P as "Delivery / Waku Peers"

    USER->>QML: Type text & press Enter (ComposerDrafts)
    QML->>QML: Backend.sendMessageAsTyped({ conversationId, content })
    Note over QML,CBACK: S1 route (chat_ui_view -> chat_ui_backend); _sensitive request [G1035], CBOR wiped with secure_zero
    QML->>CBACK: chat_ui.send_message_as_typed
    Note over CBACK,CMOD: S1 route (chat_ui_backend -> chat_module); _sensitive request
    CBACK->>CMOD: chat.send_message({ convo_id, content })
    CMOD->>CMOD: Encrypt MLS payload (AddressedEnvelope)
    Note over CMOD,DELIV: S1 route (chat_module -> delivery_module); topic /logos-chat/1/<delivery_address>/proto
    CMOD->>DELIV: delivery.send({ content_topic, payload, correlation: 16B token })
    DELIV-->>CMOD: { request_id } (enqueued in sendService immediately without suspending)
    CMOD->>CMOD: Persist sent record in encrypted chat.db under seq, wipe plaintext buffer
    CMOD-->>CBACK: { seq }
    CMOD-->>CBACK: chat.message_sent_event({ convo_id, seq, timestamp_ms }) (unmarked, no plaintext [G986])
    CBACK-->>QML: { sent: true } (clears composer draft)
    CBACK->>CMOD: chat.get_message({ convo_id, seq }) (_sensitive, caches SensitiveText in memory)
    CMOD-->>CBACK: { message }
    CBACK-->>QML: chat_ui.messages_delta_event (updates Backend.messages ViewListModel)
    QML->>CBACK: Backend.getMessageTextsToShow({ conversationId, seqs: [seq] }) (_sensitive, in-memory only [G1035])
    CBACK-->>QML: { texts: [{ seq, content }] } (rendered in thread, buffers wiped)
    alt RLN enabled on delivery_module (async background send worker)
        DELIV->>RLN: rln.generate_proof({ registry_id, rln_identifier_hex, signal_hex, timestamp })
        Note over RLN: Reads membership Merkle root from lez_rln_module on cold cache
        RLN-->>DELIV: { value: rln_proof_json }
    end
    DELIV->>P2P: Publish Waku envelope + RLN proof (Relay / Lightpush)
    P2P-->>DELIV: Peer propagation / Store confirmation
    DELIV-->>CMOD: delivery.message_propagated_event / delivery.message_sent_event (matched by correlation)
    CMOD->>CMOD: Mark seq delivered in chat.db
    CMOD-->>CBACK: chat.message_delivered_event({ convo_id, seq })
    CBACK-->>QML: chat_ui.messages_delta_event (delivery status updated)
    QML-->>USER: DeliveryTicks.qml updates checkmark (Form A: wl_shm frame -> FormACompositor; Form B: QQuickWidget)
```

Notice the security and isolation properties preserved on every hop:

- **Zero plaintext in events (`[G986]`):** Neither `chat.message_sent_event` nor `chat_ui.messages_delta_event` carries message text or content-derived message IDs. QML receives only sequence numbers in list deltas and fetches display text on demand via marked `get_message_texts_to_show` (`_sensitive`), keeping plaintext in memory only while displayed and wiping CBOR scratch buffers with `secure_zero`.
- **Zero network in UI layers:** `chat_ui_view` and `chat_ui_backend` have no network permissions or sockets; all P2P traffic flows strictly through `delivery_module`, with RLN rate-limit proofs enforced in `rln_module` / `lez_rln_module` via `logosd` Capability Authority grants.
- **Independent fault domains:** If `chat_ui_view` crashes in Linux Form A, only its `lcn-qt-view-host` exits — `basecamp_shell`, `chat_ui_backend`, `chat_module`, `delivery_module`, and the active P2P connection stay alive.

---

## 8. Build-Time & Runtime Verification Gates

Every architectural invariant above is enforced automatically by Nix checks and native test suites:

| Gate / Check | Platforms | Enforces |
|---|---|---|
| `symbol-gate` / `symbol-gate-form-b` (+ `-negative`) | Linux, macOS, Windows | Zero forbidden runtime/SDK symbols in `main_ui`; single-image `LcnQt::guard` & `Logos::DesignSystem` |
| `link-gate` / `link-gate-form-b` (+ `-negative`) | Linux, macOS | No duplicate or forbidden shared library linkage across host & plugin images |
| `shell-single-image-gate*` (+ `-form-b`, `-bundle`, `-negative`) | Linux, macOS | Single `LcnQt::guard_widgets` / `Logos::DesignSystem` image, byte-exact built-in format-1 view stubs (`lcn-viewstub digest`), zero Wayland/Form A symbols in Form B |
| `glibc-gate` / `glibc-gate-form-b` (+ `-negative`, `glibc-repoint-test`) | Linux | Portable bundle glibc/libstdc++ compatibility floor (Ubuntu 26.04 / glibc 2.43) |
| `host-sonames-gate` / `host-sonames-gate-form-b` (+ `-negative`) | Linux | Exact closed set of system shared libraries (`nix/host-libraries.txt` vs `nix/host-libraries-form-b.txt` without `libwayland-client.so.0`) |
| `app-inputs` | All | In what the checks' builds are made from there is neither the whole repository nor a commit of Basecamp; two controls that have them are refused [G1481] |
| `package-gates*` (no check) | All | The gates over the packages, which name their commit where the checks' builds name none [G1481] |
| `no-wayland-gate-form-b` | Linux | Zero `*wayland*` files and zero `lcn-qt-view-host` in `bin-bundle-dir-form-b`, plus planted negative control rejecting Form A `bin-bundle-dir` |
| `ucrt-gate` | Windows (`x86_64-windows`) | 155 PE binaries, zero `msvcrt.dll`, closed-set PE imports, zero Qt in `libexec/logos-core/`, GUI subsystem `0x2`, PE exports & BLAKE3 digest seal, a UTF-8 manifest in every program but the ones it lists. `ucrt-gate-release` has an empty list: a push to a release branch runs it, and the installer of a version with a `VERSION` file is not built without it. It stays red until core's and logosd's programs have theirs |
| `b1-unit-tests` & `unit-tests` & `qml-tests` | Linux, macOS (and `win-tests` on Windows) | Daemon config builder (Form A & Form B), `D2` ctl wire, the request for the window's restart, `WindowRestartDialog`, `SharedWindowOpening`, `ConsentPromptService`, `ViewPackageVerifier`, `StoreOrder`, a `logosd` that answers late (`tst_late_logosd`), a start that waits and its window (`tst_still_starting`), `O11` Windows notice, Win32 SID auth |
| `b1-e2e-test`, `b2-e2e-test`, `b2-form-b-e2e-test` | Linux | Full live end-to-end flows across all 8 Q5 apps in both Form A and Form B, including runtime negative controls, the restart of `"ui"` by `logosd`, `G327`, `O4` `consent_prompt`, and LIFO uninstall |
| `direct-static-modules` | Linux | `-d:lcnDirectStaticOnly` zero-`dlopen`/zero-`execve` co-link of `basecamp_shell_static` + backend + view |
| `tests/windows/run-basecamp-win-e2e.ps1` | Windows 11 | Native Windows 11 unit tests, live Form B `"ui"` group, `P6-C6` stdin-pipe `open_link`, and NSIS silent install/uninstall |

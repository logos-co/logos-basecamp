# Project Description

## Project Structure

```
logos-basecamp/
├── CMakeLists.txt                        # Root CMake configuration
├── README.md                             # Project overview and build instructions
├── CLAUDE.md                             # Developer notes
├── metadata.json                         # Package metadata
├── flake.nix                             # Nix flake configuration
├── flake.lock                            # Nix flake lock file
├── docs/
│   ├── index.md                          # Documentation index
│   ├── spec.md                           # High-level specification
│   └── project.md                        # This document
├── app/                                  # Main application executable (the host)
│   ├── CMakeLists.txt                    # App build configuration
│   ├── main.cpp                          # Entry point
│   ├── window.h/cpp                      # Main window (QMainWindow)
│   ├── interfaces/                       # IShellHost/IShellObserver, IShellView, IComponent
│   ├── utils/                            # Utility classes (paths, file helpers)
│   ├── macos/                            # macOS-specific code (titlebar styling)
│   ├── icons/                            # Application icons
│   ├── MainUIBackend.h/cpp               # Core logic (module state, stats, navigation)
│   ├── ShellHostAdapter.h/cpp            # IShellHost over MainUIBackend
│   ├── CoreModuleManager.h/cpp           # Core-module lifecycle over the SDK facade
│   ├── UIPluginManager.h/cpp             # UI-plugin load/unload, widget ownership
│   ├── PluginLoader.h/cpp                # Per-plugin identities, ui-host spawning
│   ├── PackageCoordinator.h/cpp          # Install/uninstall flows
│   ├── AppsModel.h/cpp                   # App list model
│   ├── ModuleInstanceModel.h/cpp         # Module list model
│   └── BasecampEmbedder.h                # Basecamp's names for the guard library (the ui_qml sandbox
│                                         # is logos-qt-host's LcnQt::guard: network + filesystem + native-plugin)
├── tests/                                # Integration tests
│   ├── ui-tests.mjs                      # Node.js test suite (logos-qt-mcp)
│   ├── host-services-tests.mjs           # Capability trust-root guard (spec)
│   └── host-services-assert.mjs          # ...its assertion, shared with ui-tests
├── src/                                  # The main_ui UI shell plugin
│   ├── CMakeLists.txt                    # Plugin build (Qt only, no logos runtime)
│   ├── MainShellView.h/cpp               # IShellView entry point
│   ├── MainContainer.h/cpp               # UI coordinator (sidebar + content)
│   ├── WorkspaceArea.h/cpp               # Dock-based app workspace
│   ├── Basecamp/                         # QML UI files, by feature
├── nix/                                  # Nix build modules
│   ├── default.nix                       # Common build settings
│   ├── app.nix                           # Application package
│   ├── main-ui.nix                       # main_ui UI shell plugin
│   ├── smoke-test.nix                    # Smoke test derivation
│   ├── integration-test.nix              # UI integration test harness
│   ├── host-services-test.nix            # Host-services grant guard
│   ├── symbol-gate.nix                   # One-runtime gate + its negative control
│   ├── unit-tests.nix                    # C++ unit tests
│   ├── qml-tests.nix                     # QML tests
│   ├── sandbox-test.nix                  # ui_qml sandbox-escape regression test
│   ├── shutdown-test.nix                 # Quit-gesture teardown tests
│   ├── coverage.nix                      # gcovr report over app/ and src/
│   └── build-info.nix                    # Version/build metadata
├── qt-ios/                               # iOS build configuration (experimental)
│   ├── CMakeLists.txt
│   ├── Main.qml
│   └── metadata.json
├── scripts/                              # Build and utility scripts
├── assets/                               # Application assets
└── LICENSE-*                             # MIT and Apache 2.0 licenses
```

## Stack, Frameworks & Dependencies

| Component | Purpose |
|-----------|---------|
| **C++17** | Implementation language |
| **CMake 3.16+** | Build system |
| **Qt 6** (Widgets, RemoteObjects, Quick, Qml, QuickWidgets, QuickControls2) | GUI framework, plugin system, IPC, declarative UI |
| **QML** | Declarative UI layer for sidebar, views, and module controls |
| **Nix** | Package management and reproducible builds |
| **Ninja** | Build backend (via Nix) |

### External Logos Dependencies

| Dependency | Purpose |
|------------|---------|
| **[logos-cpp-sdk](https://github.com/logos-co/logos-cpp-sdk)** | SDK root: LogosAPI, code generator, IPC layer. Pins nixpkgs/Qt. |
| **[logos-liblogos](https://github.com/logos-co/logos-liblogos)** | Core library: `liblogos_core` C API, `logos_host` subprocess host |
| **[logos-module](https://github.com/logos-co/logos-module)** | Module introspection library and `lm` CLI |
| **[logos-package-manager-module](https://github.com/logos-co/logos-package-manager-module)** | Package management module (auto-loaded at startup) |
| **[logos-package-downloader-module](https://github.com/logos-co/logos-package-downloader-module)** | Online catalog browsing and package download |
| **[logos-capability-module](https://github.com/logos-co/logos-capability-module)** | Inter-module authorization and token management |
| **[logos-package-manager-ui](https://github.com/logos-co/logos-package-manager-ui)** | Package manager UI module (embedded at build time) |
| **[logos-design-system](https://github.com/logos-co/logos-design-system)** | Centralized color/theme definitions (LogosText, LogosButton) |
| **[logos-qt-mcp](https://github.com/logos-co/logos-qt-mcp)** | QML inspector plugin for testing and development |

### Embedded Components (bundled at build time)

**Logos Modules** (managed by liblogos, run in isolated `logos_host` processes):

| Module | Purpose |
|--------|---------|
| `package_manager` | Package management (auto-loaded at startup) |
| `package_downloader` | Online catalog browsing and download |
| `capability_module` | Inter-module authorization and token management |

**UI Apps** (Qt plugins loaded directly by Basecamp, displayed as MDI tabs):

| App | Type | Purpose |
|-----|------|---------|
| `package_manager_ui` | QML | Package management UI |

## How liblogos Is Used

Basecamp is a frontend for `liblogos_core`, the C shared library that provides the Logos module runtime. The application binary links against `liblogos_core` and uses its C API to manage the lifecycle of **Logos Modules** — the process-isolated backend services. Basecamp does **not** use liblogos for managing **UI Apps** (Qt plugins) — those are loaded and managed by Basecamp itself using Qt's `QPluginLoader` and `QQuickWidget`.

The SDK wrapper (`LogosAPI` from logos-cpp-sdk) is used on top of the C API to provide ergonomic inter-component communication — it is how UI Apps call methods on Logos Modules via the Logos API.

### C API Call Sites

All `logos_core_*` calls are made from two locations: `app/main.cpp` (startup/shutdown) and `app/MainUIBackend.cpp` (runtime module management).

**Initialization and startup** (`app/main.cpp`):

| Call | Purpose |
|------|---------|
| `logos_core_add_modules_dir(embeddedDir)` | Add the embedded modules directory (read-only, pre-installed at build time) |
| `logos_core_add_modules_dir(userDir)` | Add the user-writable modules directory for runtime installs |
| `logos_core_start()` | Scan module directories, initialize the capability module, start the remote object registry |
| `logos_core_load_module("package_manager", LOGOS_LOAD_REQUIRED_AND_OPTIONAL)` | Auto-load the package manager module at startup, with its required dependencies and any installed optional ones |
| `logos_core_get_loaded_modules()` | Query loaded module names for initial status display |

**Runtime Logos Module management** (`app/MainUIBackend.cpp`):

| Call | Purpose |
|------|---------|
| `logos_core_load_module(name, LOGOS_LOAD_REQUIRED_AND_OPTIONAL)` | Load a Logos Module and all its declared dependencies (topological sort), plus any optional ones that are installed. Also called when loading a UI App that depends on Logos Modules. |
| `logos_core_unload_module(name, false)` | Terminate a Logos Module's host process and clean up |
| `logos_core_refresh_modules()` | Re-scan module directories after a package install |
| `logos_core_get_loaded_modules()` | Query which Logos Modules are currently running (for Modules view status) |
| `logos_core_get_known_modules()` | Query all discovered Logos Modules (for Modules view listing) |
| `logos_core_get_module_stats()` | Get JSON-formatted CPU/memory stats for all loaded Logos Modules (polled every 2s) |

**Shutdown** (`app/main.cpp`):

| Call | Purpose |
|------|---------|
| `logos_core_cleanup()` | Terminate all module host processes and release resources |

### LogosAPI Usage

A single `LogosAPI` instance is created in `main()` with the module name `"core"` and passed through the component hierarchy: `main() → Window → MainContainer → MainUIBackend`.

**Getting module clients:**
```cpp
LogosAPIClient* client = m_logosAPI->getClient("package_manager");
if (client && client->isConnected()) {
    QVariant result = client->invokeRemoteMethod("package_manager", "methodName", arg1);
}
```

**Using the generated wrapper:**
```cpp
LogosModules logos(m_logosAPI);
logos.package_manager.installPluginAsync(filePath, false, source, callback);
logos.package_manager.on("corePluginFileInstalled", [](const QVariantList& data) { ... });
```

**QML bridge:** When loading a QML-based UI App, a `LogosQmlBridge` is created and injected into the QML context as `logos`. QML code calls `logos.callModule("module", "method", [args])` which dispatches through `LogosAPIClient::invokeRemoteMethod()` to call Logos Modules via the Logos API, returning a JSON-serialized result.

## Core Modules

### Application Entry Point

**Files:** `app/main.cpp`

**Purpose:** Initializes the Qt application, configures plugin directories (embedded + user-writable), calls `logos_core_start()` to boot the runtime, auto-loads the `package_manager` module, creates the `LogosAPI` instance, creates the main window, starts a stats polling timer (2s interval), starts the QML inspector (if enabled), and runs the event loop. On exit, calls `logos_core_cleanup()`.

### Window

**Files:** `app/window.h`, `app/window.cpp`

**Purpose:** Main `QMainWindow` derivative. Loads the UI shell from the `main_ui` Qt plugin with `QPluginLoader`, casts it to `IShellView`, checks `hostAbiVersion()` against `IShellHost_abi`, and calls `createShell(IShellHost*)`.

The shell's entire contract is `IShellHost`: a `QWidget*` out, eight named operations in. It holds no `LogosAPI*`, no `QtLogosCore*` and no `TokenManager` access, and links no logos runtime — `nix/symbol-gate.nix` enforces that across the in-process image set rather than trusting it.

`Window` also owns `MainUIBackend` and `ShellHostAdapter` (the shell only borrows them) and drives the ordered teardown described in `~Window`. It manages system tray integration (minimize/restore) and applies platform-specific window styling (macOS native titlebar).

### MainUIBackend

**Files:** `app/MainUIBackend.h`, `app/MainUIBackend.cpp`

**Purpose:** Core logic layer exposed to QML. Central coordinator for both Logos Modules and UI Apps — calls `liblogos_core` to manage Logos Modules, uses `QPluginLoader`/`QQuickWidget` to manage UI Apps, polls stats, handles package install events, and manages navigation. This is where most `logos_core_*` calls and `LogosAPI` interactions happen.

**Properties (exposed to QML):**

| Property | Type | Description |
|----------|------|-------------|
| `currentActiveSectionIndex` | int | Currently selected navigation section |
| `sections` | QVariantList | Navigation entries (Dashboard, Modules, Settings, apps) |
| `uiModules` | QVariantList | Discovered UI Apps with load status |
| `coreModules` | QVariantList | Discovered Logos Modules with load status and CPU/memory stats |
| `launcherApps` | QVariantList | UI Apps available for launching |
| `currentVisibleApp` | QString | Currently focused UI App name |

**Key Methods:**

| Method | Description |
|--------|-------------|
| `loadUiModule(name)` | Load a UI App (QML or C++ plugin) — resolve Logos Module dependencies via `logos_core_load_module(name, LOGOS_LOAD_REQUIRED_AND_OPTIONAL)`, then load the Qt plugin and create a tab in MDI |
| `unloadUiModule(name)` | Remove tab from MDI, destroy widget, clean up tracking state. Logos Module dependencies are left running. |
| `loadCoreModule(name)` | Load a Logos Module via `logos_core_load_module(name, LOGOS_LOAD_REQUIRED_AND_OPTIONAL)`, spawning a `logos_host` process |
| `unloadCoreModule(name)` | Unload a Logos Module via `logos_core_unload_module(name, false)`, terminating its host process |
| `refreshCoreModules()` | Call `logos_core_refresh_modules()` then `logos_core_get_known_modules()` to refresh the Logos Module list |
| `updateModuleStats()` | Call `logos_core_get_module_stats()`, parse JSON, update `m_moduleStats` map for Logos Modules |
| `subscribeToPackageInstallationEvents()` | Register event listeners on `package_manager` Logos Module for `corePluginFileInstalled` and `uiPluginFileInstalled` events |
| `fetchUiPluginMetadata()` | Async call to `package_manager.getInstalledUiPluginsAsync()` to populate UI App metadata cache |
| `confirmInstallGate(name)` / `cancelInstallGate(name)` | Forward the user's install-gate decision back to `package_manager` so the initiator (`package_manager_ui`) proceeds or aborts |

### MainContainer

**Files:** `src/MainContainer.h`, `src/MainContainer.cpp` — plugin side, Qt only

**Purpose:** UI coordinator that assembles the sidebar (QML `SidebarPanel`) and content area (stacked widget with `WorkspaceArea` + QML system views), and routes navigation between them. It does **not** create `MainUIBackend` any more — `Window` owns that and the shell borrows it through `IShellHost`, reaching it from QML as an opaque `QObject*` via `backendObject()`.

### LogosQmlBridge

**Files:** none in this repo — `LogosQmlBridge` is an external header, included by `app/PluginLoader.cpp` from a flake input's include path (logos-view-module-runtime).

**Purpose:** Bridge between QML-based UI Apps and Logos Modules. Injected into each QML UI App's context as `logos`, enabling UI Apps to call Logos Module methods via the Logos API.

**API:**

| Method | Description |
|--------|-------------|
| `callModule(module, method, args) → QString` | Get a `LogosAPIClient` for the target Logos Module, call `invokeRemoteMethod()`, serialize the result to JSON |

The bridge validates that the `LogosAPI` is available and the target Logos Module is connected before dispatching. Results are serialized to JSON (objects, arrays, primitives) for consumption by QML.

### WorkspaceArea

**Files:** `src/WorkspaceArea.h`, `src/WorkspaceArea.cpp` — plugin side, Qt only

**Purpose:** Dock-based app workspace, one dock per loaded UI App: `addPluginDock` / `removePluginDock` / `activatePluginDock`. It replaced the earlier `MdiView` / `MdiChild` QMdiArea tab pair, which no longer exist.

### QML Sandbox

**Files:** logos-qt-host's guard library, linked as `LcnQt::guard` (G1159), and in the shell also as `LcnQt::guard_widgets` (the trusted-dialog helper, `lcn/qt/TrustedDialog.h`; the view host links no Qt Widgets): `lcn/qt/QmlSandbox.h`, `lcn/qt/AllowedQtModules.h`, `lcn/qt/DenyAllNetworkAccessManager.h`, `lcn/qt/DenyAllNAMFactory.h`, `lcn/qt/DenyAllReply.h`, `lcn/qt/RestrictedUrlInterceptor.h`, `lcn/qt/ViewConsoleFrames.h`, `lcn/qt/ViewLog.h`, `lcn/qt/ViewResources.h`, `lcn/qt/TrustedDialog.h`; Basecamp passes its names first (`app/BasecampEmbedder.h`)

**Purpose:** Security layer for QML-based UI Apps (`ui_qml` modules), applied by `lcn::qt::sandbox::configure()` (the single setup `PluginLoader::loadQmlView` runs on each app's `QQmlEngine`). A `ui_qml` app is meant to be QML/JS only. The sandbox is a second line, not a boundary: it works on the four fronts below, but Qt has file writes that take no URL the interceptor sees: `TextEdit`'s `textDocument` (`saveAs(url)`, and `save()` after setting its `source`), `Canvas.save(filename)` and `grabToImage`'s `saveToFile(fileName)`. `tst_qml_sandbox` plants them and pins the result as a known limit. What keeps a hostile view from the person's files is the view host process, confined by core on Linux where the probe reaches the floor (Landlock ABI 3 or higher): there every app's view runs in one (`architecture-logos-core-nim.md` §7.2). Elsewhere (macOS, Windows, an older kernel) there is no view host, so only apps the operator marks (`ui_views.in_process`) open a view, and for a marked app, its screens are not confined: they can do what you can, such as read and write your files, start programs and reach the network. The four fronts:

- **Network:** a `DenyAllNAMFactory` blocks all outgoing HTTP/HTTPS. Apps that need network do so indirectly through Logos Modules via the QML bridge.
- **Filesystem:** a `RestrictedUrlInterceptor` resolves only `qrc:` URLs and local files under an allow-list: under the app's own dir, or directly in one of Qt's listed modules' own folders (each exactly, not a folder under it; the shared Logos QML modules are the program's own `qrc:` resources, and the app lib dir is no root). Other schemes and *existing* paths outside the roots are blocked. It sees only what Qt loads by URL, not the writes named above. A non-existent path is passed through untouched — Qt's module resolution probes many non-existent `<importPath>/<Module>[.ver]/qmldir` candidates before finding the real one, and a path that doesn't exist can load nothing; if it later resolves to a real file, that file is re-intercepted (now with a non-empty canonical path) and vetted against the roots then. The only **fail-closed** case is the genuinely anomalous one — a path that *exists* but still won't canonicalise (e.g. a symlink loop) — which is blocked because it can't be vetted yet could back a real resource.
- **Opener:** `Qt.openUrlExternally` answers false in every QML engine and thread of the shell and of the view host, a `WorkerScript`'s included (the URL interceptor holds only a view's own call). Both mains install a QtQml GUI provider of Basecamp's own before any engine (`lcn/qt/QmlOpenUrlRefusal.h`, the library's first private Qt header, so its test runs at every change of the Qt pin); it passes Qt Quick's other calls on. The shell's own QML never calls `Qt.openUrlExternally` (tested): a link the shell opens goes through C++. What a worker still reaches: its `Qt.include` and a module worker's `import` read what a file outside gives a JavaScript parser (a known limit, held only by a confined view host), and its `Qt.include` of an address ended the process it runs in at Qt 6.10.2; at 6.12.1 it is refused (logos-qt-host G1165).
- **Console:** a view's console calls always have a JavaScript frame under them. Qt's `console.count`, `assert`, `trace`, `profile` and `profileEnd` (6.10.2, and 6.12.1 still) read the calling frame without checking there is one, and Qt calls a function itself with none (`Qt.callLater(console.count, "x")`, a signal connected straight to it, a promise's `then`): the process died, in-process the shell itself. `lcn::qt::sandbox::configure()` swaps each member of the view engine's console for one of the shell's (`lcn/qt/ViewConsoleFrames.h`, QtQml private API): called from JavaScript it calls Qt's member at once, so file, line and stack stay the caller's; called by Qt it goes through a one-line frame, `lcn-console-frame`. The console stays locked to the view. Not covered: a `Qt.binding()` that a built-in Qt calls itself assigns (`Qt.callLater(Object.assign, item, {width: Qt.binding(f)})`) reads the missing frame the same way. Nor a `WorkerScript`'s engine, which any view can make (`import QtQml` is enough): `Promise.resolve("x").then(console.count)` in the worker's script still ends the process (Qt 6.10.2, and 6.12.1 still), because Qt makes a worker's engine itself, on the worker's thread, and runs its script at once, so the shell has no place to swap that console's members. Both wait for Qt's fix. `view_console_test` holds it at every change of the Qt pin.
- **Log:** a view's own output never reads as the shell's line. Both mains install one message handler right after the application (`lcn/qt/ViewLog.h`). A line is the shell's when its category lives in the shell's own files (the program, and `main_ui`'s plugin once `window.cpp` names it): a view names a category (`LoggingCategory { name: "logos.basecamp.sandbox" }`) but can't place it there. A line logged while a view's engine runs script (its JavaScript stack above where `configure()` measured it, QtQml private API) reads `basecamp.view: "<label>": <text>`, with `(as "<category>")` when the view chose one. So does a line logged on a thread Qt made for a view's engine, whose parent the engine is: a `WorkerScript`'s (any view can make one, `import QtQml` is enough) or the image reader's. Its QML warnings and errors come through the engine's `warnings` signal, named the same way. Anything else reads `other: <category>: <text>` (Qt's own messages outside script, the shell's own QML). Every line is one line (what `QChar::isPrint` refuses, U+2028 and U+2029 escaped, tab kept), then cut: a view's text at 1,500 bytes of UTF-8, other text at 16 KiB, a category at 64, each with how many bytes are not shown. A view's engine logs 1 MiB, whole lines counted, then one `more output dropped`; its refusals (blocked imports, network requests) 200, then one line that says so; `Qt.openUrlExternally` refusals, from any engine, share one limit of 200 for the process, the URL's scheme cut at 64 bytes; the intent broker's lines that an app's requests and answers cause (a refusal, an answer to no request, `logos.respond()` with a made-up id) 200 per app, then one line that says so, so one app can't hide another's; paths and URLs a view chose are quoted and escaped. Not covered: logosd's forwarded output, which reaches the log another way. The log helps to find a fault; it does not prove who wrote a line. `view_log_test` holds it, the shell's second file included.
- **Native code:** the app's install dir is **not** added to the engine's native-plugin search path, and a qmldir living under the app's own (untrusted) dir may **not** declare a native `plugin`. Without this, a `ui_qml` app could ship a `qmldir` with a `plugin` directive plus a matching Qt plugin `.so` and have Qt `dlopen()` it straight into the host process — full native code execution, defeating the network/filesystem guarantees (formerly tracked as finding F-008). Native plugin loading bypasses URL interception entirely, so the qmldir that *declares* the plugin is the choke point: rejecting that qmldir makes the malicious module simply "not installed". The interceptor reads the qmldir as Qt's type loader does, with `QQmlDirParser` (private API, `Qt6::QmlPrivate`): a pattern of its own missed `plugin` lines spaced with Unicode spaces (U+00A0, U+2003, U+3000, …), which Qt splits on too. `sandbox-test` loads a real plugin behind such lines (`sandboxBlocksNativePlugin_unicodeSpaces`). A trusted qmldir that names a plugin is refused too when Qt would load that plugin from outside the trusted dirs: Qt looks for it beside the qmldir as reached, links unresolved, or at its path joined onto that, so a link from an app's dir to a trusted qmldir would otherwise load the app's own library under the trusted plugin's name (`sandboxBlocksNativePlugin_linkedQmldir`). That covers every place Qt looks only because `lcn::qt::sandbox::configure` sets the engine's plugin path list to `.`, dropping any dir from `$QML_PLUGIN_PATH`, which Qt adds to every engine (`sandboxSearchesPluginsOnlyBesideQmldir`). The trusted dirs are assumed to hold only what Qt and Basecamp ship (the Nix store, or the copies the bundles make): an app's QML can't write there, and a plugin library there that is itself a link elsewhere isn't checked. The only trusted dirs are Qt's listed modules' own folders, each matched exactly (F10): they legitimately ship native plugins like QtQuick's, and a folder under a listed one is trusted only if it is listed itself. The app lib dir is not one, and no allowed root either.
- **Windows:** a view shows no window of its own, so none can stand over the shell's confirmations (design note O13). `Window` is a type of `QtQuick` itself, so it is not refused at the import: `lcn::qt::sandbox::refuseViewWindows()` (`lcn/qt/ViewWindows.h`), installed by the shell's main before the first view and by the view host's, refuses every Qt Quick window as it is about to be shown, except those the host names (the view host's `QQuickView`; the shell names none, its windows are Qt Widgets). That covers `Window`, `ApplicationWindow`, `Qt.createQmlObject` and a popup with `popupType: Popup.Window`; a refused app-modal window blocks no input. Native menus are off in both processes (`lcn::qt::sandbox::refuseNativeMenus()`, `Qt::AA_DontUseNativeMenuWindows` and `Qt::AA_DontUseNativeMenuBar`, set before the application object): a view's `Menu` with `popupType: Popup.Native` would otherwise be an AppKit menu on macOS, which the guard cannot see and whose tracking loop can abort a host; it becomes a Qt window, which the guard refuses, so it does not open at all. A menu in a view's `MenuBar` follows the bar, not the first attribute: with a native bar, its `popup()` opened an AppKit menu over the shell, and a bar made later gave the view's hidden window a native window. With the second attribute the view's bar is drawn inside the view and its menus open there. The shell's own macOS menu bar stays native: `Window::createMenuBar()` calls `setNativeMenuBar(true)` before its first menu, which overrides the attribute. Its widget menus read neither attribute. A view's ordinary menus, combo boxes, tooltips and dialogs open inside its own area. On Linux the shell's compositor also shows a view host's first toplevel only, and closes any other unshown. Plain QML is stopped; native code in a shared host is not (the design accepts that). Drops are refused on a view's windows too (`lcn/qt/ViewDrops.h`), however Qt sends them.
- **Keys:** no shortcut of a view's takes a key typed into the shell's password prompts: not Return or Esc, which end a prompt, nor a character, nor a letter typed with the focus on a prompt's button. The prompts guard their own keys (`lcn/qt/TrustedDialog.h`, Fable's stack review §7). Each claims every key before any shortcut can take it, with one exception on each platform: on macOS the menu bar's question (a key with Cmd or Ctrl and no text, which is how the menu asks before it takes a key equivalent), so Cmd+Q and Cmd+M still work; elsewhere Alt with the letter of one of the prompt's own buttons, its mnemonic (a window-modal prompt already stops the main window's menu keys). That covers a view's Controls `Action` (and so a `Button`'s or `MenuItem`'s action), which registers its shortcut with QtQuick.Templates' matcher itself, and the arrows, F-keys and macOS dead keys, which carry no text. While a shortcut of several keys is half typed (up to four, `W, S`), Qt sends no key to a prompt before the shortcut map, so a view could press W just before it asks for a prompt and take the first letters typed into it; a prompt ends any half-typed shortcut when it becomes the active window. That uses Qt's shortcut map, private API tied to the Qt version: checked on Qt 6.10.2 by `view_windows_test`, and on 6.12.1 by Fable; check it again at each Qt move. The shell also installs a shortcut matcher that keeps a view's QML `Shortcut` off any window but its own. Qt has two, and each alone lets a view's `Shortcut` for Return, Esc or Alt+<letter> match while a prompt is over it: Qt Quick's own through an application shortcut (it matches one whichever window is in front), QtQuick.Templates' through a window shortcut, the default (it matches one while the view's window is active, and a window is active while the focus is in a prompt that is its transient child). Templates puts its matcher in place when it first loads, which any `import QtQuick.Controls` does. So the shell's main, before any QML loads, reads Qt Quick's matcher, loads Templates to read its own, and installs one that says yes only when both do, each asked about the shortcut's window whatever context the shortcut names (`lcn/qt/ViewShortcuts.h`, Fable's stack review §6). A view's application shortcut then works as a window shortcut does, while the view's window has the focus. The prompts no longer depend on it. That is Qt Quick private API too, with the same checks. `ShortcutBridge`'s copies of a view's shortcuts sit on the shell's window, which a modal prompt blocks. `view_windows_test` checks a view's `Shortcut` of either context, `Action`, `Button` action and `MenuItem` action, with a window-modal and an app-modal prompt, and a half-typed shortcut and a chord typed in a prompt, in Basecamp's `QQuickWidget` and in a `QQuickView` (in a window container and as a window of its own), each with a part of the guard taken away as the control; `shell_prompt_dialog_test` checks which keys a prompt claims (`app/views/ShellPromptDialog.h`). Known Limitations has what a view can still take. A process that shows views and prompts must do the same.
- **Qt modules:** of each of Qt's import roots, only the `AllowedQtModules.h` dirs are allowed roots: `QtQuick`, `QtQml` (submodules included), `QML` (QtQml's builtins) and `Qt/labs/qmlmodels` (QtQuick.Controls' `TableViewDelegate`). Refused even inside those trees are the modules that hand a view a file path or write files where it says (`kRefusedQtModules`): `QtCore` (`Settings`, `StandardPaths`), `Qt.labs.folderlistmodel`, `QtQuick.Dialogs`, `QtQuick.LocalStorage`, `Qt.labs.settings` and `Qt.labs.platform`. A planted view listed a folder outside its own and wrote a file outside it through them (`tst_qml_sandbox`). A view picks a file through the shell. Any other Qt module — `QtWebView`, `QtWebEngine`, `QtRemoteObjects`, `QtNetwork`, … — is "not installed" for an app, and the log names the allowlist. A web view or a remote-objects node would open connections the `DenyAllNAMFactory` never sees, from inside Basecamp's process. `nix/app.nix` ships no `qtwebview`/`qtwebengine`. The interceptor only sees `qmldir` and QML files, and Qt imports a module whose types are already registered in the process without its `qmldir` (and serves the `qmldir` of a loaded Qt QML library from `qrc:`), so Basecamp must not load any other Qt QML module itself — neither by linking its library nor by importing it from the shell's QML. For the refused modules this is checked: `lcn::qt::sandbox::refusedModulesInProcess()` runs before every view loads, in the shell and in the view host, and no view loads while the process could import one; `tst_qml_sandbox` also holds the shell's own QML to the list (its theme file dialog is a Qt Widgets one for that reason). Basecamp's own app dirs (`appLibDir`, the executable's dir) are on the import path but are not treated as Qt roots.

The escape and its fix are covered by the `sandbox-test` check (`tests/sandbox/`, `nix build .#sandbox-test`), which builds a real malicious QML plugin and asserts it is never loaded while a legitimate pure-QML module still is. The same check also regresses the rest of the `ui_qml` sandbox policy — network deny (HTTP and `file://`), URL-interceptor blocking of remote-scheme loads, out-of-root file reads and Qt modules off the allowlist (imported from a file or through `Qt.createQmlObject`), and the matching positive cases (files under the module's own dir, `qrc:` resources and the Qt imports apps and the design system use still resolve) — i.e. the guarantees the `counter_qml` probe app exercises by hand, now driven against the real `lcn::qt::sandbox::configure`. On top of those mechanism-level slots, `tests/sandbox/evil_app/` is an end-to-end adversarial fixture — the evil twin of `counter_qml` — a real `ui_qml` view whose `Main.qml` automatically fires every escape vector on load and tallies an `escapes` count; the check loads it through the real sandbox and asserts `escapes == 0` (plus a QML-only F-008 probe: an `EvilModule/qmldir` declaring a native plugin must be rejected at import).

| Class | Description |
|-------|-------------|
| `QmlSandbox` (namespace) | `configure(engine, installDir, qmlViewPath, appLibDir)` — applies the whole ui_qml sandbox policy to a QML engine. Factored out of `PluginLoader` so it is unit-testable against a bare `QQmlEngine`. |
| `DenyAllNetworkAccessManager` | Qt network access manager that rejects all requests |
| `DenyAllNAMFactory` | Factory that creates deny-all NAM instances for QML engines |
| `DenyAllReply` | Network reply that immediately signals error |
| `RestrictedUrlInterceptor` | URL interceptor: gates file/qmldir resolution to allowed roots (non-existent probe candidates pass through so Qt's module resolution still works; an *existing* path that can't be canonicalised fails closed), and rejects a qmldir under an *untrusted* root that declares a native plugin |

## QML UI Layer

### SidebarPanel

**File:** `src/Basecamp/Sidebar/SidebarPanel.qml`

**Purpose:** Left-hand navigation panel. Sections are filtered by type — "workspace" entries appear at the top, "view" entries at the bottom. Loaded apps appear in the middle with close/activate interactions.

### ContentViews

**File:** `src/Basecamp/Shell/ContentViews.qml`

**Purpose:** Content area using `StackLayout` with four indices: MDI area (index 0), Dashboard (1), Modules (2), Settings (3). The active index is controlled by the sidebar selection.

### ModulesView

**File:** `src/Basecamp/Settings/ModulesView.qml`

**Purpose:** Component management screen with two tabs: **UI Apps** (Qt plugins managed by Basecamp) and **Logos Modules** (process-isolated modules managed by liblogos). Lists available/loaded components with load/unload buttons, icons, and status indicators. The Logos Modules tab also shows CPU/memory stats for running modules. Includes "Install LGX Package" action.

### DashboardView / SettingsView

**Files:** `src/Basecamp/Settings/DashboardView.qml`, `src/Basecamp/Settings/SettingsView.qml`

**Purpose:** System views for overview information and application configuration.

## Sequence Flows

### Application Startup

```
main()
 ├─ QApplication(argc, argv)
 ├─ logos_core_add_modules_dir(<app>/../modules)       # Embedded modules (read-only)
 ├─ logos_core_add_modules_dir(~/.local/share/.../modules)  # User modules (writable)
 ├─ logos_core_start()                                 # Scan dirs, init capability module, start registry
 ├─ logos_core_load_module("package_manager", REQUIRED_AND_OPTIONAL)  # Auto-load package manager
 ├─ logos_core_get_loaded_modules()                    # Log loaded modules
 ├─ LogosAPI("core", nullptr)                          # Create SDK instance
 ├─ Window(&logosAPI)
 │   └─ setCentralWidget(new MainContainer(&logosAPI))
 │       ├─ MainUIBackend(logosAPI)
 │       │   ├─ initializeSections()                   # Dashboard, Modules, Settings + app sections
 │       │   ├─ m_statsTimer.start(2000)               # Poll module stats every 2s
 │       │   ├─ refreshCoreModules()
 │       │   │   └─ logos_core_refresh_modules()
 │       │   ├─ subscribeToPackageInstallationEvents()
 │       │   │   ├─ logos.package_manager.setUserModulesDirectory(...)
 │       │   │   ├─ logos.package_manager.on("corePluginFileInstalled", ...)
 │       │   │   └─ logos.package_manager.on("uiPluginFileInstalled", ...)
 │       │   └─ fetchUiPluginMetadata()
 │       │       └─ logos.package_manager.getInstalledUiPluginsAsync(callback)
 │       └─ setupUi()                                  # Create sidebar + content area + MDI
 ├─ statsTimer.start(2000)                             # Console stats logging
 ├─ QML Inspector start (if enabled)
 ├─ app.exec()                                         # Qt event loop
 └─ logos_core_cleanup()                               # Terminate all modules on exit
```

### Loading a UI App (QML)

```
User clicks "Load" in UI Apps tab (or clicks app icon in sidebar)
 └─ MainUIBackend::loadUiModule(name)
     ├─ Look up app metadata from m_uiPluginMetadata cache
     ├─ Load Logos Module dependencies (if any)
     │   └─ logos_core_load_module(dep, REQUIRED_AND_OPTIONAL) for each dependency
     ├─ Create QQuickWidget (loaded in Basecamp process, NOT via liblogos)
     ├─ Configure QML engine:
     │   ├─ Set import/plugin paths
     │   ├─ Install DenyAllNAMFactory (block network)
     │   ├─ Install RestrictedUrlInterceptor (whitelist app dir only)
     │   └─ Set base URL to app directory
     ├─ Create LogosQmlBridge(logosAPI) → inject as "logos" context property
     ├─ Load QML source file
     ├─ Store widget in m_qmlPluginWidgets and m_uiModuleWidgets
     ├─ emit pluginWindowRequested(widget, name) → MdiView adds tab
     └─ emit navigateToApps() → sidebar switches to Apps view
```

### Loading a UI App (C++ Qt Plugin)

```
User clicks "Load" in UI Apps tab
 └─ MainUIBackend::loadUiModule(name)
     ├─ QPluginLoader(pluginPath).load()  (loaded in Basecamp process, NOT via liblogos)
     ├─ qobject_cast<IComponent*>(plugin)
     ├─ component->createWidget(logosAPI) → get QWidget
     ├─ Store in m_loadedUiModules and m_uiModuleWidgets
     ├─ emit pluginWindowRequested(widget, name) → MdiView adds tab
     └─ emit navigateToApps()
```

### Unloading a UI App

```
User clicks close on tab or "Unload" in UI Apps tab
 └─ MainUIBackend::unloadUiModule(name)
     ├─ emit pluginWindowRemoveRequested(widget) → MdiView removes tab
     ├─ For C++ apps: component->destroyWidget(widget)
     ├─ For QML apps: widget->deleteLater()
     ├─ Remove from all tracking maps
     ├─ emit uiModulesChanged(), launcherAppsChanged()
     └─ (Logos Module dependencies remain running)
```

### Loading/Unloading a Logos Module

```
User clicks "Load" in Logos Modules tab
 └─ MainUIBackend::loadCoreModule(name)
     ├─ logos_core_load_module(name, REQUIRED_AND_OPTIONAL)   # liblogos spawns logos_host process
     └─ emit coreModulesChanged()

User clicks "Unload" in Logos Modules tab
 └─ MainUIBackend::unloadCoreModule(name)
     ├─ logos_core_unload_module(name, false)  # liblogos terminates logos_host process
     └─ emit coreModulesChanged()
```

### Package Installation

Installs are initiated by `package_manager_ui` — from the catalog, or from a
local `.lgx` the user picks in PMU's file dialog. Basecamp's only role is the
confirmation gate.

```
package_manager_ui → package_manager.requestInstall(name, version, repoUrl, depChanges)
 └─ Event emitted: "beforeInstall" { name, releaseTag, repositoryUrl, depChanges }
     └─ PackageCoordinator::onBeforeInstall → ack within 3s
         └─ emit installGateConfirmationRequested → ConfirmationDialog "installGate"
             ├─ Cancel → cancelInstallGate(name) → module emits "installCancelled"
             └─ Install → confirmInstallGate(name) → module emits "installApproved"
                 └─ PMU performs the install (download first for a catalog
                    package; a local .lgx is already on disk)
                     └─ package_manager.installPluginAsync(path, false, source)
                         ├─ Extracts the platform variant from the LGX archive
                         ├─ Files copied to user modules/plugins directory
                         └─ Event emitted: "corePluginFileInstalled" or
                            "uiPluginFileInstalled"
                             └─ PackageCoordinator event handler:
                                 ├─ refreshCoreModules()
                                 │   └─ logos_core_refresh_modules()
                                 └─ fetchUiPluginMetadata()
```

### Stats Polling (Logos Modules only)

```
Every 2 seconds (m_statsTimer):
 └─ MainUIBackend::updateModuleStats()
     ├─ logos_core_get_module_stats() → JSON string (Logos Module processes only)
     ├─ Parse JSON array: [{name, cpu_percent, memory_mb}, ...]
     ├─ Store in m_moduleStats map
     └─ emit coreModulesChanged() → QML updates Logos Modules tab
```

Note: Stats are only available for Logos Modules because they run in separate `logos_host` processes that liblogos can monitor. UI Apps run in the Basecamp process itself and are not separately monitored.

### UI App Calling a Logos Module

```
QML UI App code: logos.callModule("storage_module", "getFiles", ["/data"])
 └─ LogosQmlBridge::callModule("storage_module", "getFiles", ["/data"])
     ├─ m_logosAPI->getClient("storage_module") → LogosAPIClient*
     ├─ Check client != null && client->isConnected()
     ├─ client->invokeRemoteMethod("storage_module", "getFiles", "/data")
     │   └─ LogosAPI → Remote Object Registry → storage_module logos_host process → method call → result
     └─ Serialize QVariant result to JSON string → return to QML
```

## App-to-App Intents

An app requests a capability by name; the shell decides who services it. Basecamp owns the replaceable half — resolution, consent, dispatch. The frozen QML surface (`logos.request` / `logos.respond` / `intentRequested`, the six error codes, the payload rules) lives in `logos-view-module-runtime/include/LogosIntent.h`, so an app compiled today keeps working when this half is replaced.

| Component | Role |
|---|---|
| `app/IntentRegistry` | Who declares what, read from each installed app's `metadata.json` (`provides`, `uses`, `provides[].params`). `ui_qml` only. Reserves `logos.*`. |
| `app/IntentBroker` | Resolution, consent, dispatch, deadlines, and the anti-spoofing guards. Reaches the world only through four seams, so it is testable without a UI. |
| `app/IntentBridgeAdapter`, `app/ShellIntent*` | Bind each UI plugin's `LogosQmlBridge` to the broker; re-emit prompts as QML signals. |
| `src/Basecamp/Shell/Intent*Dialog.qml` | The chooser and the install suggestion. |

Flow: `logos.request` → bridge → broker → registry resolves → user chooses → provider raised and handed the request → result routed back to the requester alone → user returned to the requester, unless the provider declared the intent a hand-off (`"handoff": true`) or the request ended some way the user cannot see the cause of.

The requester's own `requestId` never leaves its side; the broker mints a separate `dispatchId` and gives only that to the provider. A response is accepted only when the id is pending, the phase is `Dispatched`, and the responding endpoint is pointer-identical to the recorded provider.

`unavailable` deliberately merges "nothing installed" with "denied" and is held to a 400 ms floor, so an app cannot enumerate the user's installed apps by asking or by timing.

See `docs/app-to-app-intents.md` for the full design, the six error codes, and known limitations.

## Component Directory Resolution

Logos Modules and UI Apps are discovered from separate directories, reflecting their different management layers.

### Logos Module Directories (managed by liblogos)

Configured via `logos_core_add_modules_dir()` in `main.cpp` (embedded and user-writable directories). liblogos scans these directories for `.so`/`.dylib`/`.dll` files and extracts module metadata.

**Embedded (read-only):**
- `<app-dir>/../modules/`

**User-installed (writable):**
- **macOS:** `~/Library/Application Support/Logos/LogosBasecampDev/modules/`
- **Linux:** `~/.local/share/Logos/LogosBasecampDev/modules/`

### UI App Directories (managed by Basecamp)

Basecamp discovers UI Apps by querying the `package_manager` Logos Module and resolving paths via `LogosBasecampPaths`.

**Embedded (read-only):**
- `<app-dir>/../plugins/`

**User-installed (writable):**
- **macOS:** `~/Library/Application Support/Logos/LogosBasecampDev/plugins/`
- **Linux:** `~/.local/share/Logos/LogosBasecampDev/plugins/`

All directory paths are managed via the `LogosBasecampPaths` utility class.

## Build Artifacts

| Artifact | Description |
|----------|-------------|
| `bin/LogosBasecamp` | Main application executable |
| `lib/liblogos_core.{so,dylib}` | Core library (from logos-liblogos) |
| `bin/logos_host` | Module subprocess host (from logos-liblogos) |
| `modules/` | Embedded Logos Module bundles |
| `plugins/*/` | Embedded UI App bundles |

### Distribution Artifacts

| Artifact | Platform | Description |
|----------|----------|-------------|
| AppImage | Linux | Single-file self-contained executable |
| .app bundle | macOS | Ad-hoc signed application bundle |
| DMG | macOS | Disk image for distribution |

## Operational

### Nix (Recommended)

Nix provides reproducible builds with all dependencies managed automatically.

**Build the application:**

```bash
nix build
```

The result includes the application binary at `result/bin/LogosBasecamp` with all embedded modules.

**Build individual outputs:**

```bash
nix build '.#app'                  # Standard development build
nix build '.#bin-bundle-dir'             # Self-contained portable build
nix build '.#bin-appimage'         # Linux AppImage
nix build '.#bin-macos-app'        # macOS .app bundle
nix build '.#logos-qt-mcp'         # QML inspector for testing
```

**Run tests:**

```bash
# Smoke test (validates app starts without errors)
nix build '.#smoke-test' -L

# Integration tests
nix build '.#logos-qt-mcp' -o result-mcp
node tests/ui-tests.mjs --ci ./result/bin/LogosBasecamp
```

**Development shell:**

```bash
nix develop
```

**Override local dependencies:**

```bash
nix build --override-input logos-liblogos path:../logos-liblogos
nix build --override-input logos-cpp-sdk path:../logos-cpp-sdk
```

### Workspace CLI

From the logos-workspace root:

```bash
ws build logos-basecamp                    # Build
ws build logos-basecamp --auto-local       # Build with local overrides for dirty deps
ws test logos-basecamp                     # Run tests
ws run logos-basecamp                      # Build and run
ws develop logos-basecamp                  # Enter dev shell
```

### CMake

**Prerequisites:**
- CMake 3.16+
- C++17 compatible compiler
- Qt 6 with Widgets, RemoteObjects, Quick, Qml, QuickWidgets, QuickControls2 modules

**Build:**

```bash
nix develop                     # Get all dependencies
mkdir -p build && cd build
cmake ..
cmake --build . -j$(nproc)
```

**CMake Options:**

| Option | Default | Description |
|--------|---------|-------------|
| `LOGOS_PORTABLE_BUILD` | OFF | Self-contained build for distribution |
| `LOGOS_DISTRIBUTED_BUILD` | OFF | For AppImage/DMG packaging |
| `ENABLE_QML_INSPECTOR` | ON (Debug), OFF (Release) | Enable QML inspector server |

### Dev vs Portable Builds

- **Dev build** (default): Modules loaded with `-dev` variant suffix. Dependencies reference the Nix store.
- **Portable build** (`LOGOS_PORTABLE_BUILD=ON`): Modules loaded without suffix. All dependencies bundled. No Nix store references at runtime.

### Environment Variables

| Variable | Purpose |
|----------|---------|
| `LOGOS_USER_DIR` | Override application base directory as-is (also settable via `--user-dir`) |
| `QML_INSPECTOR_PORT` | QML inspector server port (default: 3768) |

### Session Configuration

**File:** `<session>/config.yaml` — read by `app/utils/LoggingConfig.*`

The session directory (see `LOGOS_USER_DIR` above) holds an optional YAML
document. It currently carries one block, `logging:`, which configures the
rotating capture of stdout/stderr set up in `app/utils/LogSink.*` before
anything else in `main()` runs. Keys, defaults and behaviour are documented in
the README under "Session logging"; the schema is the same one `logosctl` reads
for its daemon.

Absent, empty, or unreadable, the built-in defaults apply and the app starts
normally — a logging document can report a problem but can never stop Basecamp
from launching.

## Testing

### Smoke Test

**File:** `nix/smoke-test.nix`

Validates the application starts correctly:
- Runs with `-platform offscreen` (headless)
- Checks for QML errors, crashes, and `qCritical` output
- 5-second timeout
- Logs saved to `result/smoke-test.log`

```bash
nix build '.#smoke-test' -L
```

### Integration Tests

**File:** `tests/ui-tests.mjs`

End-to-end UI tests using the `logos-qt-mcp` framework:
- Clicks buttons, verifies visible text
- Tests package manager and core modules
- Supports CI mode (headless) and interactive mode
- Skips GPU-dependent tests in offscreen mode

```bash
nix build '.#logos-qt-mcp' -o result-mcp
node tests/ui-tests.mjs --ci ./result/bin/LogosBasecamp
```

### QML Inspector

Development tool for inspecting the running QML tree over TCP:
- Default port: 3768 (localhost)
- Tools: `qml_find_and_click`, `qml_screenshot`, `qml_get_tree`, `qml_list_interactive`
- Used by integration tests and AI agents for UI automation

## Continuous Integration

Two GitHub Actions workflows run on every push/PR to `master`:

- **`.github/workflows/build.yml`** ("Build & Release") — builds and smoke-tests
  the distributable artifacts: an AppImage per Linux architecture and a macOS
  app bundle. A separate job runs the unit tests, the QML tests, the sandbox
  test, the integration (UI) tests, the host-services grant guard, and a
  coverage report.
- **`.github/workflows/doctests.yml`** — runs the repo's doc-tests across an OS
  matrix and publishes the execution reports.

Both get Nix and the shared binary cache from
[`logos-co/setup-nix-cache-action`](https://github.com/logos-co/setup-nix-cache-action),
which installs Nix with flakes enabled and configures the Attic cache in one
step. (This replaced a hand-rolled install-Nix + cachix pair.)

## Supported Platforms

- Linux (x86_64, aarch64) — AppImage distribution
- macOS (x86_64, aarch64) — DMG distribution

## Known Limitations

1. **No workspace persistence** — The set of loaded modules and tab layout is not saved across application restarts.
2. **No module updates** — There is no mechanism to detect or install module updates automatically.
4. **QML inspector in release** — The inspector is disabled in release builds and cannot be enabled at runtime.
5. **Nothing is signed** — No published package carries a signature and `trustedSigners` is empty, so a package's name and display name are self-declared claims. Two packages can advertise the same capability under the same label, and the intent chooser cannot tell the user which is which.
6. **No "always use this app"** — every ambiguous request raises the chooser. Remembering a pick needs a settings screen to review and revoke from, and a way to mark intents that must never be remembered; until both exist it is deliberately not offered.
7. **Intents do not return the user to the requesting app** — the provider is brought forward and stays there. Navigating back is the user's job.
8. **A typed secret stays in the shell's memory** — the shell's password prompts (the sheet for a sensitive method, `app/views/ShellPromptDialog.h`, and the `basecamp.sensitive.prompt` dialog, `app/lcn/SensitivePrompt.cpp`) take input in a Qt line edit. It keeps what was typed in its own string, in its undo history (an entry per character, in password mode too) and in buffers it freed without zeroing, and Qt offers no way to erase them. Only the values handed on are wiped: the UTF-8 bytes and the call's CBOR. This applies to every app, whatever form its view takes, since the prompts are the shell's own. Reading a secret back needs access to the shell process's memory, or a core dump of it. The fix is an input control whose text the shell can erase (planned).
9. **A view can take the keyboard in the shell's own confirmations** — where a view runs in the shell's process (macOS, Windows, or Linux with an older kernel: only apps the operator marks, `ui_views.in_process`, open a view there), the shell's own confirmations are QML in the same window as the view, so the view's shortcuts can take their keys: Return, Esc and letters. It can keep a confirmation from being answered by key, but it can't confirm anything, and the mouse still works. Where the confined view host runs (Linux), a view is in a process of its own and takes no key from the shell. The fix moves the shell's trusted dialogs into Widgets windows of the shell's own (the refactor's B1).
10. **A view's shortcut can blunt a prompt button's mnemonic** — off macOS, where a password prompt's button has an Alt mnemonic (Qt's GNOME theme gives OK and Cancel one), a view in the shell's process with a `Button` or `Action` of the same `&` letter makes that key ambiguous to Qt, which hands each press to the next of the two shortcuts in turn: the prompt's button only gets the focus and is not pressed. The view's turn is dropped while a prompt is open, so its action does not run (`lcn/qt/TrustedDialog.h`, rule 5). Nothing is typed, and the prompt still works by mouse, by Return and Esc, and by Tab to its buttons. The prompts claim every other key.

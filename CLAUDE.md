# Logos Basecamp — Developer Guide

Logos Basecamp is a Qt 6.12.1 / C++20 desktop shell on `logos-core-nim`, `logosd`, and `logos-qt-host` under the
`qt-host.presentation.2` presentation profile. For the complete architecture (Form A vs. Form B, "UI as a module",
Q5 `.lgx` bundles, and `Backend <-> View Module <-> QML` interfaces), see [ARCHITECTURE.md](ARCHITECTURE.md).

## Building & Running

All builds go through Nix (`flake.nix`).

```bash
# Default build (Linux: Form A multi-process Wayland; macOS: Form B shared "ui" host group)
nix build .#app
./result/bin/LogosBasecamp

# Linux opt-in Form B (non-Wayland, shared "ui" host group matching macOS)
nix build .#app-form-b
./result/bin/LogosBasecamp

# Portable bundles
nix build .#bin-bundle-dir            # Linux Form A / macOS Form B directory bundle
nix build .#bin-appimage              # Linux Form A AppImage
nix build .#bin-bundle-dir-form-b     # Linux Form B directory bundle (zero Wayland)
nix build .#bin-appimage-form-b       # Linux Form B AppImage (zero Wayland)
nix build .#bin-macos-app             # macOS .app bundle

# Windows UCRT cross-build (from x86_64-linux)
nix build .#packages.x86_64-windows.bin-bundle-dir   # Windows Form B UCRT directory bundle
nix build .#packages.x86_64-windows.bin-installer    # Windows NSIS installer

# Mock runtime build (ICoreRuntime backed by JSON fixture, no logosd)
nix build .#app-mock && ./result/bin/LogosBasecamp

# Developer build with QML Inspector enabled
nix build .#app-inspector
```

### `DEV_QML_PATH` — hot-reloading shell QML

Set `DEV_QML_PATH=$PWD/src` on any build to iterate on `main_ui` QML without rebuilding (never set it as a default in
release builds: shell QML runs unsandboxed):

```bash
DEV_QML_PATH=$PWD/src ./result/bin/LogosBasecamp
```

How `src/ShellDevQml.{h,cpp}` works:

- A URL interceptor on each shell engine (sidebar, content, overlay, welcome) serves `Basecamp.*` QML files from the
  source tree while keeping the embedded `qmldir` registrations (`Basecamp.Backend` C++ types stay intact).
- On save (filtered by mtime/size), every shell view clears its cache and reloads `<file>?reload=<n>`, re-wiring root
  signals (`MainContainer::wireSidebar`, `WorkspaceArea::wireWelcomePage`, overlay `overlayActiveChanged`). Shell QML
  state resets while `logosd`, backends, and loaded views keep running.
- Singletons (`BasecampIcons`) require a restart; adding a new QML file still requires listing it in
  `src/CMakeLists.txt` and rebuilding once.
- Set `LOGOS_QML_HOT_RELOAD=0` to load from `DEV_QML_PATH` without file watching.

## Testing & Verification Gates

Run the full platform check suite via `nix flake check`, or target individual derivations:

```bash
# Unit & QML tests
nix build .#b1-unit-tests -L          # Launcher, shell, Form A/B, StoreOrder, ConsentPrompt, ViewPackageVerifier
nix build .#unit-tests -L             # MainUIBackend, IntentBroker, ConfirmationQueue, InstallTrust, PlanBasis
nix build .#qml-tests -L              # Shell QML tests
nix build .#mock-tests -L             # FixtureCoreRuntime tests

# Security, contract & single-image gates
nix build .#sandbox-test -L           # QML guard regression suite (tst_qml_sandbox, tst_logos_reach)
nix build .#evil-app-same -L          # Shared adversarial views byte-exact with logos-qt-host
nix build .#generated-current -L      # contracts/generated/ matches contracts/*.cddl
nix build .#symbol-gate -L            # Zero forbidden runtime symbols in main_ui / shell
nix build .#shell-single-image-gate -L # Sole static image of LcnQt::guard_widgets + Logos::DesignSystem in lcn-qt-host
nix build .#link-gate -L              # Shared library linkage audit
nix build .#qml-debugger-test -L      # QML debugger disabled in release bundles

# Linux Form A & Form B E2E and floor gates (x86_64-linux / aarch64-linux)
nix build .#b1-e2e-test -L            # Launcher + logosd + basecamp_shell Form A E2E
nix build .#offline-catalogue-e2e-test -L  # The settings' button on a session: added, installed from, removed [G1479]
nix build .#catalogue-test -L         # Offline catalogue: contents, two systems in one package, refusals [G1479]
nix build .#b2-e2e-test -L            # Full 8-app Q5 Form A E2E
nix build .#b2-form-b-e2e-test -L     # Full 8-app Q5 Linux Form B E2E (zero Wayland)
nix build .#glibc-gate -L             # Ubuntu 26.04 glibc symbol floor
nix build .#host-sonames-gate -L      # Host closure matches nix/host-libraries.txt (Form A)
nix build .#host-sonames-gate-form-b -L # Host closure matches nix/host-libraries-form-b.txt (Form B)
nix build .#no-wayland-gate-form-b -L # Zero Wayland libraries or lcn-qt-view-host in Form B bundle
nix build .#direct-static-modules -L  # Desktop multi-module C++20 direct_static co-link check

# What people get [G1481]
nix build .#package-gates .#package-gates-form-b -L  # The gates over the packages, and the commit and version that they name
nix build .#checks.x86_64-linux.app-inputs -L  # A commit that touches only tests, docs or CI builds no app again (nix/sources.nix)
```

The checks run on a build that names no commit (`pre-release-0000000`); the packages (`app*`, `bin-*`, Windows) name the real one. A
new source folder of a part goes into `nix/sources.nix`.

## Architecture Quick Reference

- **Launcher (`launcher/`):** `LogosBasecamp` parses CLI options, builds `daemon-config.cbor` (plus `trust.cbor`) via
  `DaemonConfigBuilder`, starts or attaches to `logosd`, starts `basecamp_shell --instance shell`, delivers
  `basecamp://` links via stdin (`logosctl call ... url=@-`), and exits once the shell window is up. Also implements
  `--relaunch-ui-group` for atomic Form B `"ui"` host-group restarts.
- **Shell module (`shell/` + `app/`):** `libbasecamp_shell` runs inside `lcn-qt-host`. Implements `basecamp_shell`,
  `basecamp_shell_link`, and `consent_prompt`. Owns `Window`, `MainUIBackend`, `CoreModuleManager`,
  `UIPluginManager`, `PackageCoordinator`, `FormAViewManager` / `FormBViewManager`, `ConsentPromptService`,
  `ViewPackageVerifier`, `StoreOrder`, `UninstallOrder`, and `IntentsModuleHost`.
- **Shell UI plugin (`src/`):** `main_ui` is Qt-only (`IShellView` / `IShellHost`), organized into feature-axis QML
  modules (`Basecamp.Sidebar`, `.Settings`, `.Shell`, `.Common`, `.Installer`, `.Icons`).
- **Single-image invariant:** `lcn-qt-host` holds the sole static copy of `LcnQt::guard_widgets` and
  `Logos::DesignSystem`, exporting `lcn_trusted_qt_host_v1` (and `lcn_form_b_host_v1` in Form B). `libbasecamp_shell`,
  `main_ui`, and `LcnQt::embed` link `LcnQt::guard_headers` only.
- **Q5 Apps:** Every app is a multi-module `.lgx` containing a Qt-free `<app>_backend` plus a `<app>_view` module
  (format-1 stub + `view.cbor` + `backend.lcnbd` + `backend.schema.cbor` + QML/SVG, zero Qt6 libraries). QML binds
  to `Logos.View 1.0` (`Backend` + `Host`).

### Key C++ Components in `app/`

- **`MainUIBackend` (`app/MainUIBackend.{h,cpp}`):** Thin QML-facing facade owning `CoreModuleManager`,
  `UIPluginManager`, and `PackageCoordinator` as Qt children (constructed in that order; Qt destroys them in reverse
  order during teardown).
- **`CoreModuleManager` (`app/CoreModuleManager.{h,cpp}`):** Module lifecycle and stats polling over `ICoreRuntime`
  (`app/lcn/LcnCoreRuntime` in production, `mock/src/FixtureCoreRuntime` in `.#app-mock`).
- **`UIPluginManager` (`app/UIPluginManager.{h,cpp}`):** App launch/close, `<app>_view` / `<app>_backend` pairing,
  surface handoff to `FormAViewManager` or `FormBViewManager`, and unload cascades.
- **`PackageCoordinator` (`app/PackageCoordinator.{h,cpp}`) & `ConfirmationQueue` (`app/ConfirmationQueue.{h,cpp}`):**
  Package install/uninstall/upgrade confirmations (`basecamp.confirm_*`), publisher trust (`utils/InstallTrust.*`,
  `utils/PublisherKeyring.*`), `ViewPackageVerifier` pre-write checks, and serialized store execution via
  `app/lcn/StoreOrder.{h,cpp}` and `app/lcn/UninstallOrder.{h,cpp}`.
- **`OfflineCatalogueController` (`app/OfflineCatalogueController.{h,cpp}`) & `OfflineCatalogue` (`app/lcn/OfflineCatalogue.{h,cpp}`):** The
  settings' "Offline catalogue" [G1479]: checks a folder with `lcn-pkg` in a private copy, asks by `dialogs/TrustedCatalogueDialog`, then
  objects, publisher's key and list, in this order, with the way back. Nothing else changes meanwhile.
- **`ConsentPromptService` (`app/lcn/ConsentPromptService.{h,cpp}`):** Serves `consent_prompt` from local backends
  using window-modal Qt Widgets dialogs (`app/dialogs/ConsentPromptDialog.{h,cpp}`, `app/dialogs/SecretInputWidget.{h,cpp}`,
  `lcn/qt/TrustedDialog.h`) with bounded queues (1/caller, 16 global), foreground-first S2 queuing, 3-refusal/60 s ->
  30 s cooldown, and `secure_zero` erasure.
- **`IntentsModuleHost` (`app/intents/IntentsModuleHost.{h,cpp}`) & `IntentsEventFeed`:** Claims `intents_module`,
  observes `intent_requested_event` / `intent_resolved_event` (15 s fallback poll of `list_pending_intents`), gates
  interruptions via `--intents-attention`, and dispatches choosers (`IntentChooserQueue`) and shell intents
  (`ShellIntents`).
- **`DefaultApps` (`app/interfaces/DefaultApps.h`):** Single source of truth for the built-in installer app slots
  (`apps` -> `app_manager_ui`, `packages` -> `package_manager_ui`), their hoisted shell sections, and confirm-intent
  restrictions.

## QML Rules & Shared Assets

- **`src/Basecamp/Installer/`** mirrors `basecamp-installer-common`'s JavaScript (`import Basecamp.Installer`).
  Update upstream first, then run `scripts/sync-installer-common.sh`. Verified by the `installer-revisions` Nix check.
- **Design tokens:** All colors and sizes in `src/Basecamp/` must come from `Theme` (`logos-design-system`). Verified
  by the `theme-literals` check (documented exceptions live in `tests/theme-literals-allow.txt`).
- **View architecture:** Feature views under `src/Basecamp/<Feature>/` emit signals; backend calls live in
  `src/Basecamp/Shell/ContentViews.qml` and `src/Basecamp/Shell/OverlayDialogs.qml`.

## QML Inspector (MCP)

Build `logos-qt-mcp` once if using the QML Inspector MCP tools with `.#app-inspector`:

```bash
nix build .#logos-qt-mcp -o result-mcp
```

Prefer high-level tools (`qml_find_and_click`, `qml_find_by_type`, `qml_find_by_property`, `qml_list_interactive`,
`qml_screenshot`) before falling back to `qml_get_tree`.

## Documentation Map

- [ARCHITECTURE.md](ARCHITECTURE.md) — System architecture, Form A/B, Q5 view packaging, QML/View/Backend interfaces
- [TESTING.md](TESTING.md) — Full-stack launcher (`scripts/run-full-stack.sh`), manual setup steps, and test gates
- [README.md](README.md) — Quick start, CLI flags, builds, bundles, and bundled Q5 apps
- [docs/running-logos-core-nim.md](docs/running-logos-core-nim.md) — Full runbook (Managed/External/Remote, devnet & live Testnet)
- [docs/presentation-profile.md](docs/presentation-profile.md) — `qt-host.presentation.2` integration and platform limits
- [docs/app-to-app-intents.md](docs/app-to-app-intents.md) — `intents_module` presenter, `StoreOrder`, and `basecamp://` links
- [docs/project.md](docs/project.md) — Directory map, flake inputs, and verification matrix
- [docs/spec.md](docs/spec.md) — Product specification

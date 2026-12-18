# Decisions

This repository's rows of the decisions ledger. Planning copies them into logos-core-nim's
`docs/DECISIONS.md`, as for every repository. Labels:
- `[SPEC X l.n]`: the spec mandates the choice (logos-lips `6cac8335`, cited by line);
- `[Gn]`: a recorded decision;
- `IMPL`: this repository's default.

### G1202: The Linux floor, Ubuntu 26.04 first, by one version record in two files
- **Kind:** decision (the owner, 2026-12-17: "let's do, as an intermediate step, raise the minimum ubuntu
  version to 26.04. We'll drop it to 24.04 later") · **Specs:** none.
- **Why there is a floor:** Basecamp's process is built on logos-qt-host's nixpkgs, release-26.11 (its G1142,
  G1158), for Qt 6.12.1. The AppImage carries its libraries but takes glibc, libstdc++, libgcc_s, the GL
  drivers and a few more from the host, so the oldest Linux it runs on is the one whose glibc has every version
  the bundle asks for.
- **Decision:**
  - The Linux floor is **Ubuntu 26.04** (glibc 2.43), on x86-64 and aarch64. 24.04 is a later step, planned
    apart.
  - 26.11's glibc (2.44) gives a new version, `GLIBC_2.44`, to `cosh` and `sinh` and to nothing else, and keeps
    the older ones beside them (`GLIBC_2.2.5` on x86-64, `GLIBC_2.17` on aarch64), which are the only ones
    26.04's libm has. In the bundle, exactly two files ask for them at 2.44: `libQt6Qml.so.6.12.1` and
    `libsqlite3.so.3.54.1`.
  - Every Linux bundle goes through `nix/glibc-repoint.nix` (in `dirBundler`): in each file that asks libm for
    `cosh` and `sinh` at `GLIBC_2.44` and for nothing else at that version, the one version record is made to
    name the older version (its hash and its name offset; 5 bytes on x86-64). Nothing is rebuilt, so what ships
    is what Nix's tests ran, apart from that record. The step refuses any other file at `GLIBC_2.44`, and fails
    unless the files it changes are exactly the two on its written list and unless hostPkgs' libm defines both
    functions at the older version.
  - `glibc-gate` holds every ELF file of `bin-bundle-dir` to what the floor's own libraries define, as
    released: `GLIBC_2.*` ≤ 2.43, `GLIBCXX` ≤ 3.4.35, `CXXABI` ≤ 1.3.17, `GCC` ≤ 14.0.0 (16.0 on aarch64),
    only the `GLIBC_ABI_*` markers that libc has, no `GLIBC_PRIVATE`, and no version needs that only the
    dynamic section shows. `glibc-gate-negative` checks that it refuses each of its controls for its own reason.
  - `glibc-repoint-test` runs the step on 26.11's own `libsqlite3` and `libQt6Qml`, loads the changed files
    with the real loader (the bindings at the older version; a wrong hash refused), and on toy libraries
    against a stand-in libm for each refusal.
  - **The host's libraries are a written list,** `nix/host-libraries.txt` (Q1's leftovers plan §1, Fable's
    review of it): each name the bundle needs from the host, with its 26.04 package (and an architecture for the
    loader's), and the packages it opens or reads only at run time, which the clean VM's maps proved.
    `host-sonames-gate` holds `bin-bundle-dir` to the list both ways: a name some file needs (`DT_NEEDED`, or a
    program's interpreter) that the bundle carries nowhere the loader looks (`lib/`, or a folder the file's own
    `$ORIGIN` run path names) must be on the list, and every name on it must be needed. Only a file whose real
    path is in the bundle carries or holds a name. A library held where the loader does not look, a run path
    that leaves the bundle, a link that leaves it and an interpreter that is not the architecture's loader are
    findings too. `host-sonames-gate-negative` has seven controls, the last three on files made with patchelf. CI's `linux-floor` installs the list's packages, and
    `linux-floor-check.sh` (check 6) finds each name on the runner with `ldconfig` and its package with
    `dpkg -S`. The README's list of host libraries names exactly the list's packages.
  - CI's `linux-floor` job starts the AppImage it builds on GitHub's Ubuntu 26.04 runners, x86-64 and arm64
    (`scripts/linux-floor-check.sh`), and `release` waits for it. Once `build-appimage` is repaired, the job is
    to test the AppImage that job uploads, which `release` publishes.
  - `doctests.yml`'s run job is set to `ubuntu-26.04` too, for when its bundle is back: `bin-bundle-dir-inspector`
    has not been in the flake since 9f7b6dc4. When it returns, it must go through `dirBundler`, or it asks for
    2.44.
- **Measured** (q1 item 5 plan draft 4, Fable's reviews of drafts 3 and 4): a clean Ubuntu 26.04 with only its
  released packages, and a 26.04.1 desktop host with its updates, both x86-64: the changed AppImage starts
  offscreen, under X and, as the file itself, under Wayland with one app's view open in its sandbox; the
  unchanged one is refused at load on `GLIBC_2.44` from exactly those two files. Ubuntu 26.04's arm64
  libraries were read from its packages: libm has `cosh` and `sinh` at `GLIBC_2.17` only.
- **Limits:**
  - What Qt and Mesa open by name at run time (`dlopen`: `libGL.so.1`, Mesa's drivers) and fontconfig's files
    are on the list as run-time packages from the VM's maps; no `DT_NEEDED` shows them, so the gate cannot.
  - The list's aarch64 lines are the x86-64 names with aarch64's loader: CI's first arm64 run proves them.
  - App packages (LGX) are not bundled here. An app library built on 26.11 that calls `cosh` or `sinh` would
    ask for 2.44 too; the package builder (on 25.11 today) is to refuse an app library that needs more than
    Basecamp's floor before it moves.
  - Libraries without symbol versions (harfbuzz, fontconfig) are outside the gate; only the start on the floor
    sees a function missing from them.
- **Status:** built. The README's line waits for the first green `linux-floor` run on both runners.

### G1260: `basecamp_shell` Logos module identity, contract split, and protected deployment configuration
- **Kind:** decision (Phase 5 B1-A; `tier5-plans/b1-shell-module-plan.md`, `b1-shell-module-plan-review.md` `B1-C1`).
- **Decision:**
  - Module name is `basecamp_shell` (`libbasecamp_shell.{so,dylib}`, `trusted-native.list`, `host_program_assignments`), running inside `lcn-qt-host` under the non-reserved instance ID `"shell"` (omitting `target_instance` on D1's `"surface"` channel so `target_module: "basecamp_shell"` resolves cleanly).
  - `libbasecamp_shell.so` hosts the real Basecamp `Window`, `MainUIBackend`, `ShellHostAdapter`, `TrustedDialogsController`, `plugins/main_ui/main_ui.so` (`mainUIPluginShell`), `LcnCoreRuntime` (`ExternalLocal`), `LinkUrlInbox` / `LinkRequestCoordinator`, and `FormAViewManager` / `FormASurfaceHost`.
  - Linux `packages.${system}.{app,appDistributed,bin-bundle-dir,bin-appimage}` are cut over to Stage B1-A (`nix/app-b1.nix`), while Stage-2 is preserved as `packages.${system}.app-stage2` (and macOS remains on Stage-2 until Stage B1-B).
  - Contracts are split cleanly across `contracts/basecamp_shell.cddl` (primary), `contracts/basecamp_shell_link.cddl` (`open_link`, `wait_window`), and `logos-ui-contracts`'s `consent_prompt.cddl`, with zero hand-typed roots (verified by `generated-current` via `scripts/regen-contracts.sh`).
  - Deployment configuration (`contracts/basecamp_shell_config.cddl`, `basecamp_shell_config.config`) is startup-only with no `default_artifact` and no `live_reconfiguration`, carrying `pm_state_dir` (`B1-C6`), socket paths, and node mode.
- **Status:** built (Stage B1-A Linux).

### G1261: Single-image `LcnQt::guard_widgets` and `Logos::DesignSystem` for `libbasecamp_shell`
- **Kind:** decision (`Q2-C1`, `B2-C2`).
- **Decision:**
  - `libbasecamp_shell` links `LcnQt::guard_headers` ONLY — never `LcnQt::guard`, `LcnQt::guard_widgets`, or `Logos::DesignSystem`. All trusted-dialog and channel operations route through `lcn_trusted_qt_host_v1()` dynamically exported by `lcn-qt-host`; init fails closed if the table is NULL, wrong version, or lacks `trust_dialog`.
  - Enforced by `nix/shell-single-image-gate.nix` (`shell-single-image-gate` on `app`, `shell-single-image-gate-bundle` on `bin-bundle-dir`, and `shell-single-image-gate-negative`, `NC-B1-1`), which checks `libbasecamp_shell` defines zero `LcnQt::guard*` and zero `Logos::DesignSystem`, `plugins/main_ui/main_ui.so` defines zero `Logos::DesignSystem`, `lcn-qt-view-host` is a native ELF linking `libQt6Quick` and ZERO `libQt6(Quick)?Widgets`, and live `b3sum` of `libbasecamp_shell` matches both `bin/trusted-native.list` and `share/logos-basecamp/shell-digest.json` (with a planted 1-byte tamper negative control).
  - `src/CMakeLists.txt` exposes `BASECAMP_LINK_DESIGN_SYSTEM` (`OFF` in `main-ui-plugin-shell`) so `main_ui` shares `lcn-qt-host`'s single `Logos::DesignSystem` image cleanly.
- **Status:** built & verified.

### G1262: Shell QML `AllowedQtModules.h` compliance, Basic style, and empty `QML_IMPORT_PATH`
- **Kind:** decision (Phase 5 B1-A).
- **Decision:**
  - All `src/Basecamp/**/*.qml` files remain strictly within `AllowedQtModules.h` (`lcn/qt/qml_imports.hpp`), Basic style, with empty `QML_IMPORT_PATH`.
  - Enforced statically and at runtime by `tests/b1/tst_shell_qml_compliance.cpp` (`NC-B1-8`), proving `lcn::qt::sandbox::refusedModulesInProcess(&viewEngine)` is empty and a sandboxed view loads cleanly alongside shell engines.
- **Status:** built & verified.

### G1263: Migration of all 7 QML overlay decision dialogs to window-modal Qt Widgets `QDialog`s
- **Kind:** decision (`O15`, `G1109`, `SPEC BCP l.386-387`).
- **Decision:**
  - Removed all 7 QML decision dialogs from `src/Basecamp/Shell/OverlayDialogs.qml` (leaving only non-interactive `linkFailedToast` and `sidebarTip`).
  - Replaced them with window-modal (`Qt::WindowModal`), non-blocking (`open()`, never `exec()`), `WA_DeleteOnClose = false`, Cancel-default Qt Widgets dialogs in `app/dialogs/` (`TrustedInstallDialog`, `TrustedUninstallDialog`, `TrustedIntentChooserDialog`, `TrustedApprovalDialog`, `TrustedNoticeDialog`, `ConsentPromptDialog`) routed through `TrustedDialogUtil` -> `trust_dialog`.
  - Untrusted app/publisher text is rendered strictly with `Qt::PlainText` + `Qt::NoTextInteraction` separated from authenticated identifiers. Verified by `tests/b1/tst_trusted_dialogs.cpp` (`NC-B1-7`).
- **Status:** built & verified.

### G1264: `consent_prompt` provider and custom undo-free `SecretInputWidget`
- **Kind:** decision (`CONSENT-PROMPT.md` §2, `B1-C2`, `G1166`).
- **Decision:**
  - Implemented `logos::dialogs::SecretInputWidget` (`app/dialogs/SecretInputWidget.{h,cpp}`): a custom `QWidget` (not `QLineEdit`) with `lcnSecretField = true`, `Qt::ImhHiddenText | Qt::ImhSensitiveData | Qt::ImhNoPredictiveText`, masked bullets, zero undo history, and direct `std::vector<char>` buffer wiped with `logos::sdk::secure_zero`.
  - Implemented `logos::lcn::ConsentPromptService` (`app/lcn/ConsentPromptService.{h,cpp}`): fail-closed locality gate (`unavailable` when `m_localRuntimeId` is empty, `not-local` when `caller.runtimeId` is empty or differs from `m_localRuntimeId` or caller is a system service / remote mode), normative §2.2 UTF-8/control/BiDi/8-line validator, queue bounds (1 pending per caller, 16 global), foreground rule S2, 3-refusal-in-60s -> 30s cooldown, cancel & shutdown drain, and zero-sensitive logging (neither secret bytes nor `failure.code`/`failure.detail` logged).
  - Verified by `tests/b1/tst_consent_prompt.cpp` (`NC-B1-6`, `NC-B1A-R4`).
- **Status:** built & verified.

### G1265: Stage B1-A Linux Form A embedding via `LcnQt::embed` and C2 `"surface"` channel
- **Kind:** decision (Phase 5 B1-A).
- **Decision:**
  - `logos::views::FormAViewManager` (`app/views/FormAViewManager.{h,cpp}`) wraps `LcnQt::embed`'s `FormACompositor`, `FormAChannelHost`, and `FormAFileService` over `lcn_trusted_qt_host_v1::register_channel_handler` and `register_trusted_dialog_observer`.
  - Opening any trusted Widgets dialog immediately flips `FormACompositor::isTrustedDialogOpen()` to `true`, revoking Wayland keyboard focus from embedded views (`NC-B1-7`).
  - Unresponsive views surface a non-blocking "Stop App" banner calling async `stop_module` (never killing view processes directly).
- **Status:** built & verified.

### G1267: Pre-write installer verification (`ViewPackageVerifier`, `B1-C6`)
- **Kind:** decision (Phase 5 B1-A, `B1-C6`, `SPEC CONFIGURATION l.134`).
- **Decision:**
  - `logos::lcn::ViewPackageVerifier` (`app/lcn/ViewPackageVerifier.{h,cpp}`) is wired into `LcnCoreRuntime::storeOps()` (`StoreOrder`) and runs BEFORE any protected `logosd` write (`set-package-pin`, `configure-module-install`, `create_module`).
  - Fails closed if `opts.qtViewConfigSchemaRoot` or `opts.qtViewConfigSubtreeRoot` is zero (`NC-B1A-R7`).
  - Reads `<pm_state_dir>/install/index` (matching `logos_core/pm/installed.cddl`), `r/<rid>/m/record.<generation>` (verifying `record` / `manifest_commitment` matches `InstallPlan.approved` BEFORE reading `r/<rid>/a/`), and `r/<rid>/m/manifest.cbor` using `O_NOFOLLOW`.
  - Verifies every view module is consumer-only (rejecting non-array or non-empty `implements`), declares `configuration.root == "qt_view.config"` with valid `[SPEC PM §4]` / `[Q5-C1]` 4-key `schema_commitment` (and matching 32-byte `schema_subtree_root` if a 5th key is present, rejecting unknown keys), has no `default_artifact` or non-bool/true `live_reconfiguration`, has zero `module-binary` inside `<view_module>/`, matches format-1 stub via `lcn_sc_check` + on-disk BLAKE3-256 (refusing `stub_format > 1` with an upgrade hint), and passes `lcn::view_kit::checkPaths`.
  - Verified by `tests/b1/tst_view_verifier.cpp` (`NC-B1-2`, `NC-B1-3`, `NC-B1A-R7`) and live Q5 install/uninstall/evil-stub rejection in `nix/b1-e2e-test.nix`.
- **Status:** built & verified.

### G1268: `D1` ordered `configure-module-install` / reverse `clear-module-install` & explicit CA policy (`B1-C3`)
- **Kind:** decision (Phase 5 B1-A, `B1-C1`, `B1-C3`).
- **Decision:**
  - Added `configureModuleInstall`, `clearModuleInstall`, `moduleInstallConfig`, and explicit `placement` on `setPackagePin` to `app/lcn/DaemonCtlClient.{h,cpp}`, wired live into `LcnCoreRuntime::storeOps()` (`StoreOrder`) and `LcnCoreRuntime::runUninstallJob()` (LIFO `UninstallOrder`), verified live in `nix/b1-e2e-test.nix`.
  - `launcher/DaemonConfigBuilder.{h,cpp}` omits `dc.ui_views`, sets `permissions.profile = "logos-core-nim.permission-profile.v3"`, explicitly lists `"lcn_call"`, `"shell"`, and built-in reader backends in `package_manager.readers`, subscribes `"shell"` to canonical `logos.runtime_control.*` events including `"inventory_changed"`, writes explicit CA rules for `"shell"` and `intents_module` (including `method_root_invoke_intent` for `package_manager_ui_backend` and user app backends), omits plugin-hijack/view-widening env vars (`QT_QPA_PLATFORMTHEME`, `QT_PLUGIN_PATH`, `LCN_QT_QML_DIR`, `LCN_QT_PLUGINS_DIR`) from both `qt-host.env` and `logosd` `envp`, never retains `call_audit` commitments on `consent_prompt`, and grants `lcn_call` route/call access ONLY to `basecamp_shell_link` (`open_link`, `wait_window`), NEVER `consent_prompt` (`NC-B1-4`).
- **Status:** built & verified.

### G1269: Lightweight zero-Qt launcher, stdin-only `basecamp://` activation, and Managed-mode Quit (`B1-C5`)
- **Kind:** decision (Phase 5 B1-A, `B1-C5`).
- **Decision:**
  - `launcher/` builds a zero-Qt `LogosBasecamp` binary that resolves `libexec/logos-core/logos-module-host`, supports full §7.1 CLI flags (`--new-instance`, `--uri`, `--intents-attention`, `--node-mode`, `--development-trust`, `--remote-*`, `--width`, `--height`, positional URLs), verifies `libbasecamp_shell` BLAKE3-256 against `share/logos-basecamp/shell-digest.json`, writes temp files exclusively (`O_CREAT | O_EXCL | O_NOFOLLOW | O_CLOEXEC`) inside `0700` `userDir`/`sessionDir`, initializes/starts `logosd` in Managed mode, calls `wait_window`, delivers `basecamp://` links via `logosctl call basecamp_shell --instance shell --contract <link_root> open_link url=@-` (strictly on stdin, never `argv`, verified by `tst_link_activation`, `NC-B1-5`), stays alive under FUSE `APPIMAGE` until daemon exit (and exits 0 immediately otherwise).
  - `basecamp_shell`'s `open_link` routes strictly through `LinkUrlInbox` -> `LinkRequestCoordinator`, enforcing `docs/presentation-profile.md` §6 link admission (`"web": true` opt-in, untrusted requester, startup registry-load deadline, `linkFailedToast`).
  - Managed-mode Quit stops open views asynchronously then sends `shutdown_runtime` on `logosctl.sock` (`cancelAtClose = false`); External/Remote mode leaves `logosd` running and sends `stop_module("shell")`.
- **Status:** built & verified.

### G1270: Single-source shell digest writer (`scripts/write-shell-digest.py`) and Linux floor preservation (`B1` §13.2 #2)
- **Kind:** decision (Phase 5 B1-A, `G1202`).
- **Decision:**
  - `scripts/write-shell-digest.py` computes the BLAKE3-256 of `libbasecamp_shell` once and emits both `bin/trusted-native.list` (`basecamp_shell <hex>`) and `share/logos-basecamp/shell-digest.json` atomically; in `flake.nix`'s `dirBundler`, it is re-run AFTER all `patchelf` / `glibc-repoint.nix` passes, and `dirBundler` unwraps the B1-A ELFs (`LogosBasecamp`, `lcn-qt-host`, `lcn-qt-view-host`, `logosd`, `logosctl`) from `nix-bundle-dir`'s `#!/bin/sh` wrappers with `lib/qt-6 -> qt` for `HostPaths`; verified by `shell-single-image-gate` (`app`) and `shell-single-image-gate-bundle` (`bin-bundle-dir`).
  - `host_programs["qt-host"].env` forwards `LD_LIBRARY_PATH` on Linux while `host_programs["qt-view-host"]` omits `env` (zero forwarded variables; `logosd` rejects an explicit empty `env: []`), preserving `$ORIGIN` RPATH, `glibc-gate` (Ubuntu 26.04 glibc 2.43 floor), and `host-sonames-gate`.
- **Status:** built & verified (Stage B1-A Linux; Stage B1-B macOS Form B pending `Q4`/`D2`).

### G1271: Multi-module Q5 `StoreOrder`, `Option A2` `grant-provider-access`, Q5 `PackageCoordinator` discovery, and companion wiring (`B1A-R9`–`B1A-R11`)
- **Kind:** decision (Phase 5 B1-A, `B1A-R9`, `B1A-R10`, `B1A-R11`, `GPA-C1`–`GPA-C4`).
- **Decision:**
  - **Multi-module `StoreOrder` & LIFO `UninstallOrder` (`B1A-R9`):** Extended `StoreOrder` (`app/lcn/StoreOrder.{h,cpp}`) and `LcnCoreRuntime` (`app/lcn/LcnCoreRuntime.cpp`) so `merge-manifest` Q5 packages declaring both `<app>_backend` and `<app>_view` pin, create, configure (`D1` `configure-module-install` on view module(s) with explicit placement `"sandbox"` on Linux / `"process"` on macOS), grant, and LIFO-retire (`*_view` before `*_backend`) **all** declared modules.
  - **Dynamic CA grants (`Option A2` `grant-provider-access` + narrow offline `kind: "issue"`, `GPA-C1`–`GPA-C4`):**
    - Wired `DaemonCtlClient::grantProviderAccess` (`op: "grant-provider-access"` on `logosctl.sock`, `logos-co/logosd-nim` `7a7cb1b0` on `logos-core-nim` `v0.6.2` `ffd193b7`) to grant `<app>_view -> <app>_backend` (`actions: [discover, establish-route, renew-route, call, subscribe-event]`, `describe_provider: true`) cleanly indexed in `state/package-auto-grants.cbor` for dual consumer/provider revocation on uninstall.
    - Added narrow offline `kind: "issue"` rules for `lcn_call` (`S15`) in `launcher/DaemonConfigBuilder.cpp` for statically known companion contracts (`consent_prompt` pinned to `providers: { instances: ["shell"] }` with zero `commitment` retention and explicit deny-wins on system instances; `intents_module` non-confirmation requester methods pinned to `"intents"`), local route-lifecycle `allow` (`{close_route, establish_route, renew_route}` matching `logosd` S16 while keeping `describe_provider` per-provider), and separated `"shell"`'s `runtime-control` method scope (omitting `events` so `listCovers(none, none)` admits `list_modules`/`start_module`/`stop_module` `methodScope`) from its event scope and `module-execution` + `permission` rule.
    - Verified live in `nix/b1-e2e-test.nix` with a compiled+merged 2-module `b1_probe_app@1.0.0` (`libb1_probe_backend.so` + `b1_probe_view`), asserting `Main.qml` `Backend.ping({ echo: "form-a" })` -> `b1_probe_backend.stats` returns `{ pings: 1, last_echo: "form-a" }` over S1, plus planted negative control `NC-B1A-R9` proving `pings` stays `0` if `grant-provider-access` is omitted.
  - **Q5 `PackageCoordinator` discovery (`B1A-R10`):** `PackageCoordinator::loadFromLiveDaemon()` discovers installed Q5/B2 packages carrying a verified `<view_module>/view.cbor` (`ViewPackageVerifier::inspectVerifiedViewFolder` using `O_NOFOLLOW` + `lcn_view_kit_core`), joined with Runtime Control `list_modules`, tagging publisher `title` as `displayNameUntrusted: true` and pairing `<backend_module>` so `basecamp://app/<pkg>` opens through `MainUIBackend` -> `PluginLoader` -> `FormASurfaceHost`.
  - **Companion modules & Form A density (`B1A-R11`):** Wired staged `liblogos_https_fetch_module.so` (`instance: "https_fetch"`, `package_manager.storage` `"https"`) and `liblogos_intents_module.so` (`instance: "intents"`, `autoStart: true`, `spec.intentsPolicy`, live `IntentsModuleHost` over `"shell"`'s S1 `RouteSet`), and forwarded `ShellHostAdapter::setViewDensity` to `FormAViewManager::setDensity`. Built-in `preinstalledApps` UI apps cut over to Q5 view packages in Wave 3 (`B2`).
- **Status:** built & verified (Stage B1-A Linux).

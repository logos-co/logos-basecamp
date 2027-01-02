# Decisions

This repository's rows of the decisions ledger. Planning copies them into logos-core-nim's
`docs/DECISIONS.md`, as for every repository. Labels:
- `[SPEC X l.n]`: the spec mandates the choice (logos-lips `91b1e4cd`; earlier rows cite `6cac8335` by line);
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
    (`scripts/linux-floor-check.sh`), and `release` waits for it. It is the file of the job `appimage`, which `release`
    publishes. x86-64 is in the push level and arm64 in the nightly; a release has both (`ci/levels.py`).
  - `macos-start` does the same for the Mac at night and for a release: the archive of `macos-app` on a runner without Nix, started as a
    person starts it (`scripts/macos-app-check.py`). By hand the script runs without a screen and with a home folder of its own.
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
  - **Q5 `PackageCoordinator` discovery (`B1A-R10`):** `PackageCoordinator::takeInstalled()` discovers installed Q5/B2 packages carrying a verified `<view_module>/view.cbor` (`ViewPackageVerifier::inspectVerifiedViewFolder` using `O_NOFOLLOW` + `lcn_view_kit_core`), joined with Runtime Control `list_modules`, tagging publisher `title` as `displayNameUntrusted: true` and pairing `<backend_module>` so `basecamp://app/<pkg>` opens through `MainUIBackend` -> `PluginLoader` -> `FormASurfaceHost`.
  - **Companion modules & Form A density (`B1A-R11`):** Wired staged `liblogos_https_fetch_module.so` (`instance: "https_fetch"`, `package_manager.storage` `"https"`) and `liblogos_intents_module.so` (`instance: "intents"`, `autoStart: true`, `spec.intentsPolicy`, live `IntentsModuleHost` over `"shell"`'s S1 `RouteSet`), and forwarded `ShellHostAdapter::setViewDensity` to `FormAViewManager::setDensity`. Built-in `preinstalledApps` UI apps cut over to Q5 view packages in Wave 3 (`B2`).
    - **`https_fetch` starts with Basecamp and declares its contracts** (decision, planning, 2026-12-27; before, no app could be
      installed from a web address in a managed session, and no test saw it). The Package Manager asks for a route to the module and
      never starts it, so `autoStart` is true on every system. And `logosd` keeps a provider record only for a module that declares a
      contract, so the launcher takes `primary_contract` and `implements` from the module's own description,
      `logos_https_fetch_module.lcnbd`, which every package has beside the library. Without that file no session starts, as without
      the module's configuration declaration.
    - Basecamp needs the module for nothing else. If its library is missing, if it cannot start or if a rule of the person's forbids
      it, the session opens and apps come from the local store; only an install from a web address is refused. A module that crashed
      is started again by `logosd`. It opens no connection and looks up no name before somebody asks it for an address.
    - A session that an older package made gets both with the update. A rule and a permission that the person set on the module stay.
      The module has a state now, which moves with each update. Where the person does not let it run, that takes a core that can
      move a state twice without a start in between (core G1427): with one that cannot, the second such update does not open. So
      no release is made with such a core: `launcher-web-install-test` is red with it and says why. With a later core it is red
      until `launcher_renew.py` has `MOVES_AGAIN_UNRUN = True`, since that test leaves steps out without it, and the workflow's
      release job asks for it too.
    - Verified by `launcher-web-install-test`: five new sessions, each with an install right after the window is there.
- **Status:** built & verified (Stage B1-A Linux).

### G1280–G1284: Wave 3 lock & B1 integration of all 7 multi-module Q5 UI app `.lgx` packages (`B2-C1`–`B2-C5`)
- **Kind:** decision (Phase 5 B2 Wave 3, `B2-C1`, `B2-C2`, `B2-C4`, `B2-C5`, `D32`, `G1202`).
- **Decision:**
  - Locked all 7 ported `app-lgx` (`qt-host.presentation.1`) repositories in `flake.nix` + `flake.lock` with zero `--override-input` and zero local paths: `logos-storage-ui` (`2d505893`), `logos-chat-ui` (`eeef00e5`), `openmetrics-ui` (`fb7ca026`), `logos-blockchain-ui` (`adeca5f8`), `logos-delivery-demo` (`8a22488a`), `logos-package-manager-ui` (`98630bf1`), and `logos-app-manager-ui` (`f75f7fc5`).
  - Replaced Stage 2 `mkEmbeddedUiApp` staging in B1 `nix/app-b1.nix` with:
    1. `mkQ5BuiltInApp` staging the 2 built-in Q5 system apps (`package_manager_ui`, `app_manager_ui`) from their `app-lgx` outputs into `lib/logos-core/` (backend library + configuration declaration) and `share/logos-basecamp/builtins/<appId>/` (untouched format-1 view stub + `<view>/` copied symlink-preserving with `symlinks=True` / `cp -RP`, verified with `lcn-viewstub digest` + `logos-qml-check --view-dir`, plus `builtin.json`).
    2. All 7 signed multi-module Q5 `.lgx` archives staged in `share/logos-basecamp/preinstalled/`.
    3. Single-source contract descriptors `logos_package_manager.lcnbd` and `lcn_NS_storage_fetch.lcnbd` staged from `basecamp-installer-common`'s `clientHeaders` into `share/logos-basecamp/contracts/` (never hand-typed).
    4. Hard build assertion that ZERO legacy `basecamp-app.cbor` files exist in B1 `app` / `bin-bundle-dir`, while keeping legacy Stage 2 `app-stage2`, `unit-tests`, `live-daemon-test`, and `phase5-e2e-test` untouched and building green (`D32` / `P6-C7`).
  - Wired `launcher/main.cpp` and `launcher/DaemonConfigBuilder.{h,cpp}` to fail-closed verify every built-in format-1 view stub via `liblcn_stubcheck` (`lcn_sc_check`) BEFORE starting `logosd`, configure the 2 built-in Q5 views (`qt-view-host`, C2 `"surface"` channel to module `"basecamp_shell"` with omitted `target_instance` and `require_display: true`, `resource_folders`, `logos-core-nim.display` `h'a0'`), grant explicit `B2-C4` read-only `S22`-equivalent `logos_package_manager` (4 read methods + 1 event, zero write methods) and `lcn.storage_fetch` (`stat_object`, `read_object`) CA policy plus `package_manager.readers` and `intents` (`confirm_requesters`, `restricted_intents["basecamp.apps.launch"] = ["app_manager_ui_backend"]`), and discover verified built-in Q5 views in `app/PackageCoordinator.cpp` (`O_NOFOLLOW`).
  - Preserved untouched format-1 view stubs across Linux bundling (`dirBundler` restores `share/logos-basecamp/builtins/*/lib*.view.*` from `${drv}` after `nix-bundle-dir` + `glibc-repoint.nix` and exposes `lib/liblcn_qml_adapter.so -> ../libexec/lcn-qt-host/liblcn_qml_adapter.so` so `host-sonames-gate` and `glibc-gate` remain 100% green under `G1202` Ubuntu 26.04 glibc 2.43 floor).
- **Status:** built & verified (Linux Form A; macOS Form B runs in Stage B1-B once `D2` lands).

### G1285: Removal of `basecamp.sensitive.prompt` from B1 `basecamp_shell` (`O4`, `CONSENT-PROMPT.md` §4)
- **Kind:** decision (Phase 5 B2 Wave 3, `O4`, `B2-C3`).
- **Decision:**
  - Removed `app/lcn/SensitivePrompt.{h,cpp}` from `shell/CMakeLists.txt` and guarded `basecamp.sensitive.prompt` / `promptSensitive` / `SensitivePrompt` behind `#ifndef LOGOS_BASECAMP_SHELL_MODULE` in `app/ShellIntents.h`, `app/IntentRegistry.cpp`, `app/IntentBridgeAdapter.cpp`, and `app/MainUIBackend.cpp` so legacy Stage 2 `app-stage2` keeps compiling unchanged while B1 `basecamp_shell` carries zero `SensitivePrompt` symbols and zero `basecamp.sensitive.prompt` intent registration.
  - Enforced by `nix/shell-single-image-gate.nix` Check 6 (asserting zero `logos::lcn::SensitivePrompt::` symbols in `libbasecamp_shell`, zero `basecamp-app.cbor`, and byte-exact `lcn-viewstub digest` on all built-in view stubs) and `tests/b1/tst_consent_prompt.cpp` (`testNoSensitivePromptIntentInB1Shell`).
  - Added flushed `stderr` output of the non-sensitive `CONSENT-PROMPT.md` §2.8 audit line (`consent_prompt: runtime=... module=... instance=... purpose=... dialog_shown=...`; zero secret bytes, zero `failure.code`/`failure.detail`) in `ConsentPromptService::emitAudit` alongside `qInfo()`, ensuring audit lines are visible under `lcn-qt-host`'s `installViewLog()` filter.
  - Verified `basecamp_shell` holds ZERO grants to `delivery_demo_backend` or `rln_module`, and `delivery_demo_backend.unlock_keystore` routes live through `consent_prompt` on `basecamp_shell` (`dialog_shown=true`) while refusing remote mode (`G327`) without invoking `consent_prompt`.
- **Status:** built & verified (Linux Form A).

### G1286: B2 Wave 3 Linux Form A E2E matrix & planted negative controls (`NC-B2-1`–`NC-B2-5`)
- **Kind:** evidence (Phase 5 B2 Wave 3, `G1202`).
- **Decision:**
  - Added `nix/b2-e2e-test.nix` (`checks.x86_64-linux.b2-e2e-test`) exercising all 7 ported Q5 UI apps live in a single real `LogosBasecamp` B1 Linux Form A session: verifies all 7 preinstalled `.lgx` files and 2 built-in Q5 apps (`package_manager_ui`, `app_manager_ui` running in sandboxed `lcn-qt-view-host` with `NoNewPrivs=1`, `Seccomp=2`, zero `libQt6Widgets`, live S1 `<view> -> <backend>`, `shell -> intents_module`, and read-only `B2-C4` 4-method + 1-event `logos_package_manager` route, plus `lcn_call` `NOT_AUTHORISED` least-privilege check), installs all 5 user Q5 apps (`logos-storage-ui`, `logos-chat-ui`, `openmetrics-ui`, `logos-blockchain-ui`, `logos-delivery-demo`) via production `StoreOrder` + `ViewPackageVerifier` + `D1` `configure-module-install` + `Option A2` `grant-provider-access`, opens each via `basecamp://app/<pkg>` with live `get_view_state`, verifies live `G327` remote-mode refusal and live `O4` `delivery_demo_backend.unlock_keystore` -> `basecamp_shell` `consent_prompt` (`dialog_shown=true`) with zero `basecamp.sensitive.prompt` and zero shell grants to `delivery_demo`/`rln_module`, performs clean LIFO uninstall of all 5 apps, and shuts down with zero orphans.
  - All 30 `checks.x86_64-linux.*` (including `b1-unit-tests`, `b1-e2e-test`, `b2-e2e-test`, `glibc-gate`, `glibc-gate-negative`, `glibc-repoint-test`, `host-sonames-gate`, `host-sonames-gate-negative`, `shell-single-image-gate`, `shell-single-image-gate-bundle`, `shell-single-image-gate-negative`, `symbol-gate`, `link-gate`, `installer-revisions`, `bin-bundle-dir`, `bin-appimage`, `unit-tests`, `live-daemon-test`, `phase5-e2e-test`) and `packages.x86_64-linux.app-stage2` passed on `x86_64-linux` (Ubuntu 26.04, glibc 2.43).
  - Executed planted negative controls `NC-B2-1` (1-byte stub tamper rejected by `lcn-viewstub digest` and fail-closed `LogosBasecamp` `liblcn_stubcheck`), `NC-B2-2` (a–d: `QtQuick.Dialogs`/`FileDialog`, `logos.module`, `Popup.Window`, symlink + `.qmlc` caught by `logos-qml-check --view-dir`), `NC-B2-3` (a: re-adding `basecamp.sensitive.prompt` / `SensitivePrompt` fails `tst_consent_prompt` + `shell-single-image-gate` Check 6; b: disabling `ConsentPromptService` locality gate fails `tst_consent_prompt::testLocalityAndRemoteRefusal`), `NC-B2-4` (planted `Popup.Window` in `DebugPopup.qml` caught by `logos-qml-check --view-dir`; shipped `ViewTextArea` passes), and `NC-B2-5` (a: `lcn-view-kit stage --config-default` forbidden; b: `.so` inside view dir refused as `[resource]`; c: omitting `cardinality: "single"` in `requires` rejected by `lcn-pkg manifest build` at `/modules/0/requires/0`).
  - **Scope boundary:** macOS Form B E2E & negative-control verification runs in Stage B1-B once `D2` lands.
- **Status:** built & verified (Linux Form A; macOS Form B cut over in `G1272`–`G1274`).

### G1272: Stage B1-B macOS Form B shared host group `"ui"`, `D2` `DaemonCtlClient`, and AppKit launcher
- **Kind:** decision (Phase 5 B1-B, `D2`, `b1-shell-module-plan.md`, `b2-wave3-integration-code-review.md` §3).
- **Decision:**
  - Extended `app/lcn/DaemonCtlClient.{h,cpp}` with all 5 `D2` group control operations matching `logosd-nim` `ctl.cddl`: `admit-group-member`, `remove-group-member`, `stop-group`, `host-groups`, and `clear-group-quarantine`.
  - Updated `launcher/DaemonConfigBuilder.{h,cpp}` to emit Form B `host_groups: [{ name: "ui", placement: "process", program: "qt-host", bootstrap_member: "shell", allow_solo_fallback: false, allow_runtime_admission: <pm.allowRuntimePins>, controls: ["host-ambient"], members: [{ module: "basecamp_shell", bootstrap_digest: <shellDigest> }, <built-in views>], recovery: { mode: "bootstrap-only" } }]` on macOS (`!spec.isLinux` / `spec.useFormBGroup`), fix `!spec.isLinux` built-in Q5 views (zero `host_channels`, zero `qt-view-host`, `process` + `qt-host` + `resource_folders` + `host-ambient`), set `disclaim_responsibility: true` on macOS, switch `permissions.profile` to `v2` on non-Linux, and add `host_groups: ["ui"]` to `"shell"`'s CA `module-execution` rule (`D2-C1`).
  - Added `launcher/macos_launcher.{h,mm}` (AppKit cold-start `kAEGetURL` capture, `-psn_*` filtering, `NSAlert` startup-failure dialog, clean launcher exit), resolved `Contents/Resources/shell-digest.json` and `Contents/Resources/share/` (`B1B-R3a`) inside `.app`, added `--relaunch-ui-group` detached relaunch mode (taken out again by G1474; `B1B-R4`: polls `host-groups("ui")` until `!host_alive`, starts `"shell"`, calls `wait_window`, and delivers optional `basecamp://app/<pkg>` on stdin), and applied `b2-wave3-integration-code-review.md` §3 polish in `launcher/main.cpp` (non-throwing `fs::canonical(..., ec)` + fail-closed startup diagnostics on unreadable `logos_package_manager.lcnbd` / `lcn_NS_storage_fetch.lcnbd`).
- **Status:** built & verified (`tst_link_activation` Form B/D2 wire & `--relaunch-ui-group` suite + planted negative control NC 2 + `clang++ -x objective-c++ -fsyntax-only -fobjc-arc` on `macos_launcher.mm`).

### G1273: Stage B1-B `TrustedWindowShareDialog`, `FormBViewManager`, `FormBSurfaceHost`, and `stop-group("ui")` Quit
- **Changed by G1476 (2026-12-28):** the trust question and its dialog are gone. The install is the consent.
- **Kind:** decision (Phase 5 B1-B, `Q4-C1`, `G1109`, `G1263`, `G1266`).
- **Decision:**
  - Added `app/dialogs/TrustedWindowShareDialog.{h,cpp}`: window-modal Qt Widgets dialog (`Qt::WindowModal`, `open()`, Cancel default, `configureTrustedDialog` -> `lcn::qt::trustDialog`, authenticated identity separated from `Qt::PlainText`/`Qt::NoTextInteraction` untrusted app title) explaining shared-window/shared-process trust before admitting a third-party view into group `"ui"`.
  - Added `app/views/FormBViewManager.{h,cpp}` wrapping `logos-qt-host`'s cross-platform `LcnQt::embed::FormBEmbedder` (`lcn_form_b_host_v1`), started synchronously inside `_basecamp_shell_init` (`Q4-C1`), handling replayed surfaces, synchronous `G1109` `viewWithdrawing` -> `viewSurfaceUnmounted` + RAII hold release before returning, active-view focus, density propagation, and `quitRequested` interception.
  - Wired `FormBSurfaceHost` in `shell/BasecampShellModule.cpp` (queries `host-groups("ui")`, refuses unadmitted third-party views until approved via `TrustedWindowShareDialog` -> `admit-group-member`, spawns detached `LogosBasecamp --relaunch-ui-group` BEFORE calling `stop-group("ui")` on `restart_required` per `B1B-R4`), strict `D2` LIFO `remove-group-member` BEFORE `clear-module-install` in `LcnCoreRuntime::runUninstallJob()`, `#ifdef Q_OS_MAC` Form B `configureInstall` (`qt-host` + `resource_folder` + `host-ambient`, zero `host_channels`), and `B1-C5` / `B1B-R1` Quit routing via `ShellRuntimeAdapter::requestQuit()` -> `selectQuitAction()` / `executeQuitAction()` (stops open non-bootstrap views first in both Form A and Form B; Managed mode calls `shutdown_runtime` directly without killing `lcn-qt-host` via `stop-group("ui")` first, preventing orphan `logosd`; External/Remote Form B calls `stop-group("ui")` with `--force` escalation fallback while leaving `logosd` running).
  - Verified by `tests/b1/tst_form_b_trusted_dialog.cpp` (`NC-B1-9` keyboard/shortcut isolation, `FormBViewManager` replay & synchronous `G1109` withdraw, Managed vs External Form B Quit wire tests `B1B-R1`, plus planted negative controls NC 1 & NC 4).
- **Status:** built & verified (cross-platform unit tests on `x86_64-linux`).

### G1274: Stage B1-B macOS `.app` cutover, sign-hash-write-sign ordering, and upstream input alignment
- **Kind:** decision (Phase 5 B1-B, `G1222`, `G1270`).
- **Decision:**
  - Extended `scripts/write-shell-digest.py` with `--embedder-module-out` (`basecamp_shell\n`, `G1222`), cut over macOS `app`, `appDistributed`, `bin-macos-app`, and `shell-single-image-gate*` in `flake.nix` + `nix/app-b1.nix` (omitting `lcn-qt-view-host` on Darwin; staging full `Contents/Resources/share/` with untouched format-1 `.view.dylib` stubs + `Contents/PlugIns -> Resources/qt/plugins` symlink; rewriting `@loader_path/...` -> `@rpath/` on `Contents/lib/logos-core/*.dylib` and asserting zero `@loader_path/` and `@rpath/liblcn_qml_adapter.dylib`; ad-hoc sign-hash-write-sign ordering with `LogosBasecamp.entitlements` on `lcn-qt-host` & `logos_host.entitlements` on `logos-module-host`, followed by `write-shell-digest.py`, outer `.app` re-sign, `codesign --verify --deep --strict`, and `grep -qx "basecamp_shell $actualShellB3"` per `B1B-R2`/`B1B-R3`), and updated `scripts/sign-and-notarize.sh` to enforce the same strict **sign `libbasecamp_shell.dylib` -> `write-shell-digest.py` -> sign `.app` bundle** ordering + `Resources/share` lookup + live `b3sum` seal verification.
  - Added `logos-qt-host.inputs.logos-core-nim.follows = "logos-core-nim"` in `flake.nix` (`b1a-shell-module-code-review.md`) so `logos-core-nim`, `logos-qt-host`, and `logosd-nim` (`D2`) share one exact post-`C3` `carrier.cddl` digest.
  - **Untested platform gap (explicitly recorded per Rule 5):** Because the local macOS build host `/` has < 27 GiB free (below the workspace disk floor), `nix build .#bin-macos-app` and live macOS Form B E2E were NOT run locally and must be verified on the macOS CI runner (`aarch64-darwin`). All 28 Linux checks, cross-platform Form B/D2 unit tests, and `clang++ -fsyntax-only` Objective-C++ checks ran green.
- **Status:** built & verified on Linux; `aarch64-darwin` `bin-macos-app` queued for macOS CI runner.

### G1320: Phase 6 `WS6-5` desktop `direct_static` multi-module C++20 co-link check (`P6-C8`)
- **Kind:** decision (Phase 6 `WS6-5`, `P6-C8`).
- **Decision:**
  - Added `BASECAMP_SHELL_BUILD_STATIC=ON` (`libbasecamp_shell_static.a` with `-DLOGOS_DIRECT_STATIC=1`) in `shell/CMakeLists.txt` + `nix/shell-module.nix`, and added `checks.x86_64-linux.direct-static-modules` (`nix/direct-static-check.nix`, `tests/direct_static/{CMakeLists.txt,tst_direct_static_modules.cpp}`).
  - Builds `-d:lcnDirectStaticOnly` `liblogos_runtime.so` via `logos-core-nim.lib.mkLiblogosRuntime`, audits `nm -D -u` for ZERO `dlopen`/`dlsym`/`dlvsym`/`posix_spawn*`/`fork`/`vfork`/`execve`/`execvp` imports (verified by planted negative control NC 3), asserts `NC-P6-10` refusal of `host_groups`, co-links two `logos-cpp-gen`-generated C++20 modules (`basecamp_shell_static` + `b1_probe_backend`) plus `direct_static_view` into one binary with zero symbol collisions, and executes live direct-transport RPCs (`b1_probe_backend.ping/stats` and `basecamp_shell.shell_status` returning `ready: true`).
  - Added `[G1320]` legacy notice to `qt-ios/README.md` noting `direct_static` supersedes legacy `qt-ios` dlopen packaging.
- **Status:** built & verified (`checks.x86_64-linux.direct-static-modules` green on `x86_64-linux`).

### G1321: Phase 6 `WS6-6` Stage R-A cleanup (`qml_host` / `view-host-sandbox` removal, `P6-C7` preserved)
- **Kind:** decision (Phase 6 `WS6-6`, `P6-C7`, `D32`).
- **Decision:**
  - Removed retired legacy Stage R-A artifacts superseded by `lcn-qt-view-host` (Linux Form A) and Form B group `"ui"` (macOS) following `logos-core-nim`'s removal of `view-host-sandbox`: deleted `app/qml_host/`, `app/ViewHostSandbox.cmake`, `nix/view-host-sandbox.nix`, `nix/wayland-isolation-test.nix`, `tests/wayland_isolation/`, `tests/host_control_frames_test.cpp`, and `view-host-sandbox-link`; simplified `app/views/ViewHostConfinement.cpp` to remove `#include <lcn/view_host_sandbox.h>`.
  - **Strictly preserved (`P6-C7` / `D32`):** Kept `ViewPairs.{h,cpp}`, `ViewConnection.{h,cpp}`, `BuiltInPairs.{h,cpp}`, `app/main.cpp`, `nix/app.nix`, and `app-stage2` intact and building green until Stage R-B.
- **Status:** built & verified (`app-stage2`, `unit-tests`, `live-daemon-test`, `phase5-e2e-test`, and all 28 Linux checks green).

### G1315–G1319: Phase 6 `WS6-4` Windows Form B `"ui"` Group, UCRT Bundle & NSIS Installer, `P6-C6` Peer SID Auth, `P6-C8` StoreOrder, & `O11` Unsandboxed Warning
- **Kind:** decision & evidence (Phase 6 `WS6-4`, `P6-C2`, `P6-C3`, `P6-C6`, `P6-C7`, `P6-C8`, `O11`, `G998`, `G1127`, `G1129`, `G1135`, `G1155`, `W1`).
- **Decision:**
  - **Windows Form B `"ui"` group & daemon config (`launcher/DaemonConfigBuilder.{h,cpp}`, `launcher/main.cpp`, `shell/BasecampShellModule.cpp`, `shell/CMakeLists.txt`):**
    - Enabled Form B (`"ui"` shared host group via `lcn-qt-host.exe --group`) on Windows (`_WIN32`) alongside macOS: `runtime.host_programs` defines `"qt-host"` (Windows environment allowlist, omitting macOS-only `disclaim_responsibility`) and explicit `"plain"` (`libexec/logos-core/logos-module-host.exe`) for unsandboxed backends (`G1127`), `permissions.profile = "v2"`, ZERO `host_channels` (`G1129`), ZERO `sandbox` placement (`G998`), and ZERO `logos-core-nim.display` (`G1135`).
    - Built `LogosBasecamp.exe` with `WIN32_EXECUTABLE ON` (GUI subsystem `0x0002`, zero console window flash) and `CREATE_NO_WINDOW` when spawning `logosd.exe` / `logosctl.exe`; wired `--relaunch-ui-group` parity (`B1B-R4`) and short default session directory (`%LOCALAPPDATA%\lcn-bc\s`) to stay well under `SOCKADDR_UN::sun_path` (108 bytes).
    - Resolved both `lcn_form_b_host_v1` and `lcn_trusted_qt_host_v1` via `GetProcAddress(GetModuleHandleW(nullptr), ...)` on `_WIN32`, and generated `basecamp_shell.def` from single-source `contracts/generated/basecamp_shell.map` in `shell/CMakeLists.txt` so `libbasecamp_shell.dll` exports the exact 11 `logos_basecamp_shell_*` PE symbols.
  - **`P6-C6` Windows `open_link` stdin-pipe delivery & race-free `AF_UNIX` peer SID authentication (`app/lcn/DaemonCtlClient.{h,cpp}`, `app/lcn/LcnCallClient.cpp`, `launcher/LinkDelivery.cpp`):**
    - Delivered `open_link` URLs strictly via Win32 anonymous stdin pipe (`CreatePipe` + `CreateProcessW` with `PROC_THREAD_ATTRIBUTE_HANDLE_LIST` and `CREATE_NO_WINDOW`, `url=@-`), NEVER in `lpCommandLine` / `argv`.
    - Authenticated every Windows `AF_UNIX` peer connection race-freely via `SIO_AF_UNIX_GETPEERPID` -> `OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE)` -> `OpenProcessToken` + `GetTokenInformation(TokenUser)` -> `EqualSid` against the current process's own SID -> `WaitForSingleObject(hPeer, 0) == WAIT_TIMEOUT` + PID re-check (`TRN-0358`). Handled Windows `afunix.sys`'s documented behavior of populating `peerPid` while leaving `bytesReturned == 0` (matching `logos-core-nim/src/logos_core/transport/io/sock_win.c:lcn_win_peer_pid`) and retrying briefly while `peerPid == 0` during server `accept()` dequeue.
    - Ported `app/lcn/ViewPackageVerifier.cpp` and `nix/view-kit-win32-checkpaths.cpp` to native Win32 reparse-point-refusing traversal (`FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS`, rejecting `FILE_ATTRIBUTE_REPARSE_POINT`).
  - **`P6-C8` Windows `StoreOrder` & `O11` Unsandboxed-Backend Warning (`app/lcn/StoreOrder.{h,cpp}`, `app/lcn/LcnCoreRuntime.cpp`, `app/dialogs/TrustedInstallDialog.{h,cpp}`, `app/dialogs/TrustedDialogsController.cpp`):**
    - Updated `LcnCoreRuntime` + `StoreOrder` on `Q_OS_WIN` to pin `"process"` placement (`G998`), configure both `<app>_backend` (`host_program: "plain"`, `host-ambient`) and `<app>_view` (`host_program: "qt-host"`, `resource_folder`, `host-ambient`), roll back partial `configureInstall` via `clearInstall` on failure, and preserve LIFO `removeGroupMember` before dual `clearModuleInstall` on uninstall.
    - Added `TrustedInstallDialogSpec::unsandboxedBackendNotice` (auto-enabled on `Q_OS_WIN` in `TrustedDialogsController`), rendering an authenticated plain-text warning frame (`trustedInstallWindowsUnsandboxedWarning`) strictly outside the untrusted publisher box and separating OS-enforced permissions (`fs-read`, `fs-write`, `net-outbound`, `net-listen`, `process-spawn`, `resource-limits`, `display`) into `"Manifest-declared permissions (NOT enforced on Windows — runs unsandboxed):"` while keeping Cancel as the default button.
  - **Windows UCRT cross-build, single-image `Logos::DesignSystem`, gates, NSIS installer, and CI (`nix/app-windows.nix`, `nix/windows-installer.nix`, `src/CMakeLists.txt`, `flake.nix`, `.github/workflows/build.yml`):**
    - Cross-built the full `x86_64-w64-mingw32` UCRT Form B stack via `logos-qt-host.lib.hostPkgsWindowsFor "x86_64-linux"` (`crossOverlays` pattern). Exported `Logos::DesignSystem` (`ThemeStore`/`ThemeManager`) alongside `lcn_form_b_host_v1` + `lcn_trusted_qt_host_v1` in `lcn-qt-host.exe` + `liblcn-qt-host.dll.a` so `plugins/main_ui/main_ui.dll` (`BASECAMP_LINK_DESIGN_SYSTEM=OFF`) resolves the single in-process `ThemeStore` directly from `lcn-qt-host.exe` with zero duplicate `Logos::DesignSystem` or `LcnQt::guard`.
    - Enforced `P6-C2` (`bin/trusted-native.list` + `bin/embedder-module` + `share/logos-basecamp/shell-digest.json` written post-staging by `scripts/write-shell-digest.py`) and `P6-C3` (`packages.x86_64-windows.ucrt-gate`: 155 PE binaries, zero `msvcrt.dll`, closed-set transitive PE imports for `bin/` and `libexec/logos-core/`, zero Qt/adapter DLLs in `libexec/logos-core/`, `lcn_qml_adapter.dll` strictly in `libexec/lcn-qt-host/`, GUI `0x2` on `LogosBasecamp.exe` & `lcn-qt-host.exe`, PE exports on `lcn-qt-host.exe` & `libbasecamp_shell.dll`, and exact `b3sum` equality) plus `packages.x86_64-windows.{symbol-gate,symbol-gate-negative,bin-bundle-dir,bin-installer,win-tests}`.
    - Added `-UNDEBUG` to `tests/b1/CMakeLists.txt` so `<cassert>` invariants are never stripped in Release builds.
    - Updated `.github/workflows/build.yml` `build-windows` (`timeout-minutes: 300`, running `ucrt-gate`, `symbol-gate`, `symbol-gate-negative`, `bin-installer`).
    - Strictly preserved Stage R-B hold (`P6-C7`: `ViewPairs`, `ViewConnection`, `BuiltInPairs`, `app-stage2`, `libbasecamp_view` untouched).
  - **Verification & planted negative controls (`tests/windows/run-basecamp-win-e2e.ps1`):**
    - Linux host cross-build & regression suite: `packages.x86_64-windows.{ucrt-gate,symbol-gate,symbol-gate-negative,bin-bundle-dir,bin-installer,win-tests}` and 10 Linux regression checks (`b1-unit-tests`, `direct-static-modules`, `shell-single-image-gate`, `b1-e2e-test`, `b2-e2e-test`, `glibc-gate`, `unit-tests`, `app-stage2`, `symbol-gate`, `symbol-gate-negative`) all passed.
    - Native Windows 11 execution: `tst_link_activation.exe` (8/8, including `P6-C6` live `SIO_AF_UNIX_GETPEERPID` + `EqualSid` self-pass & `S-1-1-0` mismatch refusal + `CreateProcessW`/`CreatePipe` stdin-only delivery), `tst_trusted_dialogs.exe` (2/2, including `O11`), `tst_form_b_trusted_dialog.exe` (4/4, including `B1B-R1` Managed vs External Quit wire over Windows `AF_UNIX`), live `LogosBasecamp.exe` -> `logosd.exe` (8/8 ready, `failed: []`) -> `lcn-qt-host.exe --group` (`"ui"` group `host_alive: true`, `basecamp_shell` ready, `B1-C1` `NOT_AUTHORISED` on ungranted `shell_status`, secondary-launch `open_link` exit 0, clean `daemon stop --wait` with zero orphan processes), and NSIS silent install/uninstall smoke all passed.
    - Planted negative controls all confirmed failing as expected and restored green: `NC-WS64-1` (`P6-C2` tampered `bin/trusted-native.list` rejected by both `ucrt-gate` and live Windows 11 `lcn-qt-host.exe`), `NC-WS64-2` (`P6-C3` planted `Qt6Core.dll` in `libexec/logos-core/` rejected by `ucrt-gate`), `NC-WS64-3` (`P6-C6` broken `EqualSid` fails `tst_link_activation.exe` on Windows 11 with `Assertion failed: !mismatchedAccepted`), and `NC-WS64-4` (`O11` omitted warning fails `tst_trusted_dialogs` with `Assertion 'warnBox != nullptr' failed`).
    - **NSIS in-use guard (`WS64-R1`, `nix/nsis/logos-basecamp.nsi`):** `RefuseIfRunning` checks all four executables that may be active (`bin\LogosBasecamp.exe`, `bin\lcn-qt-host.exe`, `bin\logosd.exe`, and `libexec\logos-core\logos-module-host.exe`) so installing or uninstalling over a live Form B session (after the launcher has exited) aborts cleanly without half-removing `$INSTDIR`. A program that is in use is asked for again for 8 seconds, for all four together, since one can be open for a moment after it has ended (Windows' telemetry service was seen to have `lcn-qt-host.exe` open for some 130 ms); then the message, or the log of a silent run, names it. Nothing is ended or removed.
    - **Bundled-modules & signing boundaries (`WS64-R2`, `W1` / `G1155`):** `packages.x86_64-windows.bin-bundle-dir` / `bin-installer` currently bundles the 8 core, daemon, and shell modules (`basecamp_shell`, `lcn_call`, `lcn_local_store`, `logos_package_manager`, `basecamp_view`, etc.); Windows ports and `windows-x86_64` `.lgx` builds of the external POSIX-only companion/UI-app repositories (`https-fetch-module`, `logos-intents-module`, `logos-module-builder`, and Q5 UI apps) remain tracked in those upstream module repositories. Unsigned Windows PE executables remain blocked on Windows 11 devices with Smart App Control enforced (`Evaluation` -> `On`) until Authenticode code signing is added in release engineering.
- **Status:** built & verified (cross-built on `x86_64-linux`, executed natively on Windows 11).

### G1330–G1331: 8th Q5 UI App (`logos-lez-wallet-ui` `v1.5.0`) Catalog Wiring & Linux Non-Wayland Form B Build (`CW-C1`–`CW-C4`, `LFB-C1`–`LFB-C4`)
- **Kind:** decision & evidence (`CW-C1`–`CW-C4`, `LFB-C1`–`LFB-C4`, `D2`, `O4`, `G1202`).
- **Decision:**
  - **8th Q5 UI app (`logos-lez-wallet-ui` `v1.5.0`, `CW-C1`–`CW-C4`):** Locked `dlipicar/logos-execution-zone-wallet-ui` (`logos-core-nim` -> `2db7d056`) in `flake.nix` + `flake.lock` with all 9 unified `follows` (zero duplicate SDK/core nodes), added `appLezWalletUiQ5` to `preinstalledQ5Apps` (7 -> 8 staged `.lgx` apps in `share/logos-basecamp/preinstalled/`), and upgraded `nix/b2-e2e-test.nix` (`b2-all8-q5-catalog`) to verify live install, `get_view_state`, `G327` remote refusal, live `O4` `consent_prompt` (`dialog_shown=true`) on both `lez_wallet_ui_backend` and `delivery_demo_backend`, and LIFO uninstall across all 8 apps.
  - **Linux non-Wayland Form B build (`LFB-C1`–`LFB-C4`):** Kept existing Linux Wayland multi-process Form A (`app` / `default`, `bin-bundle-dir`, `bin-appimage`) as default and added coexisting zero-Wayland Linux Form B outputs (`app-form-b`, `bin-bundle-dir-form-b`, `bin-appimage-form-b`, `apps.<linux>.app-form-b`) built on `logos-qt-host@90caf50a` (`lcn-qt-embed-form-b`, `-DLCN_EMBED_FORM_A_WAYLAND=OFF`):
    - **Split placement & D1 config (`LFB-C1`, `app/lcn/LcnCoreRuntime.cpp`):** Pins Q5 views to `"process"` (configured with `host_program: "qt-host"`, `resource_folder`, `host-ambient`, ZERO `host_channels`) while keeping UI backends `"sandbox"`-placed (`NoNewPrivs=1`, `Seccomp=2`, `permissions.profile: "v2"`).
    - **Zero-Wayland shell/launcher/bundle (`LFB-C2`, `LFB-C3`):** `BASECAMP_LINUX_FORM_B` (`-DLOGOS_LINUX_FORM_B=1`) compiles out `FormAViewManager`, `FormASurfaceHost`, `Qt6::WaylandCompositor`, `qtwayland`, and `lcn-qt-view-host`; strips `WAYLAND_DISPLAY` from `daemonEnvAllow` and `qtHostEnv` and suppresses ambient Wayland-only `QT_QPA_PLATFORM` without `xcb`/`offscreen` fallback; `dirBundlerFormB` strips Wayland QPA/GTK3 plugins and `libwayland-*` before `glibc-repoint.nix`. Enforced by `host-sonames-gate-form-b` (`nix/host-libraries-form-b.txt`: 299 ELF files, 22 host libs, zero `libwayland-client.so.0`), `no-wayland-gate-form-b` (zero `*wayland*` files + planted negative control rejecting Form A `bin-bundle-dir` with `unlisted libwayland-client.so.0`), `shell-single-image-gate-form-b`, `shell-single-image-gate-bundle-form-b`, `glibc-gate-form-b`, `symbol-gate-form-b`, and `link-gate-form-b`.
    - **Cross-platform Form B fixes caught by live `b2-form-b-e2e-test` (`LFB-C4`):**
      1. Fixed `launcher/LinkDelivery.cpp` (`relaunchUiGroup`) and warm-relaunch sibling `launcher/main.cpp:1504` to invoke `logosctl module start basecamp_shell --instance shell` (previously passed instance name `"shell"` as module name).
      2. Fixed `shell/ShellRuntimeAdapter.cpp` `get_self` decoding (`consumer.runtime_instance_id` per `[SPEC RUNTIME §9.3]`) and added fail-closed `getExecutionSummaryPackageAsync` (`[RUN-0994, RUN-0995]`), wired into `FormBSurfaceHost` so package-backed third-party views can never bypass `queryUiGroupAsync` / `TrustedWindowShareDialog` when `list_modules` omits `package`.
      3. Added canonical claimed-view app ID tracking across `FormASurfaceHost` and `FormBSurfaceHost` in `shell/BasecampShellModule.cpp` so `ConsentPromptService` foreground matching and tab-switch `setActiveView` align with `MainUIBackend::currentVisibleApp()`.
    - **Verification (`nix/b2-form-b-e2e-test.nix`):** Live 5-stage Linux Form B E2E verified all 8 Q5 apps (2 built-ins + 6 user apps) running in-process inside ONE `lcn-qt-host --group ui` PID with zero `lcn-qt-view-host`, zero `WAYLAND_DISPLAY`, sandboxed backends (`NoNewPrivs=1`, `Seccomp=2`), both runtime negative controls (FormBSurfaceHost refusing unadmitted `logos-lez-wallet-ui` on `open_link`, and `logosd` refusing `module start` before `--relaunch-ui-group`), live `LogosBasecamp --relaunch-ui-group`, live `G327` + `O4` `consent_prompt` (`dialog_shown=true`) on both `lez_wallet_ui_backend` and `delivery_demo_backend`, and clean LIFO uninstall with zero orphans.
- **Status:** built & verified (full `nix flake check` on `x86_64-linux` and `aarch64-darwin`, plus `x86_64-windows` derivation eval).

### G1332: Logos Core `513c8faa` Spec Upgrade (C ABI Rev 7 / RC v5 / IC v2, Admission Caller Rejection & PQ TLS Docs)
- **Kind:** decision & evidence (`tier5-plans/spec-upgrade-513c8faa-plan.md`, Phase 7).
- **Decision:**
  - Regenerated `contracts/generated/*` via `scripts/regen-contracts.sh` against `logos-sdk-common@76743146`, `logos-sdk-cpp@332b0df9`, and `logos-ui-contracts@f9d99ae5` (`LOGOS_C_MAPPING_REVISION = 7u`, `LOGOS_RUNTIME_CONTROL_VTABLE_ABI_VERSION = 5u` with `expected_rc_schema_root` check in `_MODULE_init()`, `LOGOS_INVOCATION_CONTEXT_ABI_VERSION = 2u` with union `logos_caller_view_t` and `accepts_admission_reference = false`, plus `logos_value_commitment_t`).
  - Added defense-in-depth rejection of `logos::sdk::CallerKind::Admission` in `shell/BasecampShellModule.cpp` (`prompt_secret`) and `app/lcn/ConsentPromptService.{h,cpp}` (`ConsentCallerIdentity::isAdmission` rejected with `not-local`), verified by `tests/b1/tst_consent_prompt.cpp` and a planted negative control (removing `caller.isAdmission` aborts `tst_consent_prompt` on line 165).
  - Updated `ARCHITECTURE.md` and `docs/presentation-profile.md` for post-quantum TLS 1.3 (`X25519MLKEM768` + `ML-DSA-65`) remote transport and the `513c8faa` spec pin.
  - Kept `flake.nix` and `flake.lock` clean of local paths until upstream `513c8faa` commits are pushed to GitHub; verified via `--override-input --no-write-lock-file` across all 19 upstream repositories (keeping `logos-view-module-runtime` at its locked `4db03cdabb` commit with overridden `logos-sdk-cpp@332b0df9`).
- **Verification:**
  - `x86_64-linux`: full `nix flake check` passed (**39/39** checks, including Form A & Form B `b2-*-e2e-test` across all 8 Q5 apps, `no-wayland-gate-form-b`, `direct-static-modules`, `glibc-gate*`, `host-sonames-gate*`, `bin-appimage*`).
  - `x86_64-windows` cross-build: **5/5** gates & outputs passed (`ucrt-gate` 155 PE binaries, `symbol-gate`, `symbol-gate-negative`, `win-tests`, `bin-installer` 58 MB).
  - `aarch64-darwin` (local Mac): full `nix flake check` passed (**21/21** checks, including `bin-macos-app`, `unit-tests` 70/70, `b1-unit-tests` 6/6, `live-daemon-test`, `phase5-e2e-test`), plus live macOS Form B `scripts/run-full-stack.sh --apps-only` smoke test (all 6 user Q5 apps verified, installed, admitted to group `ui`, relaunched via `--relaunch-ui-group`, and stopped cleanly).
- **Status:** built & verified. On 2026-12-29 `flake.nix` and `flake.lock` named the published revisions, with `logos-sdk-common@3ddf2b59`, `logos-sdk-cpp@2d1eb1b5`, `logos-core-nim@1460bb0b`, `logosd-nim@87df3d1f`, `logos-qt-host@41e477c8` and `logos-ui-contracts@35063335`.

### G1460: What no package of Basecamp may change
- **Kind:** decision (planning, 2026-12-26, after Fable's review of the session's renewal, C-2 and D-4) · **Specs:** none.
- **Why:** since a start renews the session of another package, an installed app, a person's setting and the launcher of
  another package go on to use what an earlier package gave them.
- **Decision.** These stay as they are in every package:
  - the names `qt-host`, `qt-view-host` and `resource_folder`, the group `ui` and the module `basecamp_shell`: an
    installed app's configuration and its admission name them;
  - the shape of `basecamp_shell_link`'s `wait_window` and `open_link`: the launcher of another package calls them in a
    session that runs. A changed one is a new method with a new name. `contracts/kept/` has the two as they were first,
    and `scripts/regen-contracts.sh` refuses a contract in which they differ;
  - the meaning of a key in the settings declaration of a built-in: a person's value is carried over by its key. A new
    meaning gets a new key. Under a key that takes an instance (`takesInstance` in `launcher/SessionRenewal.cpp`) a former
    name becomes the present one. A new key of that kind goes into that list.
- **Beside it, for what a person set on a built-in:** a key or a permission that the new package does not take is left out
  and named. The package's own value holds for a key. A permission is denied, and never replaced by the package's own. The
  session's mark keeps both for a later package that takes them.

### G1464: A person's folder with an accent or another script, on Windows
- **Kind:** decision (planning, 2026-12-27, after Fable's review, UN-1) · **Specs:** none.
- **What does not work yet.** On Windows, Basecamp does not come up for a person whose folder has an accent or letters of
  another script, such as `C:\Users\José Núñez`. The launcher itself starts there, and so does logosd, but no module that
  comes from a library loads. After a few seconds the launcher stops logosd and ends with "shell window did not become
  ready". A space in the name does no harm, and Linux and macOS are not concerned.
- **Why.** Windows gives a program its paths in the system's code page unless the program's manifest asks for UTF-8.
  Basecamp's own programs have that manifest (`launcher/Utf8Program.rc`). Five programs of core and logosd do not have it:
  `logosd.exe`, `logosctl.exe`, `logos-module-host.exe`, `logos_keyholder.exe` and `logos_remote.exe`.
- **Decision.**
  - No release of Basecamp for Windows while one of its programs lacks the manifest. `ucrt-gate-release` finds them and
    names them. The installer of a release version, which is one with a `VERSION` file, is not built without that gate, and
    a push to a release branch runs it too. The pre-release of Linux and macOS waits with it, since one job makes them all.
  - Between releases, `ucrt-gate` has the list of the five and is green. It is red for any other program without the
    manifest, and for one on the list that has it.
  - The package gets no manifest files beside the five programs. Core and logosd put theirs in, in their next rounds.
- **Verification:** `tests/windows/run-launcher-win.ps1` on Windows 11, with `-ManifestsBeside`, which puts such files there
  for the test: every row passes, for names with a space, an accent and Cyrillic letters. Without them, the package ends as
  said above for `José Núñez`, and all eight modules are ready in a plain folder.
- **Status:** built. Open until core's and logosd's programs have the manifest: then the list of `ucrt-gate` gets empty, and
  the same script passes without `-ManifestsBeside`.

### G1470: A rule of the person's that nobody can match, and an app that it could be for
- **Kind:** decision (planning, 2026-12-27, after Fable's review of the hold, HD-1 and HD-2) · **Specs:** none.
- **Why:** a rule names a contract by its root, and an app by the name of its module. Which app has that root stands in the session's list of apps
  (`known-apps.cbor`), and what the rules cover in the shell's facts (`own-changes-state.cbor`). In a package without the reader of
  `own-changes`, as the ones for Windows were before they had it, both decide whether an app that a rule forbids something stays closed. What an app
  writes into its own record must not decide it.
- **Decision.**
  - A new version of an app can give its contract another name, and no rule is for that name. So an app is held where another
    version of it, by package and key, has a contract under a name that a rule forbids something about, and the asked one has
    none of that name. That is so on every system, over each start, until the person changes the rule or takes it out. The
    window and `logs/launcher.log` name the rule, the former name and the present ones. The same package with another key is
    another app.
  - The version is in the app's own record too, so it does not decide either: a package that comes again under the same version
    with other modules or contracts is another entry of the list, and the former one stays.
  - A contract that has another name and the same root is not held: a rule names the root, so it goes on for that contract.
  - The same holds for a rule that forbids something and names a module of the app: as the one that asks, that is asked, that is
    started or stopped, or that Runtime Control is asked about. A rule that allows something holds nothing: without its name it
    gives the app less. Nor does a rule for a module of Basecamp's own or of the system.
  - Where the rule is about what the app does, the window and the log have the line with `--subject-package` in place of
    `--subject-module` too, to be copied: it goes on for each module of the package, also a renamed or an added one. The same with
    `--target-package`, where the rule is about starting or stopping the app. The line names the package without its key, since a
    deny with a key forbids less, and says that it is for another publisher's package of that name too. It is offered only where
    the launcher reads the person's line as the reader does: not with an option that comes twice, a colon or a tab. Then there is
    the hold with its words alone.
  - A rule on using the app has no such line. A provider's pattern names one contract, so no rule is for all that an app provides.
    There the window and the log say that such a rule is for what it names, and that a new version is to be looked at.
  - **The limits.** A version that keeps the module or the contract `chat` and adds `chat2` is not held: a rule is for
    that module or contract and no other. What `chat2` does is covered by a rule that names the package as its subject;
    what it provides is not. The shell says it: in the notice that also has the apps that are gone, on the page Permissions until a
    rule names the new one too, and once for each window in `logs/logosd.log`, there with the rule and the line for the package where
    there is one.
    An interface that an app implements is in no list, so a rule on an interface holds nothing back. A version without any contract is held as a renamed one is. Where the Package Manager's records
    cannot be read and only the module's name is known, a renamed version is seen at the next start.
  - Without a reader a rule is for the versions of a contract that it names. An app with another version is held, at each
    start, until the rule is taken out or given again for that version.
  - Facts that are there and cannot be read hold every app until the next start, which writes them again. That is so for
    those of a Basecamp that did not write down the modules. Facts that are not there hold what is installed in this run,
    as before.
  - The list may have 4 MiB, and one app in it 256 modules with names as long as the Package Manager takes them. What does
    not fit is not written, so the shell can always read again what it wrote. The oldest version that is gone goes first,
    but none with a contract or a module that a rule names.
  - A rule for a contract or a module that no app of the list has is named at each start in `logs/launcher.log`, a contract with
    its root. An app that is not in the list does not open while there is such a rule.
  - Where the list is there and cannot be used, and there is such a rule, Basecamp does not start. The message names the
    rule and both ways out.
- **Verification:** `tst_known_apps` and `tst_session_renewal` on Linux, macOS and Windows, `tst_own_rules_news` on Linux and
  macOS. With a real `logosd`: `launcher-own-rules-apps-test`, also that a rule with the package as its subject or its target covers a
  module that has another name, that the former covers one that comes while Basecamp runs, that Basecamp opens and says it when the app
  of such a rule is gone, and that a rule goes on for a contract that only has another name. `tst_own_rules_reader` takes each
  offered line through the reader and `logosctl` on Linux and macOS: it gives the same rule, with the package for the module.
- **Status:** built.

### G1471: What the Windows package has to hold for apps
- **Kind:** decision (planning, 2026-12-27) · **Specs:** none.
- **Why:** the launcher leaves out a built-in module that is not in the package, without a word. A package without the
  download module or a manager would come up and look right.
- **Decision.** The Windows package has `https_fetch_module`, `intents_module`, the App Manager and the Package Manager,
  built with the package's own compiler. `ucrt-gate` names each file that they need, with the digest of each manager's
  program, and the build fails without one. It fails also where `own-rules-reader.exe` is missing, one of `logosd`'s
  programs: without it no rule of the person's `own-changes` would hold.
- **Status:** built.

### G1472: Whose the session's files are, on Windows
- **Kind:** decision (planning, 2026-12-27, RM-1 of the review of the rules reader) · **Specs:** none.
- **Why:** Windows has no mode that says who may write to a file. A folder that others can write must not be made private
  without a word and then be trusted, since what they put there stays.
- **Decision.**
  - The launcher gives an access list to what it makes itself, with this account as the owner. An empty folder that others
    can write is made anew.
  - A folder with something in it that others can write, or that another account owns, is refused. The message has the
    options for another folder, and a line of four commands that copies what is in it into a folder of the person's own and
    ends at the first that fails: a folder that cannot be renamed, since a file in it is open, stays as it is. The line is
    shown and never run: only the person knows whose the things in it are. One that others may only read is narrowed,
    since nobody else can have written there.
  - The commands copy, and do not change owner and list where the things are: `icacls /T` goes through a link in the folder,
    with `/L` too, and changes what is behind it (tried on Windows 11). A copy leaves links out and the former folder as it
    was, needs no administrator, and is the person's own because the person makes it.
  - Not narrowed is a folder that the person names for Basecamp's data and that has other things in it. It is refused in the
    same way. A folder that Basecamp has used, 0.4 too, is known by what a start of it leaves there.
  - What was made is read back. A disk without access lists (exFAT, FAT32, some network folders) makes the folder and drops
    the list without a word: that disk is refused at the first start, and nothing stays there.
  - Of a session the top folder is looked at first, so a copied one is told of once.
  - Of a link both count: the link itself and what it leads to in the end. A link between the two is as a folder above.
  - The launcher and the shell read the two files of G1470 only where this account alone can change the file and its
    folder. SYSTEM, Administrators and TrustedInstaller are no others: they have every right on the computer anyway.
- **Verification:** `tst_launcher_parts` and `tst_own_rules_reader`, on Windows. The rows for a folder of another account need
  an administrator, those for rights that are refused need a usual account, the one for a disk without lists needs such a
  disk, and those for a link need a program that was not started over SSH: Windows lets none of these follow a link that a
  usual account made. The test says which it leaves out.
- **Status:** built.

### G1474: `logosd` starts the window again after an app was let into it
- **Kind:** decision (planning, 2026-12-28, after Fable's reading of the way; the same day for every system) · **Specs:** none. `logosd`'s part is
  in its `docs/DAEMON.md`.
- **Why:** an app that a person lets share the window is loaded when the window starts, so the window has to restart. A helper did
  it (`LogosBasecamp --relaunch-ui-group`): it waited until the group had no program and started the window. That failed in two ways, and the
  window closed and did not come back:
  - On Windows core ends all of a host's children with it, and the helper was a child of the window's own program.
  - On Linux and macOS the helper could be faster than `logosd`, which waited for the same moment, looking every 25 ms. On a busy computer
    `logosd` missed the short time without a program, and at its deadline it ended the new window by force.
- **Decision.**
  - The shell asks `logosd` to stop the group `ui` and to start its first member again (`stop-group` with `start_again`), first
    in the usual way and, if the window's program does not end, by force. `logosd` goes on when the asking window is gone.
  - The next window opens the app by itself. The one that ends leaves the app's name in the session's folder
    (`open-after-restart.cbor`), private to the account. The next one reads it once and removes it before it does anything, takes no
    name that is older than a minute, and does with it what a `basecamp://app/` link does: it opens an app that is installed and
    allowed, and is never a yes.
  - The dialog says before the yes, on every system, that the window closes and comes back, and what to do if it does not.
  - Where an app does not take the usual stop, `logosd` ends that request with an error, and other apps may have ended by then. So the shell
    asks by force after every answer that left the window's program running. If that is refused too, the window stays, the file goes, and the
    window says why and what to do. Where no answer comes, the window may still be stopped: the file stays, and the window says that.
  - It is the same on every system, and the helper is gone. So nobody but `logosd` starts the window here, and it does so once it has seen the
    old program end. Where the window gets no answer, nothing else would help: `logosd` does the restart without the caller, or does not run.
- **Limits.** Somebody who starts Basecamp by hand in the moment of the restart can still be faster than `logosd`'s look: `stop-group` waits
  for a group without a program, not for the end of the one that it stopped. The window closes once more then, and `logosd` starts it again,
  without the app: the window in between took the file.
  Whether the new window comes to the front is Windows' decision; the old one gives its right to do so away before it ends. With an
  older `logosd`, which does not know the option, the window stays and says so. Once the old window has ended nobody can say that the new one
  did not start: the notice before the restart did, and `logs/logosd.log` has the reason. Who then starts Basecamp by hand after more than
  a minute gets the window without the app, and opens it with one click.
- **Verification:**
  - `tst_known_apps` (the file: once, a minute, another's, another form) and `tst_link_activation` (the request and the answer), on Linux, macOS
    and Windows.
  - `intents-form-b-e2e-test`, a person's "Restart window" on Linux. A program that only notes its call stands in the launcher's place
    meanwhile, so the test is red with the former way in every run. With this one it was green in 20 of 20 runs on a computer that was kept busy or slow.
  - `launcher-own-rules-apps-test`, the restart with a real `logosd` and without the click, on macOS: red with the former way. The check of the
    flake on Linux has a package with a window for each app, and leaves the step out.
  - The same steps on Windows 11, with the package and a real `logosd`, but in a session without a desktop: keys that a program sent, no focus and
    no window in front. The run with a person's keyboard (`run-basecamp-win-apps.ps1`) follows.
- **Status:** built.

### G1476: Installing an app is the consent to run it in Basecamp's window
- **Kind:** decision (owner, 2026-12-28: the install of a package counts as the consent to run it; planning; Fable's
  review of the design) · **Specs:** none. The amendment on shared Module Hosts leaves the way of admission to the operator.
- **Replaces** the question "Trust this app to share Logos Basecamp's window?" of G1273, on macOS, Windows and Linux Form B. Linux Form A never had it.
- **Decision.**
  - The approved install gets a last step: it admits each view module of the package to the host group `ui`, with the signer and the
    manifest root that the sheet was about. `logosd` compares both with the package that is there. The step starts nothing. The install
    itself ends, and takes the package away again, if it came with another manifest or under another key than the sheet named.
  - If that step fails, the app is installed all the same, and the log has the reason. Opening the app admits it, without a question.
  - An install that fails before that step takes back all that it made, in the uninstall's order: instances, configuration, grants, pins, and the
    package if this install added it. It used to leave them, and every new try was refused. If something cannot be taken back, or a crash cut
    the install off, the message names the way out, which is to uninstall the app. It stands first, since an app gets 256 characters.
  - The shell keeps no list of its own. `logosd`'s and core's answers say what comes next (`shell/SharedWindowOpening.h`): the app is
    started, and joins the running window [core G1477]. If the window's program cannot take it, `logosd` says `restart_required` [its G1478]
    or core says that the program "predates the group's current definition", and a notice says that the window has to restart. It asks when,
    not whether the app is trusted. "Not now" is the default.
  - While another app is just leaving the window's program, core refuses a start for the moment. The shell asks again every half second for
    12 s, since an app has 10 s to leave. After that either the app opens, or core says that the program cannot take it.
  - An app that the restart was for gets an error and no second notice, until it starts or fails for another reason.
  - A start that the Module Loader ended is tried once more. Core answers such a start with the state `error` and no reason, so the shell
    reads the class `loader-realization-failed` from the list of modules. (A start that a new admission overtakes was the case it was made
    for. Core decides that one again by itself since G1477.)
  - The install sheet says what an app in the window's program can do, on macOS and Linux Form B. On Windows it said so already, of the whole
    app. Its words are fixed by the build and not by the package, and the sheet grows before a line of them is hidden.
    It also names the key that signed the inspected package, which only the former question did.
- **What keeps an app out of the window:** a deny rule of the person's, or uninstalling. `logosctl group remove` does not: opening the app admits it
  again, also by a link, and a member that the configuration lists cannot be removed at run time. Out of the group a view is a module like any
  other: `logosctl module start` runs it in a program of its own, outside the window. Basecamp starts it only as a member.
- **Condition for a release:** none that offers apps goes out without the new sheet. An app installed with `logosctl`, or by a build before this
  one, is admitted at its opening, and no sheet with these words was shown for it. No Basecamp on the new core has been released before.
- **Changed 2026-12-29, with core's G1477 and `logosd`'s G1478.** Before them an app that was new to a running window needed the restart, which
  closes the other open apps, and the notice said that this is needed once for each app.
- **Limits.** An app that has ended and could not leave the window's program keeps new apps out until the window restarts. With a `logosd` from
  before G1478 every app that is new to the window asks for the restart, as before.
- **Verification:** `store_order_test` (the order, a failing last step, a failure at each step before it), `tst_form_b_trusted_dialog`
  (every answer of the opening, the notice),
  `tst_trusted_dialogs` (the sheet's words, and that all of them show), `b2-form-b-e2e-test` (six installs admit six views and start none; a view
  that was taken out; six apps that are new to the running window open in it, and the open ones stay; the restart), `intents-form-b-e2e-test`
  (the same in a window with a person; a daemon that refuses; and "Not now" and "Restart window" with a daemon's answer that is changed on its
  way, since a real window takes the app), `launcher_own_rules_apps.py` (the same on macOS), `b1-e2e-test` (three installs
  that fail at three steps, and one that goes through after them).
- **Status:** built.

### G1479: Basecamp comes without apps, and they are in an offline catalogue
- **Kind:** decision (the owner, 2026-12-28: "all the apps listed there won't come built in with Basecamp. Basecamp is mostly an
  empty shell"; the form by planning, after Fable's review) · **Specs:** none.
- **Why:** the package carried eight signed `.lgx` files that nobody could install: each was signed with a key that its build threw away.
- **Decision.**
  - Basecamp's package has the App Manager and the Package Manager built in and no `.lgx`. `lcn-pkg` comes beside `logosctl`: the
    package needs it to read a catalogue before anything in it is trusted.
  - The offline catalogue is a folder: `catalog.cbor` and `objects/`, as `lcn-pkg repo-sync` writes them, and `README.txt` with the
    fingerprint of the publisher's key. Each app is one signed package with the variants of all systems.
  - Its parts are the unsigned stages of the apps, `staged/` in each app's `app-lgx`. Each system builds its own
    (`catalogue-stages`), and one machine joins and signs them (`make-catalogue`). One system alone works too.
  - Basecamp is built with one public key, `nix/catalogue/key.pub`. Today it is the test key, `test.pub`, whose private half is in the
    repository on purpose: everybody can sign with it. A release is not built with it: `release-key.sh` stops the package's build where
    there is a `VERSION` file, and the release job. The publisher's private key never enters a Nix build, whose inputs everybody on the
    machine can read.
  - The number of the catalogue's document is 2 where nothing else is said: a session begins with an empty catalogue of number 1.
  - The stages of all systems can come from one run of `.github/workflows/catalogue-stages.yml`. It signs nothing. A tag `catalogue-stages-*`
    starts it, which nobody pushes before the owner has agreed; GitHub has a button for a file only on the default branch.
  - Stages say in `COMMIT` what they were built from. `make-catalogue` refuses stages of different commits, stages without that file, and with
    a key that is not the test key a tree that was not committed. It prints the BLAKE3-256 of each unsigned `manifest.cbor`, and
    `make-catalogue --list` does that alone. Whoever has the key makes that list twice before signing, of the run's stages and of a build of
    their own, for the same systems in the same order. The two lists are compared whole: every line is the same, the first one too, which
    names the commit. The digests alone would also be equal for two commits that differ in something else.
  - What a cache answers is no build of their own: `nix build --rebuild` has to go to each app's backend and `app-lgx`, since
    `catalogue-stages` only joins what those made. Two builds of all six apps were equal on x86_64 Linux and on macOS (2026-12-28), but for
    the signature in the `.lgx`, which nothing here reads.
  - For aarch64 Linux only GitHub's runner builds, so nothing compares there. The key vouches for what that runner made, and also for the
    Logos cache that it reads, `public` and `ci`: what one of them has, the runner takes and does not build. The builds of every branch
    write into `ci`.
  - Step for the day when the publisher's own key takes the test key's place: its fingerprint goes into a second place as well, which the
    release job compares with `key.pub`. Until then one changed file changes whom Basecamp trusts.
- **Decision, the settings** ("Package Repositories", `app/lcn/OfflineCatalogue.*`). "Add an offline catalogue" asks for the folder, and then:
  - copies what the list names into a private folder of the session, and checks the copy alone, with Basecamp's own `lcn-pkg`: every object's
    digest, then every package's signature, and only by the built-in key. A name, a version or a number that the folder says counts for
    nothing before that;
  - refuses a package with the name of a part of Basecamp, a list with a lower version of an app that is offered now, and a session where
    the key's name belongs to another key;
  - shows one sheet (`TrustedCatalogueDialog`): the publisher, the fingerprint of the built-in key, every app's name, and that they are
    trusted from now on. With the test key it says that it is for tests. Before the yes nothing is written but the private copy: nothing in
    the store, the trust file or the list;
  - puts the objects into the store, trusts the key for these names, and makes the Package Manager use a list that Basecamp wrote itself. Its
    number is one more than the last. If the Package Manager does not take it, the list from before is in use again, and the page says so.
    The key stays trusted for these names then too;
  - keeps the new list where the Package Manager took it late, when nobody waited any more: it takes no lower number after that, so the list
    from before could not come back. `catalog.kept` says which one it took. The new one is pinned again, and it counts as added.
  - "Remove the catalogue" is an empty list with the next number. Installed apps go on, and the key stays trusted for its names. The page shows
    the `logosctl` command that takes it out, and says that these apps then no longer start. Whoever does that gets the key and the apps back by
    adding the catalogue again, with one yes to the sheet.
  - One change at a time: while a catalogue is added or removed no app is installed or uninstalled and the window keeps its session, and
    adding waits for an install that runs.
  - The field for a repository's address is gone until there is an online catalogue.
- **Limits.** Only this publisher's packages, and one catalogue in a session. Versions of installed apps are not changed. "A lower version" is
  lower than in the list that the Package Manager took last: after "Remove the catalogue", or after a list without the app, an older one is
  taken. It protects the list, and no app that is installed. The Windows package still carries
  the `.lgx` files of the two managers and has no `lcn-pkg`; its release is held by the release job alone. Two builds of a catalogue
  differ in their signatures, which have a random part.
- **Verification:** `catalogue-test` (the folder, two systems in one package, what is refused), `b2-e2e-test` and `b2-form-b-e2e-test`
  (the package has no `.lgx`, its own `lcn-pkg` reads the test catalogue, all six apps install from it and open), `offline_catalogue_test`
  and `offline_catalogue_controller_test` (every refusal, a full disk, the way back, an install that runs, another session),
  `tst_trusted_dialogs` (the sheet), `offline-catalogue-e2e-test` (the window's own button, sheet and answer on a session: added, an app
  installed and opened, a restart, removed, a list that the Package Manager does not take or takes late, and files that are gone).
- **Status:** built. The release's own key is not there yet. The App Manager's words for an empty list come with its `ff36945`, which the
  lock has. Of its QML tests, that App Manager runs only `tests/qml/startup`. The older ones, `tests/qml/tst_*.qml`, have not run since its
  `64f076a`, which moved the page and renamed its backend. Their rows have names that its backend does not send, and its page still reads
  some of them (`installType` for `can_uninstall`, `planInstallStage` for `install_stage`). The tests and the page are cured together, in its
  repository. Basecamp's own checks run none of these tests.

### G1480: Basecamp in a folder that others can change, on Windows
- **Kind:** decision (planning, 2026-12-28; Fable's review of the design) · **Specs:** none.
- **Why:** a new folder directly under `C:\`, and usually one on a second disk, lets every account that is signed in change what is in it.
  `logosd` runs no program that others could replace, so a Basecamp that was unpacked there did not start, and the message was about a
  setting ("runtime.host_programs qt-host is writable by its group or others"). The setup program let the person choose such a folder.
- **Decision.**
  - Who may change a file or folder is asked of the core's own functions, `lcn_win_check_program_file` and `lcn_win_check_ancestors` (the
    core's G744 and G1466). Launcher and setup program compile the core's C file from the source that the lock names, which is `logosd`'s too.
  - **Of the programs and the session this explains what `logosd` refuses a moment later.** The launcher asks with the names that it hands
    to `logosd`, before it runs another program of the package.
  - **Of the package's folders it is a rule of Basecamp's own,** since the core says that they "are the deployment's": the package's top folder and
    every folder above it may be changed by this account and the computer's administrators only. So two places are refused in which Basecamp
    could start before: a private package below an open folder, where whoever may rename that folder can put another package in its
    place, and a package behind a link. The message names the open folder, or the real one behind the link.
  - The folders above the person's data are asked as well. Nobody else can read or change the data there, but could take the folder away,
    or put an earlier one back. So a link above them is refused too, with the real folder's name: whoever can change the link could show
    Basecamp other data. The data's folder itself may be a link of the person's own (G1464); then the folders above its end are asked too,
    and the link has to name that end itself. If it leads on through a second link, whoever can change that one could let it lead elsewhere.
    So it is refused with the real folder's name. A letter that stands for a folder of another computer, or by `subst` for one of this one, is
    taken, since nobody but this account and the computer's administrators can change what it stands for. A short name of the kind
    `PROGRA~1` in the link is refused, and so is a way through a folder where a disk comes in, which is a link too.
    A folder of another computer is that computer's matter. All are asked once more after they are made.
  - A folder that carries a mark of another program (a reparse point that is no link) is refused for the package, the session, the data and the
    setup program. The core does not look into one, and whoever can change a folder can mark it, without any special right: so an open folder
    would pass by its mark.
  - `logosd` takes no session behind a link or on another computer, and no program that is a link or carries a mark. Basecamp says each of these in
    its own words.
  - OneDrive's folders are taken. They carry marks too, but Windows hid them from Basecamp's programs, and from a test program with and without
    Windows 10 in its manifest. Were they shown some day, such a folder would be refused with the words for a mark.
  - The setup program makes the folder that the person chose, and those missing above it, for this account, SYSTEM and Administrators from
    their first moment, and says on the folder page which ones it makes above. A folder that is there keeps its rights, which are the person's;
    if others can change it, another one has to be chosen. A silent run ends with exit code 3, and the reason is in
    `%TEMP%\Logos Basecamp setup.log`.
  - The uninstaller also removes the folders above that the setup program made, each only while nothing is in it.
  - What the launcher makes above the session or the data is this account's alone too.
  - Where Windows does not run the small program that the setup program asks, as on some managed computers, the usual folder is taken all the
    same, since Basecamp asks at every start. Another folder is not.
- **Limits.**
  - The place stands for what is in it, since unpacking and copying give each file the rights of the folder. A single file or folder that was moved
    in with open rights is found only if it is one of the programs; a library, `trusted-native.list` or a contract is not. Only this
    account or an administrator can bring that about.
  - A disk that comes in at a folder and has no letter is refused, since there is no name for it without that folder. `logosd` does not take a
    session there either. A name that begins with the disk's number and not with a letter is refused as well.
  - A setup program that was started with another account's password makes the folder for that account.
  - It is no protection from a launcher that was replaced.
  - A folder that is named through the network counts as another computer's, also when that name is this computer's own (`\\localhost\...`, or
    a letter for it). Nobody then asks whether other accounts of this computer can change it.
- **Verification:** on Windows 11, over SSH and so as an administrator: `tst_launcher_parts` (each place, by a link and by a letter of `subst` too,
  and what is made), `run-launcher-win.ps1` (copies of the package in a new folder directly under `C:\` and on a second disk, with a twin that
  starts for each refusal; red with the package before), `run-setup-win.ps1` (the setup program, silent, under a name of its own). Once by hand:
  the package, a session and data in a folder that Windows' Cloud Files API keeps, as OneDrive's. A usual account and the folder page of the
  setup program come with the live test on the desktop. Linux and macOS: the launcher's tests, for what it shares with them.
- **Status:** built.

### G1481: A commit that touches only tests, docs or CI builds no app
- **Kind:** decision (the owner, 2026-12-29: "Yes, change it"; planning's review of the design) · **Specs:** none.
- **Why:** each commit built the app and all its bundles again, since the whole repository was their source and the commit's id is compiled in.
  And each step of a bundle kept a whole copy of it in the Nix store.
- **Decision.**
  - `nix/sources.nix` lists what each part is built from. What is not listed is not there, so a file that is missed stops the build. The
    tests that build from the sources have a list too, without docs and CI. Those that run steps on a package take the steps' folder alone.
  - The checks run on a build that names no commit (`000...`, `pre-release-0000000`), and the packages that people get name theirs. In a
    tree with a `VERSION` file, a release's, the checks run on the very packages. The workflow refuses a release without the file, and
    `ci-workflows` holds that it does.
  - The id stays compiled in. In a file that is added last it would be one more place that a package can be changed in after its
    build, and one that the shell's digest and the signature on macOS have to cover.
  - A bundle is one step after `nix-bundle-dir`: Form B's stripping, the glibc record of G1202 and the seal. `unrepointed` is
    `nix-bundle-dir`'s own output.
- **Limits.** The checks' builds of all commits call themselves the same version. The launcher takes a package for another one
  (`anotherPackages`) if its version is another or any built-in module is, by its digest or its declaration. So with the checks' id, a
  development build in which only the launcher or `logosd` is another counts as the same version.
- **Verification:** `app-inputs` reads the derivations of the checks' builds and of all that they need: neither the whole repository nor a
  commit of Basecamp is in them, and each part's sources are. `package-gates` and `package-gates-form-b` run the gates over the packages, look for
  the right commit and version in each, and refuse the checks' id. They are no checks, or each commit would build the app again; the
  workflow builds the first.
- **Status:** built.

### G1482: Basecamp's window comes in front on Windows, by the launcher
- **Kind:** IMPL · **Specs:** none.
- **Why:** in the test by hand on Windows 11 the window came up behind the one that Basecamp had been started from, at both starts. Windows
  lets a program put a window in front when the person's last click or key led to that program: when it was started by the one in front,
  or is in front itself (Microsoft's `SetForegroundWindow`). The launcher is such a program. The window belongs to `lcn-qt-host`, which
  `logosd` starts, and `logosd` may have been running for days.
- **Decision.** The launcher waits until the window is there anyhow. Then it asks `logosd` which process has the shell (`host-groups`), looks
  for that process's window and puts it in front itself, out of the taskbar too. It does so at a fresh start and when Basecamp runs already.
  - So the right goes to no other program. Next would be `AllowSetForegroundWindow` for the window's process, which could then use
    the right at any time until the person's next click or key; and last, the same for every program (`ASFW_ANY`).
  - `logosd` has no part in it.
  - One older place gives the right to every program: the window's process itself, at the restart that a person asks for
    (`restartWindow()`, `shell/BasecampShellModule.cpp`). `logosd` starts the next window, so nobody knows its process number yet.
  - Whoever goes on in another window while Basecamp starts keeps that one in front. Windows refuses the launcher then, Basecamp's button in
    the taskbar flashes, and `launcher.log` says so.
  - A window that is hidden comes back first, by the launcher's link (G1483). The shell answers once it is there.
  - While Basecamp asks something, its main window takes no keys: Qt disables it. The launcher then puts the question in front. With the main
    window in front the person sees both, and the keys go to nobody until a click in the question. When the link to the shell could not be
    delivered and the window is in the taskbar, the launcher restores it itself and waits up to half a second for the question.
    A dialog that leaves the main window usable is no question: the main window comes in front.
- **Verification:** the step "Basecamp comes in front of the window that it is started from" of `intents_e2e.py` on Windows, which needs somebody
  logged in.
- **Status:** built.

### G1483: The X hides the window, and Basecamp goes on
- **Kind:** IMPL · **Specs:** none.
- **Why:** the owner decided so on 2026-12-30, for every system. It had been so before: from `0505668e` (2026-12-18) on the shell took the X
  for a Quit, and the test that knew better (`tests/shutdown-tests.mjs`) was in no check since the move to the new core.
- **Decision.** The shell leaves the window's close to the window (`Window::closeEvent`), which hides it, with an icon or without one.
  - **Quit stays Quit:** in the icon's menu and the app's, Ctrl+Q, Cmd+Q and the Dock. So does the end of the computer's session: by Qt's
    source it comes as Quit on macOS, Windows and from an X11 session manager, and elsewhere on Linux as SIGTERM to `logosd`.
  - **A Quit never comes as a close.** Qt closes every window before it quits, and drops the Quit when one stays visible. So the shell takes
    Qt's Quit for itself, and so does the program without a shell (`app/main.cpp`: `app-mock`, `app-stage2`), which ends its open sheets first.
  - **A Quit that fails is taken back, and says so.** `logosd` ends Basecamp. When it refuses or gives no answer in 15 seconds, the window comes
    back, also when the person closed it meanwhile or put it into the taskbar: the icon is there again, sheets open, and apps that were stopped
    show it. A `logosd` that stands still does a Quit once it goes on, though the person has read that there was none. So the
    shell first asks it for its `daemon-info`, and stops the apps and sends the Quit only after the answer. When all of `logosd`'s connections are in
    use, by four module starts for example, it says so at once and has done nothing: the shell asks it again, within the same 15 seconds. Before every sheet that waited comes one of the shell's own, "Basecamp could not quit", with "Keep open" (the default, Esc) and
    "Try again". A new Quit ends it. While Basecamp quits, the X takes the window away without asking, and nothing opens. What `logosd` said
    meanwhile is not lost: the shell takes it once the Quit has failed.
    Nobody notices that question: with an app open the window was gone in under 0.1 s, with it and without it (Linux, eight times each).
    A `logosd` that stands still just after that answer is G1512's.
  - **A window that comes back so does not take the keys.** It can be many seconds after the Quit, and the person may be typing in another program,
    where Return means something else than "Keep open". When Basecamp is not the program in front, its window comes without the keys and asks
    to be looked at, as the system does that: a button in the taskbar that blinks, an icon in the Dock that jumps. On Linux
    a window that is in the taskbar stays there and asks, and the sheet comes when the person does: on X the window manager gives the keys to a
    window that leaves the taskbar (openbox does), Qt asks for them for every modal sheet, and on Wayland Qt hears of no taskbar. Until the person
    comes no other sheet opens by itself either. An app that asks meanwhile has the icon's mark and one message as with a hidden window, and its
    question waits for the same 30 minutes; the person reads first what became of their Quit. On Windows a window that was
    maximised comes back then as an ordinary one. One that waited in the taskbar is as wide as the screen and has forgotten the size that it had
    before it was maximised: the person maximises it again, or draws it to the size they want. One that the person had closed is an ordinary one
    too, in the size from before: to show a window without the keys Qt uses `SW_SHOWNOACTIVATE`, and Windows has no such way for a maximised
    one. (By Qt's source, 6.12.1; nobody has looked at it.) With Basecamp in front it comes back maximised.
  - **Another start brings the window back.** The launcher sends the shell the plain link `basecamp://`, which `open_link` has always taken
    as "raise the window and nothing else". So there is no new method, and a shell of an older package understands it too. A web page can
    open that link as well, after its browser has asked: it brings the window back, as every `basecamp://` link does, and nothing else.
  - **A restart by `logosd` leaves it as it was.** On Windows and macOS the apps' pages are in the window's process: an app could bring the
    window up by ending it. So the shell keeps a file in the session's folder while the window is hidden (`HiddenWindow.h`). It goes when
    the window is shown, at a Quit, and when the launcher starts a `logosd`: whoever starts Basecamp wants to see it.
  - **A click on the icon beside the clock always brings the window back,** in front, and never hides it: a double click arrives as a click and
    a double click. On macOS it opens the icon's menu.
  - **No dialog stands alone on the screen.** Every dialog of the shell opens through one gate (`app/dialogs/SheetGate.h`). While the window is
    hidden it keeps them; they come one after another once the person has the window back. An app never brings the window back, and the window comes by itself
    in one case only, the failed Quit, which no app can ask for.
  - **An app that waits is on the icon:** a dot, a line in its menu, and one message for each time that the window is hidden, with no app's
    name in it. That the person was told is kept in `window-hidden` too, so that an app cannot have it said again by ending the window's
    process. The shell's own notices wait without a word, equal ones as one, and 16 at the most.
  - **On Windows the message comes from "Logos Basecamp".** Windows names the sender by the description in the program's file, and the
    window's program had none: a person read "lcn-qt-host.exe". Basecamp's own programs have the name and the icon now
    (`launcher/BasecampProgram.rc.in`), the window's by Basecamp's build and not in logos-qt-host, which others may use. So a view's
    program, which is the same file, is "Logos Basecamp" in the Task Manager too. The programs of the core and of `logosd` keep their file
    names, which the firewall's question can show. Basecamp writes nothing to the registry for it.
  - **With no icon an app is refused at once:** `unavailable`, "Logos Basecamp's window is closed. Open it and try again." A plain GNOME has no
    place for icons. The gate looks for the icon when a question comes, and every five seconds while one waits.
  - **What waits is bounded:** one question of each app and 16 in all, as the secrets (CONSENT-PROMPT.md §2.5); the next is told `busy`. It ends
    after 30 minutes: `intents_module` ends its requests so, and the shell a secret's.
  - **Minimised, or hidden by the system's own "Hide", with an icon:** the same as after the X. Without one a sheet opens as ever.
  - **The X does nothing while a sheet is there,** one that is not drawn yet too. The theme's file dialog leaves the window usable, so it is
    no such sheet: it goes with the window.
  - **The first X says what it does,** once for each user folder, and where the icon is: a sheet of the shell's with "Close the window" (the
    default, Esc) and "Quit Basecamp". Not on macOS, where it is the custom.
  - **In the sidebar an app has a mark while it waits for a secret** and is not in front (CONSENT-PROMPT.md §2.4), open or not.
  - An app's file dialog is the view host's (`Host.pickFile`). No view is the active one while the window is hidden, so none may open, and one
    that is open or just coming goes. The older intent `basecamp.files.pick`, which every app had without naming it, is gone: it went past
    the gate, and no app asked for it. `app/views/FilePick.*` stays for the program without a shell.
- **Limits:** on Windows `logosd` is ended without notice when somebody logs off, with the window open or hidden (its `DAEMON.md`). Under
  Wayland no program is told that its window is minimised. Qt looks once for a panel on the session's D-Bus: one that comes later than
  Basecamp gets no icon of it. A minimised window's view may still open a file dialog. The file `window-hidden` is for the X alone: a window
  that was minimised comes back shown and in front after a restart of its process, so an app whose page is in that process can bring it up.
- **Verification:** `tst_sheet_gate`, with a row over the shell's sources that finds a dialog which goes past the gate; `request_end_test` with
  the managers' requests; `tst_SidebarWaiting.qml`. `intents_e2e.py` closes the window by its X, brings it back by a start and by a link, ends
  the session while it is hidden, and ends its process while it is hidden. On Linux it stands in `logosd`'s place and does not answer a Quit,
  with the window closed meanwhile and with a `logosd` that has not answered at all before, clicks the icon in a panel, its message, and Quit in its
  menu, and has apps ask with an icon and without. The row "the X hides the window" of `run-launcher-win.ps1` does the same with Windows' own
  windows, and needs nobody logged in. `shutdown-test` quits the program without a shell in every way but the icon's menu, for which its check
  has no place, and closes its window.
- **Status:** built.

### G1484: On Linux, Basecamp and its apps type by the person's own keyboard
- **Kind:** IMPL · **Specs:** none · **With:** `logos-qt-host`'s G1484, which says how, and amends its G1068.
- **Why:** on a German keyboard ö was `;` and z was y in Basecamp and in every app, and nobody could type `@`. Qt's Wayland compositor, which
  the shell has for the views, worked out every key of the program again by the US layout. The published builds of the new core have it on
  Linux; 0.4.2 has no such compositor, and macOS and Windows have none.
- **Decision.**
  - **`logos-qt-host` is locked with its cure:** the shell keeps its keys as the desktop gives them, works out each key of a view itself, and
    hands it over by an interface of ours that has events only (profile 2). The views' hosts get no settings, as before.
  - **The person's language reaches the shell's host as `LC_CTYPE`,** which the launcher works out of `LC_ALL`, `LC_CTYPE` and `LANG`. It says what a
    dead key makes of a letter: ´ and c are `ç` in Brazil and `ć` in Germany. It is for letters only, so numbers and dates are as they were.
    The C library goes by it too: in Turkish its `toupper` leaves `i` as it is. So no code in that host may ask it about names.
  - **`XLOCALEDIR` is handed on, `XLOCALELIBDIR` never:** X loads code from the second.
  - **F6 takes the keyboard to the next part of the window, Shift+F6 to the one before,** on every system: from the app to its tab, to the
    sidebar and back, as browsers and desktops have it. On Linux an app keeps Tab for its own fields, so nobody could leave one without a
    mouse; on macOS and Windows Tab leaves it after its last item. The shell takes F6 at its window, before any app and any shortcut: no app
    can keep a person in. Settings → Appearance names it, and `logos-qt-host`'s `docs/VIEW-KIT.md` says to app makers that it is taken. The
    sidebar and the tab show where the keyboard is.
- **Limits:**
  - Nothing that needs an input method (Japanese, Chinese, Korean and others) can be typed on Linux. An app's fields take none. Under X the
    shell's own fields take none either: tried with IBus, which the launcher does not name to the shell (`QT_IM_MODULE`). Not tried under Wayland.
  - A shortcut of an app whose sign needs Shift, such as Ctrl and + on a US keyboard, does nothing. Ctrl and + of the number block works.
  - Where the language's data is not installed, the shell's own fields take the US table for dead keys, and an app's fields the right one.
  - On macOS Tab stops at the sidebar's buttons only with "Keyboard navigation" in System Settings, as in every program there.
- **To know:** a secret that somebody typed on another keyboard before this, in a preview on Linux, is the text that the US layout made of the
  keys. The same keys give another text now.
- **Verification:** `linux-floor-check.sh` types one text on a German keyboard and on a US one, by other keys, into the shell and into an app, under
  X and under Wayland, and compares the pictures: red before. Under Wayland it goes from the app to the shell's page and back by keys alone.
  `window_parts_test` goes round with F6, with an app that keeps every key as on Linux and with one as on macOS and Windows. `tst_link_activation` and `b2-e2e-test` hold the names that are handed on.
- **Status:** built.

### G1485: Basecamp and its apps have their icons on Linux
- **Kind:** IMPL · **Specs:** none · **With:** `logos-design-system`, which draws them; `logos-qt-host`'s `docs/VIEW-KIT.md`, for who makes an app.
- **Why:** on Linux every icon was missing, in the sidebar, on buttons and tabs, in the search and in the apps, and so was an app's own picture.
  `lcn-qt-host` draws every window there by Qt Quick's software renderer. That one leaves out every effect without a word, and the design
  system draws its icons by an effect. The builds of the new core have it since 2026-12-18; 0.4.2 sets no renderer.
- **Decision.** `logos-design-system` is locked with its cure, here and in `logos-qt-host`: with the software renderer an icon is painted in its
  colour without an effect, an app's picture is shown as it is, and a card goes without its shadow. With a graphics card nothing changes. Apps
  have the controls from the host, so no app has to be built again.
- **Limits:** on Linux an app's own picture has square corners and a card no shadow, and icons are brighter than elsewhere: the effect darkens
  the colour by the gray of the icon's file, and without it the colour is as named. An app that draws by an effect of its own shows nothing there.
- **Verification:** the design system's tests run a second time with the software renderer, and one reads the colours of what is drawn: red before.
- **Status:** built.

### G1486: Basecamp downloads on every system, by the system's own list of certificates
- **Kind:** IMPL · **Specs:** none · **With:** `https-fetch-module`, which has the cure.
- **Why:** on a Mac without Nix, on openSUSE and on RHEL's relatives every download was refused: no list of apps from a server, no app from a web
  address. OpenSSL, as nixpkgs builds it, looks for the certificates in one place. On macOS only an installation of Nix has it. Our own
  Macs all have Nix.
- **Decision.**
  - **`https-fetch-module` is locked with its cure.** On Linux and macOS what counts is its setting `ca_bundle_path`, else what `SSL_CERT_FILE` and `SSL_CERT_DIR` name,
    else the first list of the system that can be read, of fixed places that only the system's administrator can write. A place that is
    named and missing refuses the download and says so. Windows judges the certificate itself, as before. Basecamp brings no list of its own, and nothing is loaded without a check.
  - **Both start checks download** (`scripts/download-check.py`): from a public server, by the system's list; from one on the same machine that
    nobody knows, which has to be refused; and from that one again with its certificate named.
  - **The shell's words for a list or an app's file that cannot be read are true for a server too,** and name the connection and the certificate.
    Core does not say yet which it is (its G1455).
- **Limits:** on macOS the list is Apple's file and not the keychain. A company's certificate in the keychain does not count, and one that was
  withdrawn there still does. `SSL_CERT_FILE` is the way out for who starts Basecamp from a terminal; the Dock does not hand it on.
- **Verification:** the module's own rows; `linux-floor-check.sh` and `macos-app-check.py` as above. With the list moved to openSUSE's place the
  program without the cure is refused.
- **Status:** built.

### G1497: Specs `513c8faa` -> `91b1e4cd` (C mapping revision 8, Runtime Control 6)
- **Kind:** SPEC · **Amends:** the numbers in G1332 · **Specs:** `INTERFACE` §2, §5.2 (`91b1e4cd`) · **With:** logos-qt-host's G1496.
- **Decision.**
  - Core, `logosd`, the SDKs, logos-qt-host and every module and app in the lock are of one round, built against C mapping revision 8 and
    Runtime Control 6. The invocation context stays at 2.
  - `scripts/regen-contracts.sh` writes the files in `contracts/generated` again. They change by the two numbers, the root of Runtime Control, the
    revision of the specs in the two `.lcnbd`, and the SDK's own header. No contract of Basecamp changes: the roots of the shell's two and of
    the prompt for a secret stay.
  - One operation of Runtime Control is different: `connect_remote` does not give the admission's deadline any more. Basecamp does not call it.
- **Limits:**
  - A module, or an app with a backend, that was built for the old revision refuses the new Runtime and needs its new package. Every app in the
    lock has a backend. No version number changed with this round, so the new package has the name and the version of the installed one, and the
    App Manager offers no reinstall yet: remove the app and install it again. The package of a view alone stays as it is.
  - Two Runtimes open Runtime Control to each other only if both are of one revision (core's G1492). So this Basecamp joins no node of the old
    revision by its endpoint, and an older Basecamp none of the new one. A `logosd` of the old revision that Basecamp finds running is refused by
    the shell's module and by the backends.
- **Verification:** `generated-current` compares the files with what the locked SDKs write. The limits are read from the code, and one is tried: a
  `logosd` of the new revision refuses a module built before with `VERSION_MISMATCH`.
- **Status:** built.

### G1498: An app opens only when what it needs has started, and says why when it has not
- **Kind:** IMPL-DECISION · **Specs:** `RUNTIME` §9.3 (`start_module_response`, `get_readiness`, retained failure classifications, retirement; `91b1e4cd`)
- **Before:** Basecamp took each answer to `start_module` that was no refusal for a start. The Runtime answers a start that began and failed in
  the same way, with the state `error` and no reason. The app opened without its backend, nobody was told, and `logosd` tried on behind it.
- **Decision.**
  - **Started is `ready`.** `loaded` is a start that somebody else began, one of `logosd`'s own tries for example: Basecamp asks
    `get_readiness` until it has ended, for 30 seconds from its own question on. One that takes longer counts as begun, as before, and the
    app's view waits for its backend. Everything else is a failure, with the class and the text of `get_readiness`. The button in the page of
    the modules (`recover_module`) goes by the same rule.
  - **A failure ends in the dialog that each app has which cannot open, and the app's own backend is stopped.** So its wish to run is gone, and
    `logosd` does not try again. A start that somebody else has made since then is not ended by it (G1501). That is the module which the
    installed package's own record has, whatever its name: the Runtime's list does not say which package a module came with. A module of
    another package is left as it is, since other apps may use it: also one that only the app's own files call its backend, whatever else they
    say. And so is a start that has not ended yet.
  - **A start that the Runtime refuses** while it cleans up after a try that failed ends in the same way, with what that try has said.
  - **A module that was built for another version of Logos Core** is known by the text `VERSION_MISMATCH` beside `initialization-failed`. There
    is no class for it, and the text means nothing to a program. So it chooses the words that a person reads, and nothing is done because of it.
    If the text changes one day, the person reads the class and the text as they are.
  - **The words name a way out only where there is one, and what it costs.** A new install starts without what the app has kept: a removed
    instance's data stays on the disk, and the Runtime gives it to no other instance. So "uninstall the app and install it again" is said only
    when the Package Manager's inspection of what it would install has another manifest commitment than the installed package. A package that
    is only signed again has the same one, and what cannot be told is no. Else the words are to keep the app installed. For a module
    of another package there is no such advice: nothing shows that removing the apps that need it brings another build of it.
  - **The sheet for removing an app says the same,** for every app: Basecamp does not know which of them has kept something.
- **Limits:** a module that fails to start and is needed by several apps is tried again by `logosd` for as long as its own limit says. The App
  Manager has a line for another build of an installed version, and no button for it. The line does not show yet: the App Manager's list
  has the installed build's digest and not the offered one's.
- **Verification:** `failed_start_test` and `request_end_test` (in `phase5-e2e-test`), the first with a played `logosd`; the published Storage of
  the revision before, by hand.
- **Status:** built.

### G1501: A stop that comes late ends the run that it means, or nothing
- **Kind:** IMPL-DECISION · **Specs:** `RUNTIME` §9.1 (an expected execution revision, `stale-revision`), §9.3 (`stop_module`, `recover_module`,
  `intent_revision`; `91b1e4cd`)
- **Before:** when an app's view ended, Basecamp showed the stopped panel and then stopped the view, so that `logosd` does not try on behind
  it. That stop named no revision. A start by command that came in between was accepted and answered, and the stop ended it. The same held for
  the stop of an app's own backend after a failed start (G1498).
- **Decision.**
  - **A run is known by its wish.** `intent_revision` names the wish to have a module run: a start gives a new one, and a try of `logosd`'s own
    keeps it. The shell reads it once, when a view is there, and the start of a backend keeps it from the answer that says why it failed.
  - **Before such a stop the module is looked at.** The same wish is stopped, whoever tries for it at that moment. Another wish is somebody's
    start and is left alone, and so is a module that nobody wants any more. When the wish of the run that ended is not known, a module in
    `error` is stopped, and one that runs is looked at again.
  - **The stop names the revision that was just read,** so the Runtime itself refuses it when something has changed since. Then the module is
    looked at again a second later, and so it is after a stop that failed or got no answer: only another look tells whether that one was
    carried out. Six looks in all, and for a backend not more than two stops without an answer, since the person waits for its end. After that
    there is a line in the log, and never a stop without a revision.
  - **A view that is there again before Basecamp has come to stop the old one is not looked at,** and neither is one whose app was closed:
    closing has a stop of its own. It is sent once. Until now a closed app's view was stopped a second time a moment later, when its surface was
    deleted.
  - **A recovery that is refused as too old is decided again, once.** An app whose view stands in `error` is opened with `recover_module`, which
    names a revision. A stop of the closed app can change it on the way. The list is read again: `error` with a wish gets a recovery, and
    everything else a start. When it cannot be read, the app does not open, and the person hears that `logosd` did not answer.
  - **Each late stop of a view, sent, left out or given up, has a line in the log** with the state and the numbers of the last look. That of a
    backend has one when it is given up.
- **The stops that stay as they are** name no revision, since no run of the module is wanted then:
  - what the person does now: closing or restarting an app, uninstalling it, Quit;
  - the view of an app whose opening failed or took too long;
  - the sweep when Basecamp starts (`LcnCoreRuntime::connected`). It stops only instances of `basecamp_view`, the old way to show an app, and
    the view of an app of today is a module of its own;
  - the build without the shell's module, which only the inspector's and the mock's packages have.
- **Limits:**
  - Once a recovery of the old wish was accepted, by `logosd` or by Basecamp, a start by command is answered from that run or joins it, and the
    wish stays the old one. The late stop then ends that run too. Nothing in the record tells the two apart; the line in the log has the state.
  - On Linux a view can end and be started again before the shell has read the first list for it. The shell then takes the new wish for the old
    one. A window that is busy reads that list late, so there is more time for it.
  - For a backend the wish is read right after its start has failed, not from the start's own answer. A start by command in that moment is taken
    for the one that failed. A start that the Runtime refused has no wish of its own, and what is ended then is the wish that stood in its way:
    mostly Basecamp's own earlier try, sometimes somebody else's.
  - The notice that an app did not start comes after the stop of its backend, so in the rare ways above it comes some seconds later. When
    `logosd` takes a stop and does not answer it, it comes about a minute later.
  - When a view's late stop is left out, its channel to the window is not closed by the shell. The channel's host closes it as soon as the
    view's process ends, with its file operations. It stays only for a view that runs on, until that ends or the app is closed.
- **Verification:** `tst_late_stop` (in `b1-unit-tests`) with a played Runtime, `surface_ownership_test` and `failed_start_test` (in
  `phase5-e2e-test`), the last with a played `logosd`. Each is red with what it replaces: the late stop, the second stop of a closed app's view,
  the recovery, the stop after a failed start, and the stop without an answer. In the program itself, on Linux: the step of `intents-e2e-test`
  that holds the window's process while an app's view is stopped and started again. With the shell of before the new run is stopped with the
  old one.
- **Status:** built. Not run on Windows yet.

### G1507: What an install that stopped in between leaves can be finished or uninstalled
- **Kind:** IMPL-DECISION · **Specs:** `PACKAGE MANAGER` §15 (`list_installed_packages`: `identity`, the highest version of a name first;
  `remove_package`: `package-in-use`), §11 (`resolved_package_dependency`),
  `RUNTIME` §9.3.2 (`module_record` has no package; `91b1e4cd`)
- **Before:** the shell knew the version of the apps that it shows and of no other package. The uninstall of a package without a view, or of an
  app whose install had stopped before its view had an instance, retired the package's instances and was then refused, since `package remove`
  needs a version. The package stayed. An app whose backend had an instance already could then be neither installed again nor uninstalled.
- **Decision.**
  - **The uninstall and its sheet take the version from the Package Manager's record** where the shell has none. What `openApp` and the apps
    model go by is not changed: such a package is still no app that can be launched.
  - **What the Package Manager would refuse at the end does not begin.** The app is not closed, no instance is stopped or retired, and the
    person hears why and that nothing was removed: the installed packages cannot be read, the package is not among them, or another
    installed package needs it. That is in the records too (`resolved_dependencies`). The uninstall order asks for the version once more itself.
  - **After the yes the shell reads the lists again, and goes by them.** Packages come and go by other ways than its window, by command for one,
    and nobody tells it. A package that came so was "not among the installed packages" until the next reading. Where they cannot be read nothing
    begins: the Package Manager, which has to remove the package at the end, does not answer then either. Of several packages each goes by a reading
    of its own, also for which one comes next. At the first reading that fails, all that are left stay, and the person gets one notice for them.
  - **Where the shell knows that before the person is asked, its sheet says so and does not ask.** It names the packages that need this one, and can
    only be closed. It reads the lists once more before it says so, for the same reason. Whoever asked for the uninstall gets the answer of a person who says no, after the same while, so it does not learn what is
    installed (HC-8). Of several packages that are to go together, those that only need each other are no reason.
  - **Where it comes out after the yes, the person gets a notice with the names.** An app that asked hears that another app needs the package, and not
    which one. Basecamp's own managers hear the names: they show what is installed anyway.
  - **Needed in any version counts.** The Package Manager refuses only the removal of the very version that is needed. But the instances go by
    the names of their modules, so the uninstall of a free version would take the instance that runs the needed one.
  - **A built-in app is no package,** whatever its own file says. It is refused as before, but it is not closed any more.
  - **A retirement that the Runtime refused is no retirement.** It answers a call at an old revision (`stale-revision`) with a result that has an
    `error`, and the instance stays. The shell took that for done and went on to remove the package. It reads the revision again now and
    tries again, as after each other failure, and where that does not help the package stays. An answer that cannot be read counts as a
    refusal too.
  - **Of several packages that go together, one that needs another goes before it.**
  - **Of two installed versions the highest goes,** as with the apps that the shell shows. The Runtime's list does not say which version an
    instance came from. So the instances that go are those of the modules that this version declares, whichever version they run.
  - **An install goes on over what a stopped one left.** Where some of the package's modules have an instance and others have none, what is there
    is taken away first, in the order of an uninstall, and then the install makes all of them as always. So all get the pin and the permissions
    that the person agreed to now. An instance goes only if the Runtime says of it, in one reading, that it was made from this package
    and version, that no start of it was ever asked for, and that it is not loaded; and it goes at the revision of that reading, so one that
    somebody starts in between stays. Everything else is refused as before: a whole app, one that ran, one of another version. There is no stop
    in it, since a stopped instance could not be told from one that ran.
  - **With a `logosd` that gives back what an app stored (G1508) it is refused as well,** until that says whether an instance has taken something
    over: the new install would begin empty.
  - **Who opens such an app is asked to finish its setup.** It is installed, its view is verified, and the view's module has no instance. The shell
    learns that from the Package Manager's list and the Runtime's, both read at that moment, since an app's launch of a name that the shell does
    not know reads them again first. Where one of them cannot be read nobody is asked. The sheet is the install sheet, with the publisher's key
    and "Set Up" for the yes; after that the order runs and the app opens. A no says nothing, and the next opening asks again. Why a setup failed
    the person reads in a notice.
  - **Where the order would leave everything as it is, nobody is asked for a yes.** The shell looks at what is left as the order does, before the
    sheet. If something of it ran, or came with another package, a notice says so and names the way out: uninstall the app and install it again.
  - **It goes by what is installed, and not by the catalogue.** The package's commitment, its signer and its modules come from the Package
    Manager's record. So it works without a network, and for an app that the catalogue does not have any more or has in another build.
  - **The shell asks for it itself.** No app hears that there was a sheet: whoever asked for the launch is answered after the same 400 ms as for
    each other name, before the lists are there.
- **Limits:** an app that asks for the launch again and again brings the sheet back as often, as with the sheet of each request. This sheet does not
  say who asked, since it was for a launch; the shell's log does. Where the lists cannot be read again for the sheet of an
  uninstall, those of before count there, and after the yes the uninstall ends. An install that
  stopped after the view's instance, and before the end, has an app that is shown and does not open; its way on is the uninstall. After an
  uninstall of the higher of two versions, the lower one is installed without an instance. Of two versions neither can be uninstalled while
  another package needs one of them. Before the installed packages have been read the sheet asks, and what stands in the way is said after the
  yes. A package that has just come and needs this one is found after the yes, and not in the sheet.
- **Verification:** `unread_packages_test` (in `phase5-e2e-test`) with a played `logosd` and `lcn_call`, `uninstall_order_test` (in
  `unit-tests`). Both are red with the uninstall of before.
  `store_order_test` and `kept_state_calls_test` have the install over what is left, and `request_end_test` the sheet that an opening brings. With
  a real `logosd`: the step of `intents-e2e-test` with an app whose install stopped in between.
- **Status:** built. Not run on Windows yet.

### G1508: An install takes what the app stored before, if the person wants it
- **Kind:** IMPL-DECISION · **Specs:** `RUNTIME` §9.3 (a retired instance's state goes to another one only by a separately authorized
  procedure; `91b1e4cd`) · **With:** G1504 to G1506 of `logos-core-nim` (`kept-states`, `upgrade-instance`)
- **Before:** an app that was uninstalled and installed again started empty. What it had stored stayed on the disk, and no one could bring it
  back but an operator, offline.
- **Decision.**
  - **The install sheet asks.** After the Package Manager has inspected the package, the shell asks `logosd` for the kept states that this package,
    with this signer, may have. One of them is a tick that is set. Of several each is a row with its version, its date and its size, the last
    removed first and marked, and "Start empty" is the last row. Where none can be used, a line says why. Starting empty changes nothing: the
    state is offered again at the next install.
  - **Only the state of the app's own program is offered,** and not that of its view, which is a module of its own. A package with several
    programs gets no choice, since nothing says which states were removed together. There, and where the package no longer has the program that
    stored something, the sheet says that it cannot be used, since the uninstall sheet spoke of an offer.
  - **That the sheet asks, and that the tick is set, is in one place** (`TrustedInstallDialog::addKept` and `chosenState`). The owner may still
    choose that the data always comes back; then the uninstall sheet needs a way to say no.
  - **The choice is read at the person's yes, and only what this sheet offered is taken.** The app that asked for the install hears nothing of
    it when all goes well. When the state cannot be taken, it hears that the app was not set up, and only the person reads why.
  - **`upgrade-instance` stands in the order where `create_module` does,** after the pin, and with the pin's own package, version, root and
    placement. When `logosd` says that nothing was changed, the install goes back whole. **Never an empty app in place of the one with the
    data.**
  - **What is not known is asked once more, and then everything stays.** That is no answer, "not known", and every answer that this version
    does not know. `logosd` finds out with the same request what came of the first one. It has 180 s for each: the package's handoff alone may
    take as long as a start may.
  - **An error says only that its own request changed nothing.** As the answer to the first request it takes the install back. As the answer to
    the second it tells nothing of the first: then the module's instances decide. There was none before, so without one nothing was changed, and
    with one the state may have moved and everything stays.
  - **"Unfinished" is asked once more, and then the install goes back whole.** The new instance has the state, and a later step of `logosd`'s
    failed. Its next start would finish that step, but not the shell's own, which come after it. The instance is retired like any other, and its
    state is on offer again at the next install.
  - **If `logosd` cannot say what it keeps, the sheet says that,** and the app starts empty when the person goes on.
  - **Without `kept_states` in `daemon-info` all is as before:** nothing is asked, and the sheets and a failed start say that a new install
    starts without the data.
- **Limits:** the app that asked can tell from its answer that a move was tried, if it failed: the other failures come with a reason, and this
  one without. Nothing in the shell deletes a kept state. An app that is removed from under an install which then fails is on offer again, as the
  last one removed. Right after an uninstall the app's program may still be closing: the install then fails with "Try again in a moment", and the
  person installs again. After "unfinished" and then no answer, `logosd` may still be busy with the second request. A step of the taking-back waits for
  it then and may run into its own time limit: the person reads what is left and to uninstall it. Updating and reinstalling an app in one step
  are not built yet.
- **Verification:** `store_order_test`, `kept_state_test` (in `unit-tests`), `tst_trusted_dialogs` (in `b1-unit-tests`), and
  `kept_state_calls_test`, `request_end_test`, `failed_start_test` (in `phase5-e2e-test`), the last three with a played `logosd`.
- **Status:** built. Not run with a real `logosd` that has the two operations.

### G1510: A file dialog opens among the person's files
- **Kind:** IMPL-DECISION
- **Before:** no dialog was given a folder, so Qt took the program's working folder. The window's is `logosd`'s session folder. The first dialog
  of a session thus opened among Basecamp's internal files.
- **Decision.** A dialog that opens something starts in the person's Downloads, one that saves in their Documents, and in the home folder when
  there is no such folder. Once the person has chosen something, the next dialog starts where that lies, until Basecamp ends. That holds for all
  five: the theme file, the folder of the offline catalogue, an app's `Host.pickFile` and `Host.saveFile`, and the older pick of a view. An app
  is not told the folder.
- **Not done:** the program's working folder stays as it is, since `logosd` sets it. Nothing is kept over a restart.
- **Limits:** on Linux a folder that only `XDG_CONFIG_HOME` leads to is not found, since the window does not get that variable; the dialog then
  starts in `~/Downloads`, or at home. Whether the last folder is still there is asked on the window's thread: after a choice on a network drive
  that stops answering, the next dialog waits for that drive.
- **Verification:** `request_end_test` (in `phase5-e2e-test`), with Qt's own dialog. The systems' own dialogs get the same folder and are not
  tried.

### G1511: An open app's tab shows the app's picture
- **Kind:** IMPL-DECISION
- **Before:** the tab took the picture of the view's widget, which only the older start of an app set. For every app from a package Qt answered
  with the program's picture, so each tab showed Basecamp's.
- **Decision.** The shell sets the app's picture on the view's widget when the view is ready, before its tab is made, and again whenever the
  installed apps are read. An app without one gets the picture that Basecamp has for modules, never Basecamp's own.
- **What counts as an app's picture:** the app names the file itself, and nobody checked the name. Now only a file inside the app's own folder
  counts, links followed. Before, an app could name any file of the computer; the shell would have read one without an end (`/dev/zero`) on the
  window's thread. The same rule holds for the sidebar and every other place that shows the picture, since they get it from one function.
- **Only a PNG or a JPEG,** of at most 1024 x 1024 and 2 MiB, by the file's first bytes and not by its name. An SVG can name another file, and Qt
  then opens that one, a named pipe without an end too.
- **None of Basecamp's own:** an app that named `:/icons/logos.png` was shown with Basecamp's logo in the sidebar and in the sheet where the
  person picks the app that gets a request. Such a name now only means a file in the app's folder, as the older packages write it.
- **Limit:** a file that is changed between the look at it and the reading. Who can write into an installed app's folder can do more than that.
- **Verification:** `surface_ownership_test` (in `phase5-e2e-test`), `workspace_area_test` (in `unit-tests`, which has Qt's SVG plugin for it).

### G1513: No change of the node while an app is installed or removed, and three small things
- **Kind:** IMPL-DECISION
- **The node.** Basecamp refuses to change the node from the question about an app to the end of the install or uninstall: "Logos Basecamp is
  changing its list of apps. Try again in a moment." Until now it went ahead, and by reading the steps still to come would have gone to the new
  node, where an app of the same name can be.
- **The views' settings** (`ui_views`) are read by threads that list packages, and a change of the node writes them. They are kept as the list of
  modules is now: a constant value behind a lock.
- **`ConfirmationQueue`:** the wait for a change to "settle" had no user but its own test, and is gone with its rows.
- **`scripts/download-check.py`:** after a failure at its end it says that nobody knows whether the setting for servers on this machine is still
  there. It said that it was, also when it had never been written.
- **Verification:** `request_end_test`, `confirmation_queue_test`. The lock has no test: no check here runs with a thread sanitizer.

### G1515: An app that is opened again while it still closes
- **Kind:** IMPL · **Specs:** RUNTIME §9.1, `start_module`: while the instance is `stopping` it has to fail, and nothing starts it later by itself.
- **Before:** the start of an app whose view had not ended yet was refused, and nobody asked again. On Linux, where a view has a process of its own, no
  tab came: the app's icon in the sidebar kept turning for 30 seconds, and then "Couldn't Load App" said "Timed out waiting for …". On macOS and Windows
  it said "… did not start: the module instance is stopping". A backend's start was asked for again already, and so was a view's while another app was leaving the window's program (G1476).
- **When:** the person opens the app again within its view's end. On a quick machine that takes 0.15 s, in which nobody does it. But a view has up to
  ten seconds for it, and takes them when it is busy or hangs.
- **Decision.** The view's end is waited for: the start is asked for again every half second, for 12 s. So it is while core cleans up after a view that
  failed. If the app is closed meanwhile, nobody asks any more. An uninstall or a new version of it ends the opening too, in each of its steps: a
  start that is asked for after the uninstall's stop would bring the view back while its files go.
  - **It knows that by core's sentences.** A `logosd` that was started by somebody else may have others. Then its code `NOT_READY` counts, with the
    state `stopping` in the list of modules: of the view itself, and where the views share the window's program of any module, since the list
    does not name who shares it.
- **Limit:** after any other failure of its start a view on Linux still has the 30 seconds, and the words do not give the reason.
- **Verification:** the step of `intents-e2e-test` that closes an app by its X and opens it again while its view stands still for two seconds.
  `tst_form_b_trusted_dialog` (in `b1-unit-tests`) has the answers, and the check `opening-words` holds core's sentences; other words with the
  code and the state are in `tst_runtime_lane`. Where the views are in the window's
  process it was tried by hand, on Linux, with a shell that was changed to stop the view right before its start. The uninstall in between:
  `surface_ownership_test` (in `phase5-e2e-test`), and a step of `intents-e2e-test`.
- **Status:** built.

### G1512: No call of the shell holds the window
- **Kind:** IMPL · **Specs:** none.
- **Why:** while `logosd` stood still, the window stopped painting and took no click, and a Quit was carried out whenever `logosd` went on. In the
  binding of a module's host these wait for `logosd`'s answer without a limit (G1493): to prepare a call, **to release it**, to subscribe and to
  end a subscription. So do the destructors of the SDK's objects. The shell did all of it on the window's thread.
- **Decision.**
  - **One thread of the shell makes all its calls and subscriptions at Runtime Control** (`RuntimeLane`), and sends them in the order in which they were
    asked for. The SDK's objects never leave that thread; the window holds numbers.
  - **Every call ends on this side.** `logosd` has 30 seconds from the click, as before, and two more go by for its own word that it took too long.
    Then the caller hears "logosd did not answer", once. What was not sent by then is never sent. Nor is a call with less than two seconds left.
    The 32 seconds are kept by a coarse timer, which may be a twentieth early or late. Windows gives a process 16 precise ones in all. When each call held
    one for its 32 seconds, they were gone after 16 calls, for the whole window: for what moves in it, and for the wait before a sheet takes a yes.
  - **What was sent is cancelled, and that does not undo it.** `logosd` may have begun with it. So the words never say that nothing was done, and
    the list of the modules that is read next shows what is so.
  - **A Quit gives its stops 10 seconds together.** Then it asks `daemon-info` once more, for at most 5 seconds. With an answer it goes on: an app that
    stops slowly does not keep Basecamp from quitting, and the end of `logosd`, or of the window's group, ends it. Without one the Quit is given
    up as in G1483. The stops that were not sent never are, the others are cancelled, and `shutdown_runtime` was not sent at all.
  - **The route to `intents_module`.** Calls on it stay where they were: their prepare and release ask nobody. Its end asks: the SDK gives the route back,
    and prepares its `close_route`, on the thread that closes it. The shell closes it when `intents_module` was made anew, and at its own end. The lane does
    that now. A subscription on the route waits for that module's word when it ends. When the shell closes the route they end on the lane, right after it;
    when the route is lost, on a worker thread. Never on the window's, whoever lets go of them last.
- **Limits:**
  - When the shell ends, it waits for the operation that runs and for the ends of what is open, the route's too. `logosd` asks it to end and so answers; a
    `logosd` that is gone is answered for by the binding. When the process ends for another reason while `logosd` stands still, that wait has no limit, as before.
  - On a `logosd` that somebody else started, whose calls wait while its `daemon-info` is answered: where the view of an app is a process of its own, a
    view whose stop was not sent goes on after Basecamp's end.
  - Of two calls that are on the way together, core may answer the later one first: a stop waits for the authority's word, and the start of a view that
    still runs does not. So a start right behind a stop can be lost to it, as before. Nothing in use sends them so: the opening of an
    installed app waits for three answers of `logosd` and its programs before the start, and that of an app of Basecamp's own for one.
- **Not done:** core's own limit for these waits is G1493. The SDK's `MODULE-KIT.md` tells a program with a window to use the calls that do not wait for
  an answer, and does not say that preparing and releasing one does.
- **Verification:** `tst_runtime_lane` and `tst_shell_routes` (in `b1-unit-tests`), over a played Runtime of which each operation can be held. They cannot
  show that the real `logosd` answers `daemon-info` while it stops an app slowly. On Windows the last step of the apps test reads in the logs that no
  precise timer was refused.

### G1517: The window's program takes the pictures of the views from its first moment on
- **Kind:** IMPL · **Specs:** none.
- **Why:** on Linux each view is a process of its own, and its picture comes over a channel that core opens once, as soon as the view and the shell
  are both ready. The shell listened for these channels only when it made its window, which is after core counted it as ready. A channel that came in
  between was closed without a word. Its view ran on without a picture, and nobody tried again: the page stayed empty, and after 30 seconds "Couldn't
  Load App" stopped the app. `logosd` starts the views that ran before together with the shell, so it was a race at each start, lost in 8 of 240, and
  after a crash of the window's program, where all views are there already, nearly always. On macOS and Windows the views are a part of the
  window's program and were never concerned.
- **Decision.** The shell registers for the channels before its init returns, which is before core can count it as ready. What comes before the
  window is there is kept and handed over with it. What is still kept when the shell ends is closed. So is what comes later: the host reads the
  shell's handler and calls it only after it has let its own lock go, so a call can come when the shell has taken the handler back. It finds a lock
  of ours that is never freed, and nobody behind it.
  - **A view that nobody has asked for in this window is opened as the person's app**, by the same door as a click on it, whenever it comes. It ran on
    when the window's program ended, or `logosd` brings it back at a start, or somebody starts it by command. That waits until the installed apps
    are read, since the channel names a module, and so does the Runtime's list. Docked as it came, the app would be in a tab with the module's
    name, a click on the app would make a second tab, and the app could not ask for a file. Until 2 January 2027 that was so for each view that came
    after the list was read, and who is first is chance. Only a view that no installed app is opened with is still docked as it comes. App
    Manager's and Package Manager's pages take their views as before.
  - **Such an app takes the front from nothing that the person has chosen.** It comes in front where nobody has done anything in this window yet, as
    after a crash. Once somebody has clicked there, touched it, turned the wheel or pressed a key, or has opened a page or an app, also by a link, it
    opens in its tab behind, and the page, the tab and the keyboard stay where they are. What is done in a sheet does not count, and neither does
    Alt or another such key by itself. Nor does a letter: who was typing when the window crashed types on in the next one, and wants the app back.
    What the person does while the app is on its way counts too; where that is a click on the same app, it comes in front. Before, an app came over
    whatever the person had gone to in the first seconds after a crash, and over their work when somebody started it by command.
  - **Such an app is taken as it runs.** What somebody has stopped since its view came is not started again, neither its background part nor the
    view. So an app that another program stops or uninstalls in the first seconds after a start stays stopped, and the person reads nothing of it.
    Its background part is started only where nobody had started it when the view came, as when somebody starts the view alone. If the person
    clicks on the app meanwhile, it opens as after any click. On 2 January 2027 three steps of one full run on GitHub were red: the app had
    come back after a start, another program uninstalled it in that moment, and the opening had started it again behind the stop.
  - **An open app whose installation is gone is closed**, also where somebody else has removed it and installed it anew at once. The window goes by
    the instance that its tab shows, since the Runtime gives no instance a second time. The tab stayed with its panel "stopped", and a click
    on the app brought it to the front and did nothing more: the new version did not start, and where a rule of the person's held it back, nobody
    said so.
  - **They come back once.** One of them may be what the window crashed on. An app that ended the window each time did so nine times in two minutes;
    then core started no window any more (its rule is eight tries, with a minute at most before each). So the shell writes down when they
    came back (`AppsComeBack.h`, in the session's folder) before it takes their channels. It writes down the start of its `logosd` too: the first
    window of a `logosd` has no crash behind it, also where `logosd` had an app up before that window looked. That can be after each end that was
    no Quit, as a power cut or a stop by command, since only a Quit stops the open apps: both wait for the Package Manager, and either may be
    first. On 2 January 2027 three steps of one full run on GitHub were red because the app was. What comes by itself in a window's first two
    minutes counts as come back. Another window that starts within two minutes of the apps' return leaves the channels of all apps unread that
    come by themselves in that time, stops their views as for a closed tab, and tells the person that the apps were not opened again and that a
    click in the sidebar opens one. App Manager's and Package Manager's pages come as ever. Another `logosd` begins anew.
- **Limits:** an app that ends the window more than two minutes after it came back comes back each time. After a number of crashes `logosd`
  starts the window no more, and nothing on the screen says so; a click on Basecamp's icon brings it back and begins a new series. Where each view
  has a process of its own, that is after eight starts, so after the ninth crash, and `logosd` waits up to a minute before the last ones. Where the
  views share the window's program, as on macOS and Windows, the group's limit counts (`max_group_restarts`): five starts in a row that do not last
  five seconds, or five crashes within a minute. There `logosd` counts anew once it has seen the window run for five seconds after the click, which
  takes up to about ten: after a crash before that it takes another click. Both are `logosd`'s own rules, and the difference is no fault.
  An app that somebody starts by command in the two minutes in which none may come back is stopped like the others; a click opens it. Where `logosd`
  does not say how the background part stands, the opening takes it as stopped. One that came back with the view `logosd` starts itself. But if
  somebody has started the view alone by command, the app then opens without its background part, and nobody says so. A view whose
  channel is lost for another reason still has no second one. That needs core or `logos-qt-host`. Of several apps that come back, the one in front
  need not be the one from before. On macOS and Windows the views end with the window's program, and `logosd` brings back the window alone: there
  the person opens the apps again.
- **Verification:** `tst_trusted_dialogs` (in `b1-unit-tests`, Linux); `intents-e2e-test`: after a crash of the window's program App Manager's page
  and the open app are in the next window under the app's own name, and the app may ask for a file; one that ends the window again is closed, the
  person reads it, and opens it by hand; after a power cut, with the app up before the window has the list of apps and after it, the first crash
  counts as the first. Both apps tests: an app that is started by command has one tab under its own name, and App Manager's page stays in front of
  it. `window_parts_test` and `workspace_area_test` (`unit-tests`, and on Windows) for what counts as use and for the tab behind, and
  `surface_ownership_test` (`phase5-e2e-test`) for whose wish it is. `closed_app_test` there, and `intents-e2e-test` with a window that stands
  still while it opens the app: what was stopped meanwhile stays stopped, and a click opens it. Both apps tests: nine crashes in
  one series, or five or six with the shared program, no window, the icon, a window, and after one more crash the next one.
  `launcher-own-rules-apps-test`: an open app that is installed anew is held back by the person's rule, in both orders, and also where the window
  hears of it late. `tst_sheet_gate`: how long it is remembered. `intents-form-b-e2e-test`: App Manager's page is in the next window.

### G1518: A manager's page that did not come is loaded again when the person chooses it again
- **Kind:** IMPL · **Specs:** none.
- **Why:** App Manager and Package Manager are pages of the window, and a page loads its app when the person comes to it. When that failed, "Couldn't
  Load App" came, and the person stood on the empty page. A press on the same button of the sidebar changed nothing, and neither did a link: the
  page was the chosen one already. Only the way over another page helped, and nothing said so.
- **Decision.** Choosing the page that is shown already counts as choosing it. An empty page loads its app then. For a page that has its app, and
  for one whose app is on its way, nothing changes.
- **Verification:** `intents-e2e-test`: the program of the views is away at the first press and back at the second. `intents-form-b-e2e-test` and
  the apps test on Windows: the same with the folder of App Manager's view, and with a link for the press.

### G1519: The first app that is opened after a start comes in front
- **Kind:** IMPL · **Specs:** none.
- **Why:** when an app has loaded, the window goes to the apps' page. For App Manager and Package Manager, which are pages of their own, it held back the
  next such step. But on Linux `logosd` starts both by itself in a session that starts again, and then no such step follows. So it was the first app
  that the person opened which stayed behind App Manager's page: it ran, and nothing on the screen said so until a second press.
- **Decision.** Only the step that comes at once with the same view is held back.
- **Verification:** `intents-e2e-test`: after a start with both managers running, an app that is opened is on the screen.

### G1545: An app's tab can be closed without a mouse
- **Kind:** IMPL · **Specs:** none · **With:** G1484, which has the window's other key, F6.
- **Why:** nothing but the cross on its tab closes an app, and a tab showed its cross under the mouse alone. Who uses only keys could not close one. Who
  uses a finger could, for a tap on a tab brings its cross out, but saw no cross before.
- **Decision.**
  - **The tab in front always shows its cross,** besides the one under the mouse.
  - **Ctrl+W closes the app in front, Cmd+W on macOS,** and Ctrl+F4 too on Windows, as the cross on its tab does. It closes one app for each
    press, however long the key is held, also when Ctrl goes up and down meanwhile. Side by side it is the app that the person works in. The welcome
    page stays. The press is over with the key's end, or when the window is not in use any more. macOS tells of no end under Cmd, so there a press
    that is no repeat is a new one. On Windows it is not: Qt tells of such a press in the middle of one, once Ctrl goes up or down.
  - **The key works from inside an app, and no app ever hears it,** nor the end of the press, nor its repeats when Ctrl comes up before W, also where
    the keyboard has another letter there then. The shell takes it at its window, before any app and any shortcut, as it takes F6. So an app that has
    a use of its own for Ctrl+W, as a terminal or an editor, needs another key for that. If such an app had it first, a person could not close the app
    by keys. On macOS and Windows neither would get it: Qt fires no shortcut that two have.
  - **App Manager's and Package Manager's pages do not close by it,** as they have no cross: they are pages of the window, and so is Settings. The key
    does nothing there. No app behind the page is closed, and the page does not hear the key either.
  - Settings → Appearance names the key beside F6.
- **Not done:** the window does not close by Cmd+W when no app is open. `logos-qt-host`'s `docs/VIEW-KIT.md` names only F6 to app makers as taken; Ctrl+W
  goes there with its next round.
- **Verification:** `window_parts_test` (in `unit-tests`, and as `tst_window_parts` in `b1-unit-tests` and on Windows), with an app that keeps every
  key and has a shortcut of its own for this one; `workspace_area_test` for the crosses and a played finger; `intents-e2e-test`: from inside an app in a
  process of its own, and on a manager's page.

### G1546: The shell reads the whole list of modules
- **Kind:** IMPL · **Specs:** RUNTIME §9.3 (`list_modules`). · **With:** G1517, whose rule about a removed app goes by this list.
- **Why:** the Runtime answers with a page of 100 records and says where the next one begins. The shell took the first page for the whole list. An app's
  view behind it was not there for the shell, so a click on the app failed, and since G1517 the tab of an open one would close at each change of the
  list. An app has one record or two, so a page is full with about 45 apps. The modules that provide nothing come first, the views among them, and
  the others follow in no order that a name tells: so what the shell missed first were apps' programs and built-in parts. **With about 45 apps or more
  installed, Basecamp could lose sight of its own parts: neither manager could ask for an install, and Package Manager's page did not open.** That was
  seen with a real `logosd` and 97 modules more, on 2 January 2027. An update of Basecamp adds no record: the former built-in parts are retired and
  leave the list. The program outside the shell has always read all pages (`ModuleList.h`).
- **Decision.** The shell reads page after page, by the same code, and takes the list with its last page. All pages come from the Runtime's one look at
  its modules. Until the last one is there, and where a page fails, the list of before stays.
  - **One list is read at a time, and one waits.** Each event of the Runtime asks for a list, and many come at once. Who asks while one is read gets the
    next one, together with all others who have asked by then: so a list is always from after the question for it. Before, each question had a reading
    of its own. The Runtime keeps the further pages of eight lists for one caller, so the ninth took the first one's away ("the cursor is not valid").
    That was so 52 times in 12 of 14 starts of the apps test on Windows. No step was red, but a click at such a moment went by the old list.
  - **Each who asked is told in a turn of its own** of the window's loop, and after the shell's end nobody is. They are told together now, and one that
    waited for a person there would hold up the others' apps. None does so today.
  - **A start that was refused as out of date** goes by a new list. If that one fails, the shell reads one more before it gives up. After the
    time that a start has for its answer it starts nothing: the app's tab has given up by then, and the app would run without one.
- **Limits:** who else goes on after a list that failed goes on with the one of before.
- **Verification:** `tst_runtime_lane` (in `b1-unit-tests` and on Windows) over a Runtime that is played and keeps eight lists too: a view behind the
  first page, a page that fails, twelve questions at once, a question while a list is read, one that waits while it is told, one that ends the
  shell then, and a start that comes too late. `tst_late_stop` (`b1-unit-tests`): one list that fails after a refused start, and two.
  `module_list_test` (in `unit-tests`) for the pages. With a real
  `logosd` the first run of the apps tests (`intents-e2e-test`, `intents-form-b-e2e-test`, and on Windows) has 97 modules more that nobody starts: the
  apps are on the second page there, open, and stay open while the list changes.

### G1547: An app whose tab is closed ends, its background part too
- **Kind:** the owner's decision of 2 January 2027 ("Yes, stop it"), to: should closing an app's tab also stop the app's background part, where hiding
  the whole window would still keep everything running? · **Specs:** RUNTIME §9.1 and §9.3 (`stop_module`, `expected_execution_revision`). · **With:**
  G1501, by whose rule a stop ends the run that is meant and no later one.
- **Before:** the tab took the view with it. The backend ran on, until logosd ended and again after each start of it, and no window showed that. Only
  a backend named `<app>_backend` was stopped, which no packaged app's has to be, and the window stood still for as long as logosd took to answer.
- **Decision.** Once its view has ended, the modules that the app's own package brought are stopped, its backend first, each with its own time to end.
  - **Which:** those in the Package Manager's record of the installed package, whatever they are called and whoever started them. Of an app from a
    local folder only a backend that is called after the app, since the folder's word may name another's module. Never one of another package or a
    built-in part: a node that is a package of its own (`storage_module`, `chat_module`, `delivery_module`, `blockchain_module`) goes on.
  - **What another package needs goes on** while that one's app is open or opens, or a module of it runs. It is looked at again each time another app
    has ended, and when the installed packages are read.
  - **What counts as closing:** the cross, Ctrl+W or Cmd+W, a finger, a view that was closed because its opening no longer held, and the apps that are
    left out after the second crash (G1517). An app that could not be shown after its modules had been started is ended too: it has no tab. Not: a
    window that is hidden, one that crashes or is stopped by command, whose apps come back, and an uninstall, which ends the app in its own way.
  - **Opened again:** before the stop is sent, the modules go on as they ran. After it the opening waits for their end, and then they start.
  - **Nothing waits for it in the window's thread.** A stop that is refused or not answered leaves the tab closed, and is in the log.
  - **A Quit closes every app,** and so does the end of the computer's session where it comes as a Quit (G1483). `logosd` keeps the wish of what
    runs when it ends itself (RUNTIME §10.2) and starts that again the next time, where no tab would have it. So the Quit stops the modules of each
    app that is open or was closed a moment before, right behind the views, in the one time that all its stops have (G1512). It does not wait for
    the views' end: `logosd`'s own end does not either. An app that is still opening is given up. Somebody else's `logosd` goes on without the
    apps. Where the session's end only ends `logosd`, as on most Linux desktops, nobody has quit: the app comes back with its tab (G1517).
- **Limits:** nobody starts again what another package needs, so an app that is opened after the one whose package it needs was closed meets that
  package as after a fresh install. No app needs another app's package today. After a crash or a power cut right after a tab was closed nobody
  has sent the stop, and the app's modules come back without a tab. So they do after a Quit that went on before its stops were answered.
  Where the views share the window's process no app comes back by itself after a crash of the window: its background part runs on without a tab
  until the app is opened again.
- **Verification:** `closed_app_test` (in `phase5-e2e-test`) with a played logosd: an app whose backend has another name than the app, two apps on one
  package's modules, an app that is opened again before its stop and during it, a start by command in between, a stop that gets no answer, and the
  window's end, which waits for none of it. The apps tests (`intents-e2e-test`, `intents-form-b-e2e-test`, and on Windows) with a real `logosd`:
  closed, hidden, opened again while the backend still ends, and on Linux a crash, and the second one that closes the apps.
- **Status:** built.

### G1548: A command that logosd had no place for is sent again
- **Kind:** IMPL (planning's order of 2 January 2027) · **Specs:** none; `busy` is a word of `logosd`'s own two protocols (its DAEMON.md §7, §7a).
- **Why:** `logosd` serves four connections at a time on `logosctl`'s socket (`ctl.workers`), and answers one more with `busy` as it accepts it.
  Nothing has run then. Only the reading of the views' channels and a Quit asked again. Any other command failed by it, so one full moment ended an
  install with "Couldn't Set Up App" and took back what it had done. On 2 January 2027 that made 32 steps of one full run on GitHub red. A start
  of a module holds its place for up to 30 seconds, so a person could meet it on a busy computer.
- **Decision.** Each command to `logosd` is sent again after `busy`, in the time that it has: after 100 ms, and then after twice as long each time,
  up to a second. One that changes something too, since `logosd` has read nothing of it. The last one goes while there is a second left for the
  answer, or half of the time of a short command.
  - **Only after `busy`.** After `closing`, a connection that ends or no answer in time nobody knows whether the command has run, and it is not
    sent again.
  - **Not on the window's own thread.** The window would stand still meanwhile, so there `busy` is the answer, as before. What is still sent from it:
    - In Settings, a change of a module's permissions, the end of a grant, and a call in the Module Inspector. They change something, and the same
      page says that `logosd` is busy, has not done it, and that the person can try again.
    - In Settings, the readings of a module's permissions, grants, methods and events. After `busy` the page shows none of them until it is opened
      again. So it is after any other failure.
    - At a start, `daemon-info` and the first list of the modules. Without an answer the first is asked for again on another thread, and the
      list is read again every two seconds. In one whole run of the apps test nothing else came from that thread.
  - **"Unload" in the Module Inspector has left that thread,** with the modules that need it or without. It ended without a word when `logosd`
    refused it, and the window stood still until the answer came. Now a notice, "Couldn't Unload Module", says why.
  - **An uninstall reads off that thread which instances it has to stop.** It did so on it, where one `busy` ended it: "The node's module list could
    not be read". A stop before that, of a module with the package's name, is gone: the uninstall's own steps stop all modules of the package.
  - **`lcn_call` the same.** It serves eight commands at a time (`cli.workers`) and uses the same word. An uninstall ended by it at its last step, the
    removal of the package: the app's modules were gone by then, and the package was still there. `logosctl` has asked it again since it is there.
- **Limits:** a computer whose four places stay taken for the whole time of a command, ten seconds or more for most, still fails it.
- **Verification:** `per_app_view_test` (`unit-tests`) for both clients, for `closing`, and for the window's thread. `silent_logosd_test`
  (`phase5-e2e-test`): "Unload" and an uninstall while `logosd` is busy and slow, with the window going on, and "Unload" without an answer.
  `intents-e2e-test` and `intents-form-b-e2e-test` with a real `logosd`: an app is installed and uninstalled while all four places are taken again
  and again.

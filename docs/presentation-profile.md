# Logos Basecamp's presentation profile

The presentation profile Logos Basecamp selects, and how Basecamp integrates it on each platform: the document a
deployment owes for "any selected presentation profile and its platform integration"
(BOOTSTRAP-COMPOSITION-PROFILES (BCP) §5.4, l.378).

- Specs at `logos-lips` `513c8faa` (historical line references `l.N` from `6cac8335`). Labels: `[SPEC X l.N]` mandated, `[Gn]`
  a recorded decision (`logos-core-nim` `docs/DECISIONS.md`; this document's is G1179), `[IMPL]` our default.
- For the full system topology, process supervision, "UI as a module" packaging, and QML/View/Backend interfaces, see
  [ARCHITECTURE.md](../ARCHITECTURE.md).

## 1. The selection [G1179]

- **Profile:** `qt-host.presentation.2`, defined in `logos-qt-host`'s `docs/PRESENTATION-PROFILE.md` (cited below
  as "the profile"). It is not a Logos profile: none is assigned for presentation [SPEC BCP l.346], and it grants
  nothing [SPEC BCP l.524-526].
- **The embedder** is the module `basecamp_shell`: the window, the app list, the Package Manager and App Manager
  screens, the file picker, the intents chooser, and the trusted dialogs (§3).
- **Each app** is a view module (its QML, `view.cbor`, `backend.lcnbd`, `backend.schema.cbor`, and the generated
  format-1 stub) and, when it has one, a Qt-free backend module (`<app>_backend`).

| | Linux (Form A, default) | Linux (Form B, opt-in `#app-form-b`) | macOS | Windows | iOS, Android |
|---|---|---|---|---|---|
| Form | A: each view in a Qt view host of its own (`lcn-qt-view-host`) | B: views in the shared `ui` host (`lcn-qt-host --group ui`) | B: views in the shared `ui` host | B: views in the shared `ui` host | not covered by this release |
| Shell | `lcn-qt-host`, `process` placement; its Wayland compositor (`FormACompositor`) takes each view's display | `lcn-qt-host --group ui`, `process` placement, host group `ui` | `lcn-qt-host --group ui`, `process` placement, host group `ui` | `lcn-qt-host --group ui`, `process` placement, host group `ui` | `direct_static` |
| Third-party view | `sandbox` placement; a view whose sandbox cannot be set up does not run [SPEC SECURITY l.214] | in `ui`, by the person's yes to its install | in `ui`, by the person's yes to its install | in `ui`, by the person's yes to its install | `direct_static` |
| Backend | `sandbox` | `sandbox` | `sandbox` | `process`, third-party included: core has no `sandbox` on Windows | `direct_static` |

- **"It does not open" is Basecamp's refusal, not the view's failure.** A module must not require sharing a process
  [SPEC RUNTIME l.1052-1053]: a view started outside `ui` on a Form B platform still initializes, without a surface.
  The shell simply does not start a view that `ui`'s definition does not admit.

## 2. Platform integration

### 2.1 macOS

- **Where the Qt host sits.** A process takes its app identity (Dock tile, menu-bar name, URL scheme, privacy
  identity) from where its executable sits. So `lcn-qt-host` is installed in `Basecamp.app/Contents/MacOS/`,
  beside `LogosBasecamp`, with the same bundle identifier, and the `module_host` of the shell and of every view names
  that path. A backend's host is outside the bundle or carries no `@executable_path` reference there.
- **Library validation.** `lcn-qt-host` carries `disable-library-validation` and keeps the hardened runtime's other
  protections: views' stubs are signed by their publishers or ad hoc, and a hardened host without it loads no such
  library.
- **Responsibility.** The Loader's spawn of a host from the app bundle disclaims responsibility
  (`disclaim_responsibility: true` on the `"qt-host"` entry in `runtime.host_programs`), so privacy prompts name
  Basecamp, not `logosd` (G1101).
- **The launcher** (`LogosBasecamp`, an AppKit app) starts or reaches the node, ensures `basecamp_shell` is running,
  hands over the `basecamp://` links that came meanwhile (§6), and exits once the shell's window is up: while it runs, macOS
  sends it URLs, "reopen", and Quit.
- **Quit** (the Dock or Cmd-Q, once the launcher has gone) reaches `lcn-qt-host`; the shell turns it into a Runtime
  `stop-group("ui")` and never exits the process itself, or the Loader would see a failure and restart the host.
  Quitting while the launcher still runs ends the start, as "Quit" in its own window does ("Logos Basecamp is still
  starting", after 10 s): a `logosd` that this start began ends with it.
- **Closing the window** by its X, here as on every system, hides it and quits nothing (G1483). It comes back by a click on the
  Dock's or the menu bar's icon, a link, or another start of Basecamp. What an app asks meanwhile waits, with a mark on the menu bar's icon.
- **Focus** after a start or a restart is best effort (macOS's cooperative activation). The shell does not depend on
  it, and asks for attention instead.
- **Native menus** are off for every member, as the profile requires (§7.2); the shell's own menu bar is native, set
  before its first menu.

### 2.2 Windows

- **Shared host group (`ui`).** Windows runs Form B: `lcn-qt-host.exe --group ui` hosts `basecamp_shell` and every
  view admitted into `ui`, with `allow_solo_fallback: false`, `bootstrap_member: "shell"`, and
  `recovery.mode: "bootstrap-only"`.
- **UCRT toolchain and stub loading.** Basecamp and `lcn-qt-host.exe` are built against the LLVM MinGW UCRT toolchain
  (verified by the Windows `ucrt-gate` and `symbol-gate` checks). Unsigned publisher stubs load cleanly under default
  Windows protection once verified by `liblcn_stubcheck` (format-1 stub hash and section checks) and
  `ViewPackageVerifier` (pre-write verification).
- **Backend placement.** Every backend runs in `process` placement on the `"plain"` host, third-party ones included,
  because core has no OS sandbox on Windows; OS-enforced permissions do not hold there (§5, §8).
- **Desktop integration.** `LogosBasecamp.exe` registers `HKCU\Software\Classes\basecamp` (no elevation required),
  starts or connects to `logosd.exe` over Windows `AF_UNIX` sockets (`logosctl.sock` / `lcn_call.sock`, verified via
  `SIO_AF_UNIX_GETPEERPID` + `EqualSid`), starts `basecamp_shell`, forwards any `basecamp://` URL via `logosctl call`
  on stdin (`url=@-`), and exits once the shell is ready.

### 2.3 Linux

Basecamp ships two coexisting Linux builds:

- **Form A (default: `#app`, `#bin-bundle-dir`, `#bin-appimage`):**
  - The shell's `lcn-qt-host` runs `FormACompositor`: an embedded Wayland server offering only the seven globals listed
    by the profile's Form A (`wl_compositor`, `wl_shm`, `xdg_wm_base`, `wl_seat`, `wl_output`, `wl_subcompositor`,
    `lcn_view_keyboard_v1`), no clipboard, no drag and drop, and the first toplevel only.
  - The shell works out each key by the person's own keyboard, dead keys and the Compose key too, and hands a view the
    keys of its own focus only [G1484].
  - Each view runs in its own `lcn-qt-view-host` process under `sandbox` placement (Landlock ABI >= 3 + seccomp).
    The Runtime sets up the `"surface"` socketpair between the view and `basecamp_shell` from protected configuration
    naming the two modules, so the shell learns which instance a surface belongs to from the Runtime.
  - A confined view is drawn without the GPU (software rendering over `wl_shm` with a `SIGBUS` guard), and screen
    readers do not see it.
- **Form B (opt-in non-Wayland build: `#app-form-b`, `#bin-bundle-dir-form-b`, `#bin-appimage-form-b`):**
  - Mirrors macOS Form B: `basecamp_shell` and admitted views share the `"ui"` host group inside `lcn-qt-host --group ui`
    and compose surfaces in-process through `FormBSurfaceRegistry` (`lcn_form_b_host_v1`).
  - Zero Wayland runtime dependency: no Wayland compositor library, no `lcn-qt-view-host`, no `libwayland-*` in the
    host library closure (`no-wayland-gate-form-b` + `host-sonames-gate-form-b`). The launcher strips `WAYLAND_DISPLAY`
    and Wayland-only `QT_QPA_PLATFORM` tokens from the host group environment so Qt selects `xcb` (or `offscreen` in
    headless runs).
  - Unlike Windows, every backend module still runs in Linux `sandbox` placement; only admitted views share the `"ui"`
    host group with the shell (§5).

### 2.4 Installing a view (all platforms)

- Basecamp's installer runs the profile's checks before anything is written: the stub check (profile §2.1) and the
  resource checks (profile §3). A package that fails either is refused with the reason.
- The view's `resource_folder` is written by the deployment from the installed location of its `view.cbor`, as
  protected configuration (`logosctl configure-module-install`). Nothing else supplies it (profile §2.3): Basecamp
  accepts no package default for `qt_view.config` [SPEC CONFIGURATION l.134], and `ViewPackageVerifier` refuses a
  view package that declares one.
- On Form B platforms (macOS, Windows, and Linux Form B), the install of an app records its view as a member of `ui`
  via `admit-group-member` [G1476], and the running window takes it [G1477]. Only if an app that has ended could not leave the window's
  program, `ui` has to restart first, which `logosd` does (`stop-group` with `start_again`, G1474), leaving running backend modules untouched. Upgrading a view needs no host
  group restart, since each installed version has its own folder.

## 3. The trusted dialogs [G1179]

- **Which:** approvals of grants and permissions; install, upgrade, and uninstall confirmations; the Form B notice that
  the window has to restart before it can take an app (`WindowRestartDialog`), which asks for no trust; secret prompts (`consent_prompt`);
  the file picker and the save dialog (profile §8); the intents chooser.
- **Secret prompts** are the shell's provider of the `consent_prompt` interface contract (`logos-ui-contracts`,
  `docs/CONSENT-PROMPT.md`): a backend asks, the shell shows, and the secret goes back to that backend only, in a
  sensitive response. A view never shows a password field of its own for a secret its backend needs (`Host.prompt` /
  `prompt_form` do not exist). Prompt queuing is bounded to **1 pending prompt per caller**, **16 pending prompts
  globally**, with **foreground rule S2** (background callers queue behind a sidebar badge until foregrounded) and a
  **3-refusal-in-60 s -> 30 s cooldown** per caller (`G1264`). Secrets are entered into a custom undo-free
  `SecretInputWidget` (`lcnSecretField = true`) whose byte buffer is erased with `logos::sdk::secure_zero`, and
  neither secret bytes nor `failure.code`/`failure.detail` are ever written to logs.
- **What each shows** [SPEC BCP l.386]: the authenticated operation and scope identifiers (module names, package and
  version, signer, permission names) apart from, and visibly distinct from, text a caller or publisher supplied (a
  prompt's message, a manifest's descriptions, a `view.cbor` title), which is always marked as the app's own words.
- **Requester provenance** [SPEC BCP l.387]: what a dialog records about who asked (the view or backend, a link) is
  kept apart from the authenticated consumer whose authority the approved operation runs under.
- **The administrative path** that applies an approval, and how it authenticates the approving principal
  [SPEC BCP l.385], is `logosd`'s: its `docs/DEPLOYMENT.md` §17 ("The administrative path"). The shell applies
  approvals through it, not by a path of its own.
- **How they are built:** under the profile's rules for trusted dialogs (§7.6 there). Every key typed into a dialog
  stays there: each is a Widgets dialog of the shell's own, owned by the shell's window and window-modal (a sheet on
  macOS), never QML in a window that shows views. Each uses `logos-qt-host`'s trusted-dialog helper
  (`lcn/qt/TrustedDialog.h`): it ends a half-typed shortcut when it becomes active, claims its keys (all but the menu
  bar's question on macOS and its own mnemonics elsewhere), and while it is open the host refuses view-window
  activation (and revokes Wayland keyboard focus in Form A). `lcn-qt-host` also installs the combined shortcut matcher.
  Secrets go into a control whose buffer is erased on close.
- **Their first moment:** a sheet can come up under the mouse, right after a click in the app that brought it about. So no press on a
  button that says yes counts until the sheet was on the screen for the system's double-click time, and at least half a second. That
  begins again when such a button comes or moves while the sheet is open, when one is pressed too early, and when what was in front of
  the sheet is gone. "Cancel" counts at once. A list to choose from takes no press either: the yes will mean the row that is marked.
  A press that does not count leaves the keyboard's focus where it was.
  `configureTrustedDialog` does it for every sheet (`app/dialogs/TrustedDialogUtil.cpp`).
- **Where they run:** in the shell's process (`lcn-qt-host` standalone in Linux Form A; the shared `ui` host in macOS,
  Windows, and Linux Form B, §5).

## 4. What a view may show

- The profile's rules hold as written (§7 there): its own surface and nothing else; native menus off; menus and
  dialogs inside its own area; no file dialog, network, or native code of its own.
- Basecamp adds: a view's `view.cbor` title appears in the app list and in dialogs only as the app's own text.
- **What Basecamp cannot stop:** a view can draw a look-alike of a Basecamp dialog inside its own area, on every
  platform, and nothing tells the person it is not Basecamp's.

## 5. The departure from the amended BCP §5.4

The amendment says that an approval presentation SHOULD NOT be a member of a host group. **On macOS, Windows, and
Linux Form B (`#app-form-b`), Basecamp departs from it**: `basecamp_shell`, which holds every trusted dialog, shares
the `ui` host group with the views of the installed apps. That keeps one window without off-screen rendering or a nested
Wayland compositor.

- **What can control the dialogs there:**
  - every member of `ui`: a view in `ui` can read and act with the shell's memory and bindings, approve grants and
    permissions and install or uninstall packages in the person's name, and read the secrets typed into the shell's
    prompts;
  - every process of the same user: on Windows by sending input to the shell's window or writing into its memory;
    on macOS by synthetic input from any program the person has given the Accessibility permission (giving it to
    Basecamp itself would extend that to every member of `ui`, which runs under Basecamp's name); on Linux Form B
    under X11 by any same-user X11 client sending input;
  - on Windows, every app's backend, since backends there are not sandboxed.
- **So the install sheet says it** [G1476], since the yes to the install is the person's consent and nothing asks again: in plain
  words, that the app's screen can do everything the person can do on the computer, including approving and installing in the
  person's name and reading the passwords typed into Basecamp. On Windows it says the same of the whole app, whether or not it has a view.
- **What keeps an app out of the window:** a deny rule of the person's, or uninstalling it. Not `logosctl group remove ui`: opening the
  app admits it again, and opening it by a link does so too. A member that the daemon's configuration lists cannot be removed that way at all.
- **Condition for a release** [G1476]: no release that offers apps goes out without that sheet. An app that was installed with `logosctl`
  is admitted when it is opened, and no sheet was shown for it.
- **Linux Form A (default) does not depart:** `basecamp_shell` is in no host group, and each view runs in its own
  sandboxed `lcn-qt-view-host` process, reaching the shell only through its Runtime-wired surface channel.
- A separate consent module, outside `ui`, would close the first item on Form B platforms and only that; it is not in
  the current release.

## 6. Activation [SPEC BCP l.389-394]

External activation is a `basecamp://` link opened anywhere on the machine. `[IMPL]`

- **Mechanism.**
  - **macOS:** on a cold start the system gives the link to `LogosBasecamp`; while `lcn-qt-host` runs, macOS delivers
    it directly to that host as an open-URL event that `basecamp_shell` receives.
  - **Linux and Windows:** each link starts `LogosBasecamp`, whether Basecamp runs or not.
  - **The launcher** starts what is missing (`logosd` in Managed mode, and `basecamp_shell`), waits for the shell's
    window, hands the link to the shell, and exits. It hands the link by calling `basecamp_shell_link.open_link` via
    `logosctl call`, which goes through `logosd`'s `lcn_call` module (`logosd-nim` `docs/DAEMON.md` §7a), with the
    link's text on standard input (`url=@-`), never on the command line where other programs can read it in the process
    list.
  - **`lcn_call`'s grant** names `basecamp_shell_link` alone — a contract separate from `basecamp_shell` and
    `consent_prompt` — so `logosctl call` can never open a secret prompt and print the answer in a terminal. The
    shell's grants are written explicitly rather than relying on automatic grants covering every contract of the
    package.
- **Admission.** The consumer of that call is `lcn_call`; the link is only its argument, application input
  [SPEC BCP l.390, l.394]. It becomes an intent submitted on behalf of a requester the shell mints for links, never
  the shell itself and never the caller, so the chooser always applies. Under `intents_module`, links reach only
  Basecamp's own web-reachable intents (`ShellIntents::kWebReachableIntents`); links targeting arbitrary app intents
  are refused before dispatch ([app-to-app intents](app-to-app-intents.md)).
- **Selection** [SPEC BCP l.391-393]. A link names an intent or an app by name, never an artifact, a module-instance
  identity, or a grant. It resolves to an installed package's accepted module declaration, started through Runtime
  Control under the Runtime's own identity, lifecycle, authority, and realization checks, and realized through the
  bound Module Loader before any of the app's code runs. On Form B platforms only a view that `ui` admits opens.
- **Presentation handoff.** The started view's surface reaches the shell in the profile's form for the platform
  (Form A or Form B); the link carries none.
- **Failure.** Each outcome is shown in the shell and logged; nothing goes back to the link's source. A link that
  arrives before the shell knows what apps provide waits for that, with a deadline, and reports failure rather than
  vanishing. If the node cannot be reached or the shell does not start, the launcher reports the error itself.

## 7. After a shared failure

- On **Form B** platforms (macOS, Windows, and Linux Form B), one view can end the `ui` host, and with it
  `basecamp_shell` and every other view in `ui` (profile §9). On **Linux Form A**, a crashing view ends only its own
  `lcn-qt-view-host` process; if the shell's host ends there, the views it showed run on without a surface until the
  restarted shell restarts them (profile §4).
- Host-group recovery (`bootstrap_member: "shell"`, `recovery.mode: "bootstrap-only"`, retry budgets when a member
  repeatedly crashes the host) is implemented by `logosd` and documented in `logosd-nim`'s `docs/DEPLOYMENT.md`, as
  the amended BCP §5.4 asks. Restarting the shell is the recovery boundary; what members held in memory is lost,
  while backend modules outside `ui` keep running.

## 8. Limits by platform

- **All platforms:** look-alikes (§4); a blind click by timing (the profile's §9); no secret prompts in remote mode:
  a backend on a node reached through remote facades cannot route to `consent_prompt` (`[G327]`), so such an action
  fails and the app tells the person it needs a local node. "Basecamp isn't open" is the same case.
- **macOS (Form B):** the first two items of §5; the clipboard is readable by every view in `ui` with no action by the
  person; files a `ui` view writes through `TextEdit`, `Canvas.save`, or `grabToImage` can be any file the person can
  write. Trusted Widgets dialogs with `lcn/qt/TrustedDialog.h` (§3) protect prompts from view shortcuts.
- **Windows (Form B):** all of macOS's limits, plus the profile's mnemonic limit (§9 there): a `ui` view's `Action` on
  the letter of a trusted dialog's own button runs, though it types nothing. Every backend runs as the user in
  `process` placement: OS-enforced permissions do not hold, grants between apps hold only while backends are honest,
  and an unsandboxed process can replace a module's staged copy between the Loader's check and the load.
- **Linux Form A (default):** a view has no clipboard, cannot write outside its Landlock/seccomp sandbox, and reaches
  the shell only through its surface channel; `FormACompositor` is the remaining attack surface. Under X11 the shell
  itself, not a view, could receive synthetic input from same-user X11 clients.
- **Linux Form B (opt-in `#app-form-b`):** shares macOS's `ui`-group exposure for admitted views (§5: clipboard,
  shared-memory access to the shell and trusted dialogs, and unsandboxed file writes via `TextEdit`/`Canvas.save`/
  `grabToImage`), plus X11 synthetic input from same-user clients. Unlike Windows, all backend modules remain confined
  in Linux `sandbox` placement.
- The specs' general point: a shared user identity is not an isolation boundary (TRANSPORT l.1088-1091).

# Logos Basecamp's presentation profile

The presentation profile Logos Basecamp selects, and how Basecamp integrates it on each platform: the document a
deployment owes for "any selected presentation profile and its platform integration"
(BOOTSTRAP-COMPOSITION-PROFILES (BCP) §5.4, l.378).

- **Status (2026-12-18): Stage `B1-A` (Linux Form A `basecamp_shell` module, lightweight launcher, trusted Widgets dialogs, `consent_prompt`, pre-write `ViewPackageVerifier`, and `D1` wiring) is built and verified on Linux; Stage `B1-B` (macOS Form B shared `ui` host group) awaits `Q4`/`D2`.** Stage-2 `basecamp_view` remains intact alongside `B1-A` until Phase 6 and the spec owner's answer on the host-groups amendment (`98328ef0`).
  ([the architecture guide](architecture-logos-core-nim.md) §6 and §7).
- Specs at logos-lips `6cac8335`; `l.N` is a line of the named spec there. Labels: `[SPEC X l.N]` mandated, `[Gn]`
  a recorded decision (logos-core-nim `docs/DECISIONS.md`; this document's is G1179), `[IMPL]` our default.

## 1. The selection [G1179]

- **Profile:** `qt-host.presentation.1`, defined in `logos-qt-host`'s `docs/PRESENTATION-PROFILE.md` (cited below
  as "the profile"). It is not a Logos profile: none is assigned for presentation [SPEC BCP l.346], and it grants
  nothing [SPEC BCP l.524-526].
- **The embedder** is the module `basecamp_shell`: the window, the app list, the Package Manager and App Manager
  screens, the file picker, the intents chooser and the trusted dialogs (§3).
- **Each app** is a view module (its QML, `view.cbor`, the generated stub) and, if it has one, a Qt-free backend
  module.

| | Linux | macOS | Windows | iOS, Android |
|---|---|---|---|---|
| Form | A: each view in a Qt host of its own | B: views in the shared host | B, as macOS | not covered by this version |
| Shell | Qt host, `process` placement; its compositor library takes each view's display | Qt host, `process`, host group `ui` | as macOS | `direct_static` |
| Third-party view | `sandbox` placement; a view whose sandbox cannot be set up does not run [SPEC SECURITY l.214] | in `ui` when the operator trusts the app; otherwise it does not open | as macOS | `direct_static` |
| Backend | `sandbox` | `sandbox` | `process`, third-party included: core has no `sandbox` on Windows | `direct_static` |

- **macOS and Windows need the amendment** (several module instances in one Module Host; DECISIONS D32). Until it
  is built there, those platforms keep the Stage 2 form.
- **"It does not open" is Basecamp's refusal, not the view's failure.** A module must not require sharing a process
  [SPEC RUNTIME l.1052-1053]: a view started outside `ui` on macOS still initializes, without a surface. The shell
  simply does not start a view that `ui`'s definition does not admit.

## 2. Platform integration

### 2.1 macOS

- **Where the Qt host sits.** A process takes its app identity (Dock tile, menu-bar name, URL scheme, privacy
  identity) from where its executable sits. So the Qt host program is installed in `Basecamp.app/Contents/MacOS/`,
  beside the launcher, with the same bundle identifier, and the `module_host` of the shell and of every view names
  that path. A backend's host is outside the bundle or carries no `@executable_path` reference there.
- **Library validation.** The Qt host carries `disable-library-validation`, as Basecamp and its module host do today,
  and keeps the hardened runtime's other protections: views' stubs are signed by their publishers or ad hoc, and a
  hardened host without it loads no such library.
- **Responsibility.** The Loader's spawn of a host from the app bundle disclaims responsibility, so privacy prompts
  name Basecamp, not logosd (G1101, behind a flag in core's `hostspawn.c`).
- **The launcher** (an AppKit app) starts or reaches the node, then exits once the shell's window is up: while it
  runs, macOS sends it the URLs, "reopen" and Quit. It hands a cold-start `basecamp://` link to the shell (§6).
- **Quit** (the Dock or Cmd-Q, once the launcher has gone) reaches the Qt host; the shell turns it into a Runtime stop
  of the `ui` group and never exits the process itself, or the Loader would see a failure and restart the host.
  Quitting while the launcher still runs leaves logosd and the backends running.
- **Focus** after a start or a restart is best effort (macOS's cooperative activation). The shell does not depend on
  it, and asks for attention instead.
- **Native menus** are off for every member, as the profile requires (§7.2); the shell's own menu bar is native, set
  before its first menu.

### 2.2 Windows

- The shared host as on macOS. Taskbar identity and whether unsigned stubs load under default protection are
  checked by the refactor's step W1; this section is completed with its result.
- Every backend runs in `process` placement, third-party ones included (the owner's choice, 2026-12-16), and the
  permissions enforced by the operating system are not enforced there (§5, §8).

### 2.3 Linux

- The shell's Qt host runs the compositor library: a Wayland server offering only what the profile's form A lists,
  no clipboard and no drag and drop, and the first toplevel only.
- Each view's host is a `sandbox` realization; the channel between it and the shell is set up by the Runtime from
  protected configuration naming the two modules (core's step C2), so the shell learns which instance a surface
  belongs to from the Runtime.
- A confined view is drawn without the GPU, and screen readers do not see it.

### 2.4 Installing a view (all platforms)

- Basecamp's installer runs the profile's checks before anything is written: the stub check (profile §2.1) and the
  resource checks (profile §3). A package that fails either is refused with the reason.
- The view's `resource_folder` is written by the deployment from the installed location of its `view.cbor`, as
  protected configuration (logosd step D1). Nothing else supplies it (profile §2.3): Basecamp accepts no package
  default for `qt_view.config` [SPEC CONFIGURATION l.134], and the installer refuses a view package that declares
  one.
- On macOS and Windows, opening a newly trusted app needs a restart of Basecamp (the shell and its views, not the
  node) until admission into a running host is built: a changed group definition applies to hosts started after it.
  This is a first step, marked temporary by the owner. Upgrading a trusted view needs no restart, since each
  installed version has its own folder.

## 3. The trusted dialogs [G1179]

- **Which:** approvals of grants and permissions; install, upgrade and uninstall confirmations, including the step
  "trust this app to share Basecamp's window"; secret prompts; the file picker and the save dialog (profile §8); the
  intents chooser.
- **Secret prompts** are the shell's provider of the `consent_prompt` interface contract (`logos-ui-contracts`,
  `docs/CONSENT-PROMPT.md`): a backend asks, the shell shows, and the secret goes back to that backend only, in a
  sensitive response. A view never shows a password field of its own for a secret its backend needs. Prompt queuing
  is bounded to **1 pending prompt per caller**, **16 pending prompts globally**, with **foreground rule S2**
  (background callers queue behind a sidebar badge until foregrounded) and a **3-refusal-in-60 s → 30 s cooldown**
  per caller (`G1264`). Secrets are entered into a custom undo-free `SecretInputWidget` (`lcnSecretField = true`)
  whose byte buffer is erased with `logos::sdk::secure_zero`, and neither secret bytes nor `failure.code`/`failure.detail`
  are ever written to logs.
- **What each shows** [SPEC BCP l.386]: the authenticated operation and scope identifiers (module names, package and
  version, signer, permission names) apart from, and visibly distinct from, text a caller or publisher supplied (a
  prompt's message, a manifest's descriptions, a `view.cbor` title), which is always marked as the app's own words.
- **Requester provenance** [SPEC BCP l.387]: what a dialog records about who asked (the view or backend, a link) is
  kept apart from the authenticated consumer whose authority the approved operation runs under.
- **The administrative path** that applies an approval, and how it authenticates the approving principal
  [SPEC BCP l.385], is logosd's: its `docs/DEPLOYMENT.md` §17 ("The administrative path"). The shell applies
  approvals through it, not by a path of its own.
- **How they are built:** under the profile's rules for trusted dialogs (§7.6 there). Every key typed into a dialog
  stays there: each is a Widgets dialog of the shell's own, owned by the shell's window and window-modal (a sheet on
  macOS), never QML in a window that shows views. Each uses `logos-qt-host`'s trusted-dialog helper: it ends a
  half-typed shortcut when it becomes active, claims its keys (all but the menu bar's question on macOS and its own
  mnemonics elsewhere), and while it is open the host refuses view-window activation. The Qt host also installs the
  combined shortcut matcher. Secrets go into a control whose buffer can be erased.
- **Where they run:** in the shell's process; on macOS and Windows that is the shared `ui` host (§5).

## 4. What a view may show

- The profile's rules hold as written (§7 there): its own surface and nothing else; native menus off; menus and
  dialogs inside its own area; no file dialog, network or native code of its own.
- Basecamp adds: a view's `view.cbor` title appears in the app list and in dialogs only as the app's own text.
- **What Basecamp cannot stop:** a view can draw a look-alike of a Basecamp dialog inside its own area, on every
  platform, and nothing tells the person it is not Basecamp's.

## 5. The departure from the amended BCP §5.4

The amendment says that an approval presentation SHOULD NOT be a member of a host group. **On macOS and Windows,
Basecamp departs from it**: the shell, which holds every trusted dialog, shares `ui` with the views the operator
trusts. That keeps one window without off-screen rendering, which the owner ruled out.

- **What can control the dialogs there:**
  - every member of `ui`: a view in `ui` can read and act with the shell's memory and bindings, approve grants and
    permissions and install or uninstall packages in the person's name, and read the secrets typed into the shell's
    prompts;
  - every process of the same user: on Windows by sending input to the shell's window or writing into its memory;
    on macOS by synthetic input from any program the person has given the Accessibility permission (giving it to
    Basecamp itself would extend that to every member of `ui`, which runs under Basecamp's name);
  - on Windows, every app's backend, since backends there are not sandboxed.
- **So "trust this app to share Basecamp's window"** says, in plain words, that the app can do anything Basecamp can,
  including approving and installing in the person's name and reading the passwords typed into Basecamp. On Windows
  the install step says the same of every app, whether or not it has a view, and declining the trust step there only
  keeps the view from opening.
- **Linux does not depart:** the shell is in no host group, and each view reaches it only through its channel.
- A separate consent module, outside `ui`, would close the first item and only that; it is not in the initial
  release.

## 6. Activation [SPEC BCP l.389-394]

External activation is a `basecamp://` link opened anywhere on the machine. [IMPL; B1 builds it]
- **Mechanism.**
  - **macOS:** on a cold start the system gives the link to the launcher; while the shell's Qt host runs, to that
    host directly, as an open-URL event the shell receives.
  - **Linux and Windows:** each link starts the launcher, whether Basecamp runs or not.
  - **The launcher** starts what is missing (the node, in Managed mode, and the shell), waits for the shell's
    window, hands the link to the shell and exits. It hands the link by calling the shell's link method with
    `logosctl call`, which goes to logosd's `lcn_call` module (logosd `docs/DAEMON.md` §7a), with the link's text on
    standard input (`@-`), never on the command line, where other programs can read it in the process list.
  - **`lcn_call`'s grant** names the shell's link contract alone, a contract of its own beside the shell's others,
    and never `consent_prompt`: otherwise `logosctl call` could open a secret prompt and print the answer in a
    terminal. So the shell's grants are written explicitly, not left to logosd's automatic grants for a package
    instance created at run time, which cover every contract of the package (logosd `docs/DAEMON.md`, "Option 2
    protected auto-grants").
- **Admission.** The consumer of that call is `lcn_call`; the link is only its argument, application input
  [SPEC BCP l.390, l.394]. It becomes an intent submitted on behalf of a requester the shell mints for links, never
  the shell itself and never the caller, so the chooser always applies. A link reaches only what providers opted in
  to with `"web": true`; anything else answers `unavailable` ([app-to-app intents](app-to-app-intents.md), "Opening
  an app from a link outside Basecamp").
- **Selection** [SPEC BCP l.391-393]. A link names an intent or an app by name, never an artifact, a module-instance
  identity or a grant. It resolves to an installed package's accepted module declaration, started through Runtime
  Control under the Runtime's own identity, lifecycle, authority and realization checks, and realized through the
  bound Module Loader before any of the app's code runs. On macOS and Windows only a view that `ui` admits opens.
- **Presentation handoff.** The started view's surface reaches the shell in the profile's form for the platform
  (form A or B); the link carries none.
- **Failure.** Each outcome is shown in the shell and logged; nothing goes back to the link's source. A link that
  arrives before the shell knows what apps provide waits for that, with a deadline, and reports failure rather than
  vanishing. If the node cannot be reached or the shell does not start, the launcher says so in a window of its own,
  since the shell is not there to.

## 7. After a shared failure

- On macOS and Windows one view can end the `ui` host, and with it the shell and every other view (profile §9:
  plain QML can crash Qt, and on 6.10.2 corrupt its memory). On Linux it ends only its own host. If the shell's
  host ends there, the views it shows run on without a surface until the restarted shell restarts them (profile §4).
- The recovery (who restarts the members, in which order, how retries count when one member keeps crashing the
  host) is documented by logosd's step D2 in its `docs/DEPLOYMENT.md`, as the amended BCP §5.4 asks. The shell's
  restart is the only remedy; what the members held in memory is lost.

## 8. Limits by platform

- **All platforms:** look-alikes (§4); a blind click by timing (the profile's §9; a short delay on confirm buttons is
  deferred by the owner); no prompts in remote mode: a backend on a node reached through remote facades cannot route
  to `consent_prompt`, so such an action fails and the app tells the person it needs a local node. "Basecamp isn't
  open" is the same case.
- **macOS:** the first two items of §5; the clipboard is readable by every view in `ui` with no action by the person;
  files a `ui` view writes through `TextEdit`, `Canvas.save` or `grabToImage` can be any file the person can write.
  Until B1 (design note O15): the port's confirmations are QML in the shell's window, beside the views that run in
  the shell's process (the operator-marked apps), and those views' shortcuts can take Return, Esc and plain letters
  from a confirmation. Such a view can block the keyboard there, though it cannot confirm anything; the mouse still
  works. B1's Widgets dialogs, with the trusted-dialog helper (§3), end it.
- **Windows:** all of macOS's, and the profile's mnemonic limit (§9 there): a `ui` view's `Action` on the letter of a
  trusted dialog's own button runs, though it types nothing. Every backend runs as the user: permissions that the
  operating system enforces elsewhere do not hold, and grants between apps hold only while backends are honest. An
  unsandboxed process can replace a module's staged copy between the Loader's check and the load.
- **Linux:** a view has no clipboard, cannot write outside its sandbox, and reaches the shell only through its
  channel; the shell's Wayland server is what is left to attack. Under X11 the shell itself, not a view, could send
  input.
- The specs' general point: a shared user identity is not an isolation boundary (TRANSPORT l.1088-1091).

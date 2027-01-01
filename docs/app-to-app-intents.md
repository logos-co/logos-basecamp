# App-to-app intents in Logos Basecamp

*Read this if you are writing a Logos app, reviewing the capability-routing design, or integrating `basecamp://` deep
links.*

---

## 1. What this is

An app can ask for a capability without knowing which app or module provides it.

The calling app's backend (`<app>_backend`) never names a specific wallet or provider, never links against one, and
never learns which providers are installed. `intents_module` holds the pending request, and `basecamp_shell` (acting
as the presenter) resolves candidates, asks the user, starts and raises the chosen provider, and routes a single
result back to the caller alone.

What that buys is apps that compose without knowing about each other. A chat app gains the ability to send funds the
day a wallet is installed — no release, no dependency, no agreement between teams beyond the intent name
`wallet.send`. Remove the wallet and the chat app receives a clear `unavailable` instead of failing to start.

Every restriction in the mechanism is load-bearing:

- **A request names a capability, never a provider**, so an app cannot come to depend on one or use requests to
  enumerate installed apps.
- **Exactly one provider services a request**, chosen by the user. No broadcast.
- **Every request terminates exactly once**, asynchronously, with a typed result envelope (`ok`, `data`, `error`).
- **The user is in the loop for every dispatch that crosses an app boundary**, shown only shell-drawn strings. Three
  dispatches skip the chooser by construction: an app requesting a capability it declares itself, the shell as
  provider, and the shell as requester with a single candidate.
- **Nothing crosses but plain data** (CBOR / JSON values) — no object handles, no callbacks, no live references into
  another process or QML engine.

Two apps never talk directly; each talks through `intents_module`, mediated by `basecamp_shell`. The caller's request
ID never leaves the caller's side — a separate dispatch ID is minted for the provider, so a provider cannot forge a
result for a request it was not given, cannot enumerate other requests, and cannot discover a request exists unless
the user hands it one.

---

## 2. What it covers

| Scenario | What happens |
|---|---|
| One provider installed | Still confirmed by the user — unless the shell is one of the two parties — then started, raised, and handed the request |
| Several providers | Chooser lists them sorted; only the chosen provider ever hears about it |
| Nothing installed, catalog has one | Answers `unavailable`, and separately suggests installing it to the user |
| Nothing anywhere | `unavailable`, held to a 400 ms timing floor so response speed reveals nothing |
| Caller never declared the intent | `not_declared`, immediately |
| Payload is the wrong shape | `bad_request` — fix what you sent rather than retrying |
| User dismisses the chooser | `cancelled`, distinct from "nobody was there" |
| Provider declares but fails to answer | `timeout` after 20 s (unaccepted) or 10 min backstop (accepted), with a warning logged |
| The shell is the provider | `basecamp.repositories.manage`, `basecamp.settings.open`, `basecamp.apps.open`, `basecamp.apps.launch`, and the three `basecamp.confirm_*` intents are serviced by `basecamp_shell` |
| A `basecamp://` link is opened | Delivered to `basecamp_shell_link.open_link` via stdin (`url=@-`) and routed under a dedicated link requester, never the shell's own identity (§7) |
| Requester is not on a restricted intent's allowlist | `unavailable`, floored — indistinguishable from "nothing provides it" |

**Not yet:** multi-provider fan-out (`cardinality: "all"` is reserved), "always use this app" defaults (needs a
revocation UI and per-intent non-rememberable flags), and cross-device intent dispatch.

---

## 3. Architecture & flow

Intents are split between a headless core module and Basecamp's shell presenter:

- **`intents_module`** (`logos-intents-module`): Core Logos module owning the intent registry, pending queue,
  per-caller request/dispatch isolation, and event notifications (`intent_requested_event`, `intent_resolved_event`).
- **`basecamp_shell` presenter** (`app/intents/IntentsModuleHost.{h,cpp}`, `app/intents/IntentsEventFeed.{h,cpp}`,
  `app/IntentBroker.{h,cpp}`, `app/IntentRegistry.{h,cpp}`, `app/ShellIntents.{h,cpp}`): Claims `intents_module` on
  startup, watches pending intents, enforces user-attention and consent rules, starts and focuses chosen providers,
  and executes shell-owned intents.

```text
  invoke_intent ──► payload not canonical? ───────────► bad_request  (floored)
       │
       ├──────────► not declared in uses? ────────────► not_declared (instant)
       ▼
    resolve ──────► nobody installed ─────────────────► unavailable  (floored)
       │                                                 └─ shell may separately
       │                                                    offer a catalog install
       ▼
    Accepted ──► AwaitingChoice ──► Activating ──► Dispatched ──► result to caller
                      │                                 │
                      └─ dismissed ► cancelled          └─ spec mismatch ► bad_request
```

### Presenter behavior in `basecamp_shell`

1. **Event-driven observation (`IntentsEventFeed`):** `basecamp_shell` reads `list_pending_intents` immediately after
   claiming `intents_module`, on every `intent_requested_event` and `intent_resolved_event`, and whenever the shell's
   connection is re-established. A 15-second timer runs only as a fallback.
2. **Attention gating (`--intents-attention`):** Every incoming request waits in `pending` until the shell opens it:
   - `bundled` (default): opens requests from bundled packages immediately; third-party requests open only after a
     recent user click or key press inside the asking app's view (within 2 seconds, one request per click).
   - `interactive`: requires a recent user click/key press for all requesters, including bundled packages.
   - `immediate`: opens every request immediately (available only in developer/inspector builds).
3. **One chooser on screen (`IntentChooserQueue`):** Concurrent requests queue so a second request can never swap a
   dialog out from under the user's pointer.
4. **Provider activation:** When the user selects a provider, the shell starts its backend and view (waiting up to
   45 s for readiness) before dispatching. A provider that fails to start answers `unavailable`.
5. **General vs. confirmation intents:**
   - A `general` request naming `basecamp_shell` as provider runs the shell's handler and answers via `respond_intent`.
   - A `confirm-*` request (`basecamp.confirm_install`, `basecamp.confirm_uninstall`, `basecamp.confirm_upgrade`)
     opens the shell's trusted confirmation flow and executes the confirmed store operation via `StoreOrder` (§4).
   - Requests removed from the pending list (answered, cancelled, or expired) automatically close any open dialog
     bound to that request ID.
6. **Shell-initiated requests:** Basecamp's own UI actions (Welcome page tiles, search, install offers) submit
   `invoke_intent` and collect outcomes via `get_intent_result`. Pending shell requests are cancelled via
   `cancel_intent` on quit. View requests are never sent under the shell's identity.

### Bounds, payloads & naming

- **Bounds:** Broker-minted failures are held to a **400 ms floor** so timing cannot probe installed apps. Provider
  activation times out at **45 s**. Unaccepted dispatches time out at **20 s**; accepted dispatches have a **10-minute
  backstop**.
- **Payloads:** Plain data only — <= 8 levels deep, <= 1,000 nodes, strings <= 64 KiB, keys <= 64 chars, integers
  within +/-(2^53 - 1). Checked on both request and response.
- **Names:** `namespace.verb` (2–4 dot-separated segments, 3–64 chars, lowercase ASCII with single underscores),
  matched byte-exactly with no case folding or Unicode normalization. Two namespaces are reserved and refused from
  any package declaration: `logos.*` (platform) and `basecamp.*` (this shell).

---

## 4. Providing a capability & shell intents

An app declares the capabilities it provides and uses on its backend module (`<app>_backend`) manifest:

```json
"provides": [
  {
    "intent": "wallet.send",
    "params": [
      { "name": "to",     "type": "string", "required": true },
      { "name": "amount", "type": "number", "required": true },
      { "name": "memo",   "type": "string", "required": false }
    ]
  }
]
```

- **`provides` travels into the signed `.lgx` manifest** and catalog index so Basecamp can offer to install a missing
  provider. `uses` is not published in the catalog.
- **`params` is enforced** against the chosen provider's declaration just before dispatch; mismatches return
  `bad_request` without reaching the handler. Undeclared extra fields pass for forward compatibility.
- **Declaring without handling** produces `timeout` and logs a warning naming the module.

### Shell-provided intents

Registered in code (`ShellIntents::registerWith`), split into two strict groups:

| Intent | Kind | Hand-off |
|---|---|---|
| `basecamp.repositories.manage` | navigation | yes |
| `basecamp.settings.open` | navigation | yes |
| `basecamp.apps.open` | navigation | yes |
| `basecamp.apps.launch` | navigation, takes `{ "app": ... }` | yes |
| `basecamp.confirm_install` | trusted confirmation dialog, restricted | no |
| `basecamp.confirm_uninstall` | trusted confirmation dialog, restricted | no |
| `basecamp.confirm_upgrade` | trusted confirmation dialog, restricted | no |

- **Navigation intents must remain navigation-only** because the shell skips the chooser when the shell itself is the
  only provider. `basecamp.apps.launch` returns a constant `ok` on the timing floor regardless of whether the named
  app is installed, preventing installed-app enumeration.
- **Confirmation intents are restricted to the installer slots** (`app_manager_ui` / `package_manager_ui` and their
  backends, derived from `app/interfaces/DefaultApps.h`). Any other requester receives `unavailable` on the timing
  floor.

### Store execution (`StoreOrder`)

When a confirmation intent arrives from `intents_module`, **the shell executes the mutation it confirms; the installer
app only asks** (`app/lcn/StoreOrder.{h,cpp}`):

1. Before showing the confirmation sheet, `basecamp_shell` inspects the package and records its manifest commitment
   (and for Q5 views, runs `ViewPackageVerifier` — format-1 stub hash, `QmlChecker`, and refusal of `qt_view.config`
   defaults).
2. The sheet displays the Runtime-authenticated requester identity and package metadata from the Package Manager —
   never trusting requester-supplied `signer_kid`, `permissions`, or `summary` strings.
3. Immediately before executing an approved install or uninstall, the shell re-queries `list_pending_intents` once;
   if the request was withdrawn or expired while the user was deciding (or if the listing fails), nothing is changed
   and the user is informed.
4. On approval, `StoreOrder` installs via `lcn_call`, verifies that the installed commitment matches what the sheet
   showed (rolling back on mismatch), pins the module with `expected_manifest_root`, creates the instance (or has
   `logosd` make it with what the app stored before it was removed, if the person chose that on the sheet), writes
   protected `resource_folder` config via `configure-module-install`, and grants provider access.
5. `ConfirmationQueue` serializes package mutations so only one store change runs at a time, supporting ticketed
   follow-up approvals (`PlanBasis`) re-validated on a fresh installed-package read before execution.
6. Uninstalls follow `UninstallOrder` (stopping real instances in dependency order before removing the package).
   In-place upgrades are refused until they keep the app's data. What an uninstalled app has stored stays; where
   `logosd` has `kept-states` and `upgrade-instance`, the next install of the app offers it back.

---

## 5. Requesting a capability & error codes

```json
"uses": [ { "intent": "wallet.send" } ]
```

Entries must be JSON objects; bare string arrays are rejected and logged as diagnostics.

Every request resolves with `{ ok, data, error }`, where `error` is one of six closed codes:

| Code | Meaning | Who can send it |
|---|---|---|
| `not_declared` | Intent is not listed in the requester's `uses` | shell / `intents_module` |
| `unavailable` | No provider exists, **or requester is not permitted** | shell / `intents_module` |
| `bad_request` | Request `params` failed validation | shell / provider |
| `cancelled` | User dismissed chooser, or provider cancelled | shell / provider |
| `timeout` | Provider did not answer within deadline | shell / provider |
| `failed` | Provider reported an execution failure | shell / provider |

Any unknown error string returned by a provider is coerced to `failed` so free-form text cannot leak across the
boundary.

---

## 6. Returning to the caller & hand-offs

When a provider **answers** (success or cancel), the shell returns the user to the requester app unless one of five
guards suppresses auto-return:

| Guard | Prevents |
|---|---|
| `didNavigate` | Returning from a request that never switched away from the requester |
| `isHandoff` | Leaving a destination declared `"handoff": true` (navigation intents) |
| `isAppFrontmost(provider)` | Dragging back a user who already switched to another app |
| `isAppLoaded(requester)` | Reloading an app the user closed in the meantime |
| `anyDialogOpen()` | Navigating out from under an active shell dialog |

A **400 ms dwell floor** prevents jarring visual flicker on instant responses, and a **circuit breaker** (3 automatic
returns in 10 seconds) disables auto-return for the session to stop intent ping-pong loops. Non-user completions
(timeouts, teardown, floor refusals) never move the user.

---

## 7. Deep links (`basecamp://`)

External `basecamp://` links use three forms:

- `basecamp://` — raises Basecamp without submitting an intent
- `basecamp://app/<name>` — shorthand for `basecamp.apps.launch`
- `basecamp://intent/<name>?p=<base64url JSON>` — general intent form (base64url JSON preserves parameter types)

### Delivery & security invariants

- **macOS:** Cold-start links go to `LogosBasecamp` (via `CFBundleURLTypes`); links opened while `lcn-qt-host` is
  running arrive directly at `basecamp_shell` as open-URL events.
- **Linux & Windows:** Every link launches `LogosBasecamp` (`~/.local/share/applications` `.desktop` entry using
  `$APPIMAGE` on Linux; `HKCU\Software\Classes\basecamp` on Windows). The launcher ensures `logosd` and
  `basecamp_shell` are running, delivers the URL via `logosctl call` to `basecamp_shell_link.open_link` with `url=@-`
  on stdin (never argv), and exits.
- **Separate contract & least privilege:** `lcn_call` is granted access only to `basecamp_shell_link`, never to
  `consent_prompt`.
- **Dedicated link requester:** A link never inherits the shell's requester identity. Under `intents_module`, links
  are restricted to Basecamp's web-reachable intents (`ShellIntents::kWebReachableIntents`); links targeting arbitrary
  app intents are refused until `intents_module`'s wire format carries an explicit link-requester marker.
- **Cold-start parking:** Links arriving before the first registry rebuild are parked with a deadline so they do not
  falsely fail `unavailable`.
- **No return channel:** Outcomes are shown in the shell and logged; nothing is returned to the originating browser or
  caller.

---

## 8. Known limitations & reference

### Known limitations

- **Catalog signatures:** While `.lgx` manifests carry COSE signatures and `PublisherKeyring` verifies signers at
  install, unsigned community packages show an explicit warning in the chooser and confirmation sheets; channel
  provenance (`repositoryLabel` / `repositoryLink`) is displayed as informational context, not publisher proof.
- **Timing floor:** The 400 ms floor stops trivial timing probes, not statistical side-channel analysis.
- **Provider UI fidelity:** Once dispatched to a provider app, the provider renders its own screen inside its view
  area; the shell cannot verify that the provider's UI faithfully reflects the request payload.
- **No pending-requests panel yet:** Third-party requests that arrive without a qualifying user click wait in the
  pending queue until they expire (`cancelled` after 30 minutes).
- **Attention rule:** Core modules without a view cannot receive user clicks; apps should initiate user-facing
  intents from their `<app>_backend` in response to an interaction in their view.

### Code reference

| Component | Location |
|---|---|
| `intents_module` presenter & feed | `app/intents/IntentsModuleHost.{h,cpp}`, `app/intents/IntentsEventFeed.{h,cpp}` |
| Registry, broker & chooser queue | `app/IntentRegistry.{h,cpp}`, `app/IntentBroker.{h,cpp}`, `app/IntentChooserQueue.{h,cpp}` |
| Shell intents & allowlists | `app/ShellIntents.{h,cpp}`, `app/interfaces/DefaultApps.h` |
| Confirmation queue & store execution | `app/ConfirmationQueue.{h,cpp}`, `app/lcn/StoreOrder.{h,cpp}`, `app/lcn/UninstallOrder.{h,cpp}` |
| Deep-link delivery & parsing | `launcher/LinkDelivery.{h,cpp}`, `contracts/basecamp_shell_link.cddl`, `app/links/` |
| Shell dialogs | `src/Basecamp/Shell/Intent*Dialog.qml`, `src/Basecamp/Shell/OverlayDialogs.qml` |

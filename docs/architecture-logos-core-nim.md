# Logos Basecamp Architecture (`logos-core-nim`)

This document describes the architecture of **Logos Basecamp** on `logos-core-nim` and `logosd-nim`: where every process lives, who owns and supervises its lifecycle, how Capability Authority policies isolate modules, how sandboxed Qt-free C++20 backends communicate with QML views, and how host-mediated intents, Powerbox file streaming, and Linux Wayland view isolation work end to end.

---

## 1. Architectural Shift: From QtRO Plugins to `logos-core-nim`

The migration replaces in-process Qt plugin loading and Qt Remote Objects (`QtRO`) with a strict process-isolated, capability-authorized architecture:

| Aspect | Legacy Basecamp (v1) | Logos Basecamp (`logos-core-nim`) |
|---|---|---|
| **Core Runtime** | Legacy C++ core + `LogosAPI` / `TokenManager` | `logos-core-nim` runtime hosted inside `logosd` (`logosd-nim`) |
| **UI Backend ABI** | Qt-linked plugins & `Qt6::RemoteObjects` `.rep` | Qt-free C++20 `logos-sdk-cpp` modules with CDDL contracts (`.lcnbd`) |
| **Backend Isolation** | Shared process / QtRO host | Isolated `logos-module-host` processes (`placement: "sandbox"` for UI backends, `"process"` for core nodes) |
| **Shell ↔ Daemon IPC** | QtRO sockets + bearer tokens | One view instance per UI app (module `basecamp_view`, wire `logos-core-nim.ui-view.v1`, peer-UID verified, zero leaked route handles); the shell's own `basecamp_shell`; administration over `logosctl.sock` and `lcn_call.sock` |
| **List Models** | QtRO `QAbstractItemModelReplica` | `CborListSource` (`logos-view-module`) → `CborListModel` (`logos-view-module-runtime`) via revisioned CBOR snapshot + delta events (`lcn_ui_model.cddl`) |
| **UI Packaging** | Unverified plugin directories + `metadata.json` | Signed **LGX v1** packages (`basecamp-app.cbor`, `<backend>.lcnbd`, BLAKE3-256 `artifacts.cbor`) |
| **QML Views** | In-process QML engine | `QmlSandbox` (URL interceptor + deny-all NAM) as a second line, not a boundary + Linux out-of-process `basecamp-qml-host` over socketless `WAYLAND_SOCKET` (not yet confined). Only apps the operator marks open a view |
| **Hygiene Enforcement** | Convention | Build-time Nix gates: `symbol-gate` (zero Logos symbols in `main_ui`) and `link-gate` (zero legacy core/QtRO linkage) |

---

## 2. System Topology & Process Boundaries

Every component lives in a well-defined OS process with explicit IPC channels and least-privilege Capability Authority boundaries.

```mermaid
flowchart TB
    subgraph ShellDomain["Host Shell Process Domain (Qt6 GUI)"]
        BC["LogosBasecamp (Qt6 Host Shell)\nLcnCoreRuntime · MainUIBackend · IntentRegistry\nSensitivePrompt · ShellClient · ViewConnection per app"]
        MAINUI["main_ui plugin\n(zero Logos symbols, symbol-gate)"]
        INPROC["InProcessQmlSurface\n(apps in ui_views.in_process only)\nQmlSandbox + LogosQmlBridge v2"]
        WCOMP["WaylandProcessQmlSurface\n(Linux QWaylandQuickCompositor)"]
        BC --- MAINUI
        BC --- INPROC
        BC --- WCOMP
    end

    subgraph LinuxViewHost["Linux Out-of-Process View Host (1 per UI app)"]
        QHOST["basecamp-qml-host\nQmlSandbox + LogosQmlBridge v2\ninherited view fd, private XDG_RUNTIME_DIR"]
    end

    WCOMP <-->|"WAYLAND_SOCKET (socketpair) + control-fd PING/PONG/PICK + output pipe"| QHOST

    subgraph DaemonDomain["Daemon Process Domain (logosd-nim)"]
        LOGOSD["logosd (Logos Core Runtime)\nOrchestrator · Capability Authority · Runtime Control"]
        KEYH["logos_keyholder\n(isolated key custody)"]
        REMOTE["logos_remote\n(mTLS remote transport)"]
        SHELLV["basecamp_shell\n(basecamp_view: the shell's targets)"]
        VIEWS["an app's view instance, one per UI app\n(basecamp_view: that app's backend only)"]
        CLI["lcn_call\n(describe, Inspector calls, grants, removal)"]
        LOGOSD --- KEYH
        LOGOSD --- REMOTE
        LOGOSD --- SHELLV
        LOGOSD --- VIEWS
        LOGOSD --- CLI
    end

    BC <-->|"basecamp-shell.sock (ui-view.v1, shell role)"| SHELLV
    BC <-->|"run/views/v<pair>.sock (shell role: files)"| VIEWS
    BC <-->|"lcn_call.sock (cli.v1, pipes passed)"| CLI
    BC <-->|"logosctl.sock (DaemonCtlClient / logosctl)"| LOGOSD
    QHOST <-->|"inherited view fd (view role, its app's backend)"| VIEWS

    subgraph CompanionHosts["Companion Module Hosts (logos-module-host)"]
        PM["package_manager"]
        LSTORE["lcn_local_store"]
        HFETCH["https_fetch"]
        INTENTS["intents_module"]
    end

    subgraph UiBackendHosts["Sandboxed UI Backends (logos-module-host, placement: sandbox)"]
        PMUI["package_manager_ui_backend"]
        AMUI["app_manager_ui_backend"]
        STUI["storage_ui_backend"]
        DDUI["delivery_demo_backend"]
        BCUI["blockchain_ui_backend"]
        OMUI["openmetrics_ui_backend"]
        CHUI["chat_ui_backend"]
    end

    subgraph CoreNodeHosts["Core Protocol Modules (logos-module-host, placement: process)"]
        STOR["storage"]
        DELIV["delivery"]
        CHAIN["blockchain"]
        RLN["rln · lez_rln · membership_alloc"]
        OM["openmetrics (127.0.0.1:9464)"]
        CHAT["chat (chat_module, logos-sdk-rust + libchat)"]
    end

    LOGOSD <--> CompanionHosts
    LOGOSD <--> UiBackendHosts
    LOGOSD <--> CoreNodeHosts
```

### Process Ownership & Runtime Supervision Matrix

| Process / Binary | Spawned & Supervised By | OS Isolation / Placement | Primary IPC Channels | Lifecycle Notes |
|---|---|---|---|---|
| **`LogosBasecamp`** | User / desktop launcher | Normal desktop user process | Connects to `logosctl.sock`, `lcn_call.sock`, `basecamp-shell.sock` and, per open app, the shell role of `run/views/v<pair>.sock`; embeds `QWaylandQuickCompositor` on Linux | Owns UI chrome, host-consent dialogs (`SensitivePrompt`, `QFileDialog`), and `LcnCoreRuntime` |
| **`basecamp-qml-host`** *(Linux)* | `WaylandProcessQmlSurface` inside `LogosBasecamp` (1 child per opened UI app) | Separate Qt6 process, confined by core's view-host entry (`lcn_view_host_confine`, G1060) before Qt starts: Landlock (ABI 3 or higher), seccomp, `NO_NEW_PRIVS`; read only to its app root, Basecamp's own files (the Nix store, or a portable bundle's `lib/`) and the system's fonts, no network, no programs, no writable folder. It reports `CONFINED <abi>` first or the shell ends it. The gate (§7.2) passed, so it opens every app's view | Three inherited sockets and nothing else: `WAYLAND_SOCKET=<fd>` (socketpair), `--control-fd` (2 s `PING`/`PONG` watchdog, file picks) and `--view-fd` (its app's view instance, view role). Stdin is `/dev/null`; stdout and stderr are one socket the shell logs. No `XDG_RUNTIME_DIR`, no `HOME` | Killed and respawned cleanly by parent shell on crash or QML infinite loop (`while(true){}`); a new start gets a new view connection |
| **`logosd`** | **Managed mode:** spawned & owned by `LcnCoreRuntime` inside `LogosBasecamp`<br/>**External Local mode:** spawned externally (e.g., `lcn-node` or user)<br/>**Remote mode:** runs on remote host | Daemon process (`0700` session dir, `0600` config & sockets) | Serves `ctl.sock` (`logosctl` / `DaemonCtlClient`), hosts Runtime Control, Capability Authority, and orchestrator | In Managed mode, torn down cleanly on Basecamp exit. In External/Remote mode, Basecamp never stops the daemon |
| **`logos_keyholder`** | `logosd` | Dedicated child helper process | Internal authenticated IPC with `logosd` | Isolates runtime signing/identity keys from module code |
| **`logos_remote`** | `logosd` | Dedicated child helper process | mTLS listener/connector + internal IPC with `logosd` | Handles remote Runtime enrollment and transported routes (`--node-mode remote`) |
| **`basecamp_shell`** & **the apps' view instances** (module `basecamp_view`) | `logosd` (daemon-config `ui_views`; `basecamp_shell` at start with `auto_start`, a view instance per UI app, paired with its backend at install and started when the app opens) | Hosted module instances inside `logosd` runtime | `basecamp_shell`: `basecamp-shell.sock` (one shell connection; targets `package_manager` and, when configured, `intents`). A view instance: `run/views/v<pair>.sock` (one view and one shell connection; one target, its app's backend). `0600`, peer-UID checked; routes stay inside the Runtime | logosd's `view-pairs` (on `logosctl.sock`) says which view instance belongs to which app; a view instance's id is the Runtime's, and its `ready` names it |
| **`lcn_call`** | `logosd`, started on first use (the shell asks `logosctl.sock` to start it) | Hosted module instance | `lcn_call.sock` (`logos-core-nim.cli.v1`): the shell passes a stdout and a stderr pipe and reads a JSON envelope | Describe, the Module Inspector's calls, grant listing and revocation, package removal; what it may do is the operator's rules |
| **`logos-module-host` (UI Backends)** | `logosd` orchestrator | `strategy: "hosted_dynamic"`, `placement: "sandbox"` (OS sandbox + zero filesystem/ambient privileges) | Internal framed module-host IPC to `logosd`; calls core modules exclusively over Capability Authority routes | Each UI app backend (`storage_ui_backend`, `delivery_demo_backend`, `blockchain_ui_backend`, `openmetrics_ui_backend`, `chat_ui_backend`, `package_manager_ui_backend`, `app_manager_ui_backend`) runs in its own isolated host process |
| **`logos-module-host` (Core Protocol Modules)** | `logosd` orchestrator | `strategy: "hosted_dynamic"`, `placement: "process"` (dedicated per-module OS process + `0700` per-instance state dir) | Internal framed module-host IPC to `logosd`; P2P / network sockets per module config (`chat` calls `delivery` over CA routes and reaches the contact registry over HTTPS) | Clean shutdown coordinated by W3-S `orchestration.preparations` (`prepare_grace_ms: 20000`) |

---

## 3. Node Connection Modes & Daemon Lifecycle

`LcnCoreRuntime` (`app/lcn/LcnCoreRuntime.cpp`) supports three connection modes, selectable via CLI flags (`--node-mode`, `--session-dir`, `--remote-*`) or **Settings → Node Connection**:

```mermaid
flowchart LR
    START["LogosBasecamp Startup"] --> MODE{"Node Mode"}

    MODE -->|"managed (default)"| M1["Session dir of its own:\n<data dir>/node, or ~/.lcn-bc/<8 hex>\nwhen that is too long for sun_path"]
    M1 --> M2
    M2["Generate daemon-config.cbor\n(ui_views + companion modules +\nembedded PM and AppMgr backends)"]
    M2 --> M3["Spawn bundled logosd subprocess\nWait for logosctl.sock"]
    M3 --> CONN["Connect DaemonCtlClient\n+ ShellClient (basecamp_shell)\n+ LcnCallClient (lcn_call.sock)"]

    MODE -->|"external (--session-dir)"| E1["Read ui_views from daemon-config;\nverify logosctl.sock (peer UID match)"]
    E1 --> CONN

    MODE -->|"remote (--node-mode remote)"| R1["Connect via logos_remote mTLS\nto remote endpoint + verify runtime ID"]
    R1 --> CONN

    CONN --> READY["Discover installed LGX v1 apps\nRegister IntentRegistry + open sessions"]
```

- **Managed mode**: Logos Basecamp owns the full lifecycle of a local `logosd` process, writes a `0600` `daemon-config.cbor` with BLAKE3-256 hashes of all bundled artifacts, creates an empty `logos-core-nim.catalog.v1` in `lcn_local_store`, and shuts `logosd` down cleanly when Basecamp exits.
  - **Where the node lives.** The node's session is a directory of its own, `<data dir>/node`, never the data directory itself. When that path is too long for the node's Unix sockets (75 bytes on macOS, 79 on Linux: logosd's bound, DECISIONS G58), it is `~/.lcn-bc/<8 hex>` instead, which is persistent and owner-only. It is never under `/tmp`, which the OS clears.
  - **Nothing is deleted.** Basecamp initializes a session only where the directory is absent or empty. A node directory that holds files but no runtime state is refused with a message, and the user decides what to do with it.
  - **Development trust is off** unless the operator starts Basecamp with `--development-trust` (it then runs `logosctl init --development`, D27). Such a node is **non-production**: logosd says so in its log and every `logosctl` reply, and Basecamp shows a NON-PRODUCTION line under **Settings → Node Connection** and logs a warning. Packages signed with development keys (`devSign`) verify only on such a node.
- **External Local mode (`--session-dir`)**: Basecamp attaches to an already-running `logosd` (such as a 24-module `lcn-node` session). Basecamp reads the session's `ui_views` and interacts with the daemon via `logosctl.sock`, `lcn_call.sock`, `basecamp_shell` and the view instances, but leaves daemon startup/shutdown to the external supervisor. A session whose daemon-config still has the withdrawn `ui_bridge` section is refused by logosd and has to be migrated to `ui_views`.
- **Remote mode (`--node-mode remote`)**: Connects over mTLS via `logos_remote`. Capability Authority enforces `"remote": "never"` on local-only policy classes (for example, `blockchain` `spend`, `keys`, and `pow-mining`), so sensitive host operations cannot be invoked remotely.

---

## 4. Per-App View Connections (`logos-core-nim.ui-view.v1`) and Administration

Each UI app has its own view instance in logosd (module `basecamp_view`; its id is the one the Runtime gave it), which
logosd creates with the app's backend when the package is installed, with the socket `run/views/v<pair>.sock`. The
shell learns the pairs from logosd itself, `view-pairs` on `logosctl.sock` (what `logosctl view-pairs --json` prints:
each pair's app, backend, view, socket, state, and whether it is usable, with logosd's reason when not), and never
reads logosd's state files or builds an instance id. It opens only a pair that is `ready` and usable, starts its view
instance with `start_module` (or `recover_module`) once, and never creates or retires one: a view that fails to start,
or binds no socket, is shown as unavailable and not retried. The instance has one target, its
app's backend, so whoever holds one of its connections can reach that backend and nothing else. The shell has one more
instance of its own, `basecamp_shell`, whose targets are the Package Manager's reads and (when daemon-config names it) the
intents presenter. Administration does not go through any view instance: it is `logosctl.sock` (Runtime Control) and
`lcn_call.sock` (describe, the Module Inspector's calls, grants, package removal).

- **Framing**: 4-byte big-endian unsigned length (maximum **16 MiB**) followed by one deterministic-CBOR map `{msg, protocol}`
  (logosd `logos_daemon/ui_views/ui_view.cddl`).
- **Authentication**: Sockets are mode `0600` in owner-only directories. Both sides check the peer's UID (`SO_PEERCRED` on
  Linux, `LOCAL_PEERCRED` on macOS) before a frame is exchanged.
- **Roles**: the first frame is `hello {role}`. A view instance serves one `view` connection (calls, cancels,
  subscriptions, `read`) and one `shell` connection (`file`, `close_file`); a second connection of a role, or a second
  `hello`, is refused. `ready` names the instance (its own id) and lists its targets by name and contract root, and a
  frame names a target by its index, never a module, an app or an instance.
- **Who holds what** (`app/lcn/`): `ShellClient` keeps the one `basecamp_shell` connection. `ViewConnection` keeps an app's
  shell-role connection and opens a fresh view-role connection for each view. The shell greets both itself, before
  any view exists, and checks each `ready`: the instance is the pair's view, with one target whose contract root is the
  app's. Only then is the view connection resumed in the shell's process for an in-process view, or inherited by
  `basecamp-qml-host`; neither sends a `hello`, so no view chooses its role. `LcnCallClient` runs one `lcn_call`
  command per connection, passing its output pipes as `SCM_RIGHTS`.
- **Files by id**: the shell opens a file the user picked (a regular file only, read-only), sends its descriptor in a
  `file` frame on the app's shell-role connection and gets a `file_id`, which the view reads with
  `read {file_id, offset, length ≤ 1 MiB}`, one read in flight at a time; the view connection takes no descriptors.
  Every id dies with either connection, `close_file` or the instance's stop, and is never reused. `logos.streamUpload`
  reads the first chunk before it calls the backend's `upload_init`, so an id that is already dead never reaches the
  backend; one that dies mid-upload fails the upload with the relay's code, and the backend's partial upload is its
  own to drop.
- **What files by id cost** (Fable's review, G974): the bytes cross the relay and then the view's QML engine, so a file
  is copied twice before it reaches the backend; and a secret file (a key, a backup) lands in memory that nothing
  wipes, in logosd's relay and in the view's process, unlike a call marked `sensitive`.
- **A mismatch ends the app's view**: when a view socket answers as another instance than the pair's view, or with
  another contract than the app's, the shell closes both connections, shows the app as unavailable, and spawns no
  view host.
- **An open view is checked again** (`app/PluginLoader.cpp`, Fable's Q9 with N1 and N2): the shell reads `view-pairs`
  when it opens a view, right before and after the view's files load, whenever the installed set is read again, and
  every 3 s while a view is open. A view whose opening no longer holds closes, with why. A view is not kept open on no
  check: three failed reads in a row, the first of them 30 s old, close every open view. A failed read more than 30 s
  after the one before it starts the count again, so a machine that slept does not close its views on waking. A
  `busy` answer from logosd is asked again within one read of at most 10 s, so a node that is only busy fails nothing.
- **Known follow-up** (Fable's note on N2, planning 2026-12-10): only the 3 s poll reads off the window's thread. The
  opening's read, the two reads around the files, and the re-check after the installed set is read run on it, so a
  busy node can hold the window for up to 10 s each. They are to read off the window's thread, as the poll does.

### Security Invariants

1. **Zero leaked capabilities**: route handles and route tickets never leave logosd; the wire carries request,
   subscription and file ids only.
2. **One app, one backend**: a view connection reaches its own app's backend and nothing else; the view names no
   target, app or instance. `basecamp_shell`'s methods are not reachable from a view connection.
3. **Sensitive buffers**: a call marked `sensitive` (or a `_sensitive` method) has its wire frames and decoded buffers
   wiped after use on both sides.
4. **Placement (Q-C (a))**: a view that runs in the shell's process, or in a view host that is not confined, has the
   shell's authority. Only apps the operator lists in daemon-config `ui_views.in_process` (protected, never a field of
   the package) open that way; any other app is refused and the shell says why. Basecamp's managed node lists the apps
   that come with Basecamp. **For a marked app, its screens are not confined: they can do what you can, such as read
   and write your files, start programs and reach the network** (§7).

---

## 5. How QML Views Communicate with Module Backends

Because UI backends are **Qt-free C++20** shared libraries running in sandboxed `logos-module-host` processes, they never touch Qt types (`QObject`, `QVariant`, `QAbstractItemModel`). Instead, the **CDDL contract** (`.lcnbd`) acts as the single source of truth, and `LogosSdkQt::qt` + `LogosQmlBridge` v2 dynamically project that contract into idiomatic QML objects on the host side.

### Class & Component Layering

```mermaid
classDiagram
    class QmlView["UI App QML (Main.qml)"] {
        +logos.module("storage_ui_backend")
        +logos.model("storage_ui_backend", "manifests")
        +logos.watch(pending, onOk, onErr, onProgress)
        +logos.request(intent, params, cb)
        +logos.streamUpload(fileId, mod, opts, ...)
    }

    class LogosQmlBridge {
        +module(name) QObject*
        +model(mod, modelName, prefetch) QObject*
        +watch(pending, onOk, onErr, onProgress)
        +streamUpload(fileId, mod, opts, ...)
        +request(intent, params, cb)
        +respond(reqId, ok, data, err)
        +isViewModuleReady(name) bool
    }

    class DynamicReplica["logos::qt::DynamicReplica"] {
        -ContractDesc lcnbd
        -AppRouteSession* session
        +qt_metacall() dynamic methods and properties
        +cbor_variant QVariant-to-CBOR conversion
    }

    class CborListModel["logos::qt::CborListModel"] {
        -uint64 revision
        -vector~QVariantMap~ rows
        +roleNames() QHash
        +data(index, role) QVariant
        +applySnapshot(rev, total, rows)
        +applyDelta(prevRev, newRev, ops)
    }

    class RouteSession["logos::qt::uiview::RouteSession"] {
        +submitCall(method, cbor)
        +subscribe(eventName)
        +readFile(fileId, offset, length)
    }

    class BackendModule["Sandboxed app_backend (C++20, Qt-free)"] {
        -CborListSource list_models
        -logos::sdk::RouteSet core_routes
        +handle_call(method, cbor)
        +publish_event(name, cbor)
    }

    QmlView --> LogosQmlBridge : context property "logos"
    LogosQmlBridge --> DynamicReplica : caches per backend
    LogosQmlBridge --> CborListModel : binds snapshot + delta
    DynamicReplica --> RouteSession : call / subscribe
    CborListModel --> RouteSession : snapshot / delta_event
    RouteSession ..> BackendModule : view fd -> the app's view instance -> logosd -> logos-module-host
```

### 5.1 End-to-End Async RPC & Scoped Progress Flow

When a user clicks a button in QML (for example, clicking **Fetch** in Storage or **Send** in Delivery Demo):

```mermaid
sequenceDiagram
    autonumber
    participant QML as "QML View (Main.qml)"
    participant Bridge as "LogosQmlBridge + DynamicReplica"
    participant Client as "RouteSession (view connection)"
    participant UBridge as "the app's view instance (in logosd)"
    participant Runtime as "logosd Runtime + CA"
    participant UIBack as "storage_ui_backend (sandbox)"
    participant Core as "storage (process)"

    QML->>Bridge: backend.fetch(cid, false) + logos.watch(p, onOk, onErr, onProg)
    Bridge->>Bridge: Encode QVariant args to deterministic CBOR and return LogosPendingCall*
    Bridge->>Client: submitCall("fetch", params_cbor, scoped_events)
    Client->>UBridge: [view fd] call {target 0, method, params}
    UBridge->>Runtime: logos_route_handle_t.call("fetch", params_cbor)
    Runtime->>Runtime: Check CA policy (the view instance -> its storage_ui_backend)
    Runtime->>UIBack: [module-host IPC] invoke fetch()
    UIBack->>Runtime: RouteSet::open_route("storage", request_key="sdk-req-{128b-nonce}-{n}")
    Runtime->>Runtime: Check CA policy (storage_ui_backend -> storage)
    UIBack->>Core: [module-host IPC] storage.fetch(cid)
    Core-->>UIBack: progress / result CBOR
    UIBack-->>Runtime: publish_scoped("fetch_progress", ...)
    Runtime-->>UBridge: scoped_event
    UBridge-->>Client: [view fd] scoped event
    Client-->>Bridge: QtExecutor posts to GUI thread
    Bridge-->>QML: onProg(progressObj)
    UIBack-->>Runtime: return fetch_response CBOR
    Runtime-->>UBridge: call completion
    UBridge-->>Client: [view fd] call result
    Client-->>Bridge: Decode CBOR to QVariantMap and resolve LogosPendingCall
    Bridge-->>QML: onOk(result) / Promise .then()
```

### 5.2 Reactive List Models (`CborListSource` ↔ `CborListModel`)

Instead of QtRO remote item models, reactive lists (such as Storage manifests/transfers, Chat conversations/messages/members, Package Manager catalog rows, Blockchain blocks, or OpenMetrics series) use the `lcn_ui_model.cddl` snapshot-and-delta contract:

1. **Backend side (`logos-view-module`, Qt-free C++20)**:
   - `CborListSource<Row>` holds the authoritative vector of rows and a monotonically increasing `uint64_t revision`.
   - Exposes `<model>_snapshot({ ?offset, ?limit }) -> { revision, total, rows }`.
   - Whenever rows mutate (`insert`, `update`, `remove`, or full `reset`), it increments `revision` and publishes `<model>_delta_event({ prev_revision, new_revision, ops })`.
   - Delta events are forbidden from carrying `_sensitive` fields (`[BC-C3]`).
2. **Host side (`logos-view-module-runtime`, Qt6)**:
   - Calling `logos.model("storage_ui_backend", "manifests", true)` returns a `logos::qt::CborListModel*` (`QAbstractListModel`) wired directly to QML `ListView` / `Repeater` delegates.
   - `CborListModel` subscribes to `<model>_delta_event` **first** (buffering incoming deltas), calls `<model>_snapshot`, applies the snapshot, and replays any buffered deltas whose `prev_revision >= snapshot.revision`.
   - If a delta arrives with `prev_revision != current_revision` (e.g., after reconnect or dropped event), `CborListModel` automatically triggers a fresh snapshot resync.

```mermaid
sequenceDiagram
    participant QML as "QML ListView"
    participant Model as "CborListModel (Qt6)"
    participant Backend as "CborListSource (sandboxed C++20)"

    QML->>Model: logos.model(backend, "manifests", prefetch=true)
    Model->>Backend: subscribe("manifests_delta_event")
    Model->>Backend: call("manifests_snapshot", {offset:0, limit:200})
    Backend-->>Model: { revision: 12, total: 3, rows: [...] }
    Model-->>QML: beginResetModel / endResetModel (rows hydrated)
    Note over Backend: New manifest fetched (rev 12 -> 13)
    Backend-->>Model: event manifests_delta_event { prev_revision: 12, new_revision: 13, ops: [insert] }
    Model->>Model: Verify prev_revision == 12 -> advance to 13
    Model-->>QML: beginInsertRows / endInsertRows
    Note over Backend: If gap detected (prev_revision != 13)
    Model->>Backend: Automatic re-snapshot resync
```

### 5.3 Backend-to-Core Routes & Cross-Restart `request_key` Hygiene

UI backends communicate with core protocol modules (`storage`, `delivery`, `blockchain`, `rln`, `openmetrics`, `chat`, `package_manager`) using `logos::sdk::RouteSet` from `logos-sdk-cpp` (and `chat_module` itself uses `logos_sdk::consumer::RouteSet` from `logos-sdk-rust` to reach `delivery_module`):

- Every `establish_route` call carries an idempotency `request_key` checked by `logosd`'s persistent `st.keys` table.
- `RouteSet::fresh_request_key()` mixes a **128-bit per-process random nonce** (with monotonic/clock + ASLR fallback and `-fno-exceptions` support) with an atomic sequence number (`"sdk-req-<32-hex-nonce>-<seq>"`).
- This ensures that if a sandboxed UI backend restarts in a fresh process, its first `establish_route` never collides with a closed `route_id` from a previous process.
- Route handles are also guarded by per-client mutexes and automatic single-retry renewal when a cached route lease expires.

---

## 6. Intents, Host-Consent Prompts & Powerbox File Streaming

UI apps declare their intents in `ui/basecamp-app.cbor` (loaded by `IntentRegistry`, falling back from `metadata.json` for legacy packages):

- **App-to-app intents**: Dispatched via `logos.request(intent, params, cb)` → `IntentBridgeAdapter` → `IntentBroker` → `intents_module` (with `IntentChooserQueue` prompting the user when multiple providers match).
- **Host-consent intents (`kHostConsentIntents` in `ShellIntents`)**: Explicitly excluded from `kWebReachableIntents` and handled directly by trusted host-shell C++ code without exposing secrets or raw filesystem paths to untrusted QML or sandboxed backends.

### 6.1 Sensitive Input Flow (`basecamp.sensitive.prompt`)

Used for operations such as unlocking the Delivery RLN keystore without the password ever touching QML memory:

```mermaid
sequenceDiagram
    participant QML as "Delivery Demo QML"
    participant IBA as "IntentBridgeAdapter"
    participant Host as "MainUIBackend + SensitivePrompt"
    participant Bridge as "the app's view instance (logosd)"
    participant RLN as "rln / delivery_demo_backend"

    QML->>IBA: logos.request("promptSensitive", {target, method, ...}, cb)
    IBA->>IBA: Normalize alias to "basecamp.sensitive.prompt" and check basecamp-app.cbor
    IBA->>Host: dispatchHostConsentIntent(...)
    Host->>Host: Show native Qt password dialog (QInputDialog / modal)
    Host->>Bridge: call on the app's in-process view session (sensitive: true)
    Bridge->>RLN: Invoke _sensitive method over bound route
    RLN-->>Bridge: CBOR response (ok or {failure: {code, detail}})
    Bridge-->>Host: call result (sensitive: true)
    Host->>Host: Wipe the UTF-8 secret and wire CBOR buffers (not the line edit's own copies, see project.md Known Limitations)
    Host-->>QML: cb({ submitted: true, unlocked: true/false, error? })
```

### 6.2 File Upload Flow (`basecamp.files.pick` + `logos.streamUpload`)

Because `storage_ui_backend` runs in `placement: "sandbox"` with no access to the user's home directory, the shell
passes the picked file to the app's view instance, and the view reads it by id:

```mermaid
sequenceDiagram
    participant QML as "Storage Vault QML"
    participant Host as "Shell (MainUIBackend, or WaylandProcessQmlSurface for a view host)"
    participant View as "the app's view instance (logosd)"
    participant Bridge as "LogosQmlBridge::streamUpload"
    participant Back as "storage_ui_backend (sandbox)"

    QML->>Host: logos.request("pickFile", {title, filter}, cb) (a view host asks over --control-fd: PICK)
    Host->>Host: Open native QFileDialog::getOpenFileName(), open the file read-only
    Host->>View: [shell-role connection] file (descriptor as SCM_RIGHTS)
    View-->>Host: file_id, size
    Host-->>QML: cb({ fileId, filename, totalBytes }) (a view host gets PICKED)
    QML->>Bridge: logos.streamUpload(fileId, "storage_ui_backend", opts, onOk, onErr, onProg)
    loop Chunks of at most 1 MiB
        Bridge->>View: [view connection] read {file_id, offset, length}
        Bridge->>Back: call upload_chunk {session, offset, bytes}
        Bridge-->>QML: onProg(bytesSent, totalBytes)
    end
    Bridge->>Back: call upload_finish {session}
    Back-->>QML: onOk({ cid })
```

The view never sees a path or a descriptor, and its ids end with either of the instance's connections.

---

## 7. QML Views: the Sandbox (a Second Line) and the Linux View Host

**Where a view is confined.** On Linux where core's probe reaches the sandbox's floor (Landlock ABI 3 or higher, with
seccomp), every app's view runs in a view host of its own, confined by core before Qt starts (§7.2): it reads only its
app root, Basecamp's own files (the Nix store it runs from, or a portable bundle's `lib/`) and the system's fonts and
time zones, and it has no network, no programs and no writable folder. Elsewhere (macOS, Windows,
Linux below 6.2 or with Landlock off) there is no view host: a view runs in Basecamp's process with Basecamp's
authority, so only apps the operator marks open one (§4). **For a marked app, its screens are not confined: they can do
what you can, such as read and write your files, start programs and reach the network.**

`lcn::qt::sandbox` is a second line inside the QML engine. It refuses network access, reads outside the app's folder,
native plugins and the Qt modules that hand a view file paths. It cannot refuse every write: Qt has file writes that
take no URL the interceptor sees, among them `TextEdit`'s `textDocument` (`saveAs(url)`, and `save()` after setting
its `source`), `Canvas.save(filename)` and `grabToImage`'s `saveToFile(fileName)`. `tst_qml_sandbox` plants them and
pins the result as a known limit (`tier5-plans/fable-checks/qml-textdocument-write.md` in the planning workspace).

### 7.1 The QML Sandbox (logos-qt-host's `LcnQt::guard`), a Second Line

Every UI app view loads through `lcn::qt::sandbox` (logos-qt-host's guard library, `lcn/qt/QmlSandbox.h`; the list of QML modules a view may load is `logos-view-module-runtime`'s), after the resource checks on its folders (`refuseViewFolders`):

- **Artifact Integrity (`InstalledIntegrity::examine()` & `BuiltInApps`)**: Before loading `Main.qml`, Basecamp verifies every QML, JS, SVG, and CBOR file in the app directory against its BLAKE3-256 digest in `artifacts.cbor`. Built-in apps (`package_manager_ui`, `app_manager_ui`) are loaded exclusively from Basecamp's own bundle directory so user-directory files cannot shadow them.
- **URL Interception (`RestrictedUrlInterceptor`)**: Rejects all network schemes (`http:`, `https:`, `ftp:`, `ws:`, `wss:`) and limits the `file:` URLs Qt loads to the app's verified root directory plus allowlisted read-only shared imports (`Logos.Theme`, `Logos.Controls`, `Logos.Layouts`). It sees only what Qt loads by URL, not the writes named above.
- **Network Blocking (`DenyAllNetworkAccessManager`)**: Replaces `QQmlEngine`'s network access manager factory so `XMLHttpRequest`, remote `Image.source`, and remote QML module imports fail immediately.

### 7.2 Linux Out-of-Process View Host (`WaylandProcessQmlSurface`), Confined by Core

On Linux (`Mode V1`), the view host confines itself through core's entry (`lcn/view_host_sandbox.h`, Nix output `view-host-sandbox`; DECISIONS G1060-G1069) before `QGuiApplication` exists, and exits when it cannot. Two questions decide where a view opens (`decideViewOpening`, G1064):

- **Can the host run?** `lcn_view_host_probe()` reaches the sandbox's floor (Landlock ABI 3, seccomp). Where it does not (macOS, Windows, Linux below 6.2, Landlock off), there is no host: an app in `ui_views.in_process` and Basecamp's own two apps open in the shell's process, and other apps are refused, as on macOS.
- **May an app nobody stated open in it?** Yes: `WaylandProcessQmlSurface::confinementAvailable()` is true, since the gate passed: `tests/sandbox/evil_app/FileReach.qml` in the confined host, every write and the reads refused, with an unconfined control that writes them all (`wayland_isolation_test` subtests D-F, run on Linux for every Qt or core pin change). So where the host can run, every app opens in it, confined, and the mark decides nothing there.

```mermaid
flowchart LR
    subgraph Parent["LogosBasecamp (Parent GUI Process)"]
        COMP["QWaylandQuickCompositor\n+ QWaylandXdgShell\n(WaylandQuickItem in tab)"]
        WD["Watchdog Timer (2 s)\nPING:seq + xdg_wm_base.ping"]
        REC["Recovery Banner\n(surfaceHung / surfaceCrashed\n-> killAndRecover)"]
    end

    subgraph Child["basecamp-qml-host (Child Process, 1 per UI app)"]
        QPA["QT_QPA_PLATFORM=wayland\n(wl_shm software)"]
        SBX["lcn_view_host_confine, then\nQmlSandbox + LogosQmlBridge v2"]
        CTRL["--control-fd QSocketNotifier\n(replies PONG on GUI event loop)"]
    end

    COMP <-->|"socketpair(AF_UNIX) as WAYLAND_SOCKET=fd (zero filesystem socket)"| QPA
    WD <-->|"--control-fd socketpair (PING/PONG, PICK/PICKED)"| CTRL
    SBX <-->|"--view-fd (greeted by the shell, view role)"| VIEW["the app's view instance (logosd)"]
    WD -->|"No PONG within ~2 s"| REC
```

Key properties of the Linux view host:
- **Zero filesystem Wayland socket**: Uses an anonymous `socketpair(AF_UNIX, SOCK_STREAM)` inherited via `WAYLAND_SOCKET=<fd>`, so it works identically on Wayland desktops, X11 desktops, and headless `QT_QPA_PLATFORM=offscreen` CI.
- **Hang & crash containment**: Because `PING:<seq>` responses are handled on the child's Qt GUI event loop, a hostile or buggy QML `while(true){}` freezes only `basecamp-qml-host`. Parent `LogosBasecamp` stays 100% responsive, detects the hang within ~2 s, displays a recovery banner, and can `SIGKILL` + respawn the view cleanly.
- **Three sockets, no paths**: the view host inherits `WAYLAND_SOCKET`, `--control-fd` and `--view-fd` (already greeted and checked by the shell) and is given no socket path. Stdin is `/dev/null`; stdout and stderr are one connected socket the shell logs. It has no `XDG_RUNTIME_DIR` and no `HOME`; its QML and schema must be inside its app root, or the shell does not start it.
- **Confinement** (core's, G1061-G1063): one thread, before Qt; read only to the app root, Basecamp's own files (the Nix store it runs from, or a portable bundle's `lib/`, G1069) and core's system list (fonts, fontconfig, time zones); no network, no `execve`, no writable folder; the other descriptors closed. The host sets `QML_DISABLE_DISK_CACHE=1` and software rendering itself, then reports `CONFINED <abi>`. The shell takes nothing from it before that line (10 s), and checks `/proc/<pid>/status` for `NoNewPrivs: 1` and `Seccomp: 2`. There is no switch that turns it off, and no GPU mode.
- **The app's texts on the host's command line** (V1): a backend name must be a module name (`[a-z][a-z0-9_]*`, at most 64 bytes, spec-module-runtime §1.3) and a prefetch model a schema name (snake_case segments joined by dots), or no view opens; each goes as one `--name=value`, and the host takes `--install-dir` and `--control-fd` exactly once. The model's 128 bytes are the interface's limit for a schema namespace (spec-module-interface l.273 at `6cac8335`): a model's full name may be longer and is then refused, which is safe. The limit widens if a real app's model is refused.
- **The compositor's globals** (G1068): a view host is offered `wl_compositor`, `wl_subcompositor`, `wl_shm`, `wl_seat`, `wl_output` and `xdg_wm_base` only. No clipboard or drop object, no other extension.
- **Stated limits** (G1068): the three sockets are what is left to attack, the shell's Wayland server above all; a confined view is drawn without the GPU, and screen readers (AT-SPI over D-Bus) do not see it; code that runs before `main` (the loader, Qt's static constructors) is the host's own closure. A person's own Compose sequences (`~/.XCompose`, `XCOMPOSEFILE`) do not apply in a view: the confined host cannot read them, and reads only libX11's tables (in the portable bundle, `lib/X11/locale`, which its launcher names in `XLOCALEDIR`, G1054). No pointer shape a view sets reaches the screen yet: Basecamp's compositor does not draw a view host's cursor.
- **What `CONFINED <abi>` says:** the Landlock level the kernel answered to core's probe, asked just before the apply. It is not a proof that the apply took: that proof is core's entry returning 0 (the host refuses to run otherwise) and the shell's own check of the host's `/proc/<pid>/status`.

---

## 8. Build, Packaging & Verification Pipeline

UI apps are built reproducibly via `mkLogosUiLgxPackage.nix` (`logos-co/logos-module-builder`, branch `logos-core-nim`):

```mermaid
flowchart LR
    CDDL["contracts/backend.cddl"] --> DESC["lcn-common describe\n-> backend.lcnbd"]
    CDDL --> GEN["logos-cpp-gen\n-> C++20 typed stubs"]
    GEN --> CXX["Compile Qt-free C++20\nlibbackend.{so,dylib}"]
    CXX --> CHK["logos-module-check\n+ lcn-conform"]
    QML["src/qml/*.qml + SVGs"] --> LINT["qmllint + flatten\ninto resources/"]
    META["basecamp-app.cbor"] --> PACK["lcn-pkg pack\n-> signed .lgx v1 +\nstaged/manifest.cbor"]
    DESC --> PACK
    CHK --> PACK
    LINT --> PACK
    PACK --> BC["logos-basecamp flake\n(mkEmbeddedUiApp for built-ins,\nsymbol-gate + link-gate + E2E)"]
```

- **Backend ABI & Conformance**: Every UI backend library is checked by `logos-module-check` (confirming zero forbidden Qt or dynamic `libstdc++` leaks) and `lcn-conform` (confirming runtime lifecycle and CBOR schema compliance).
- **Host Shell Gates**:
  - `symbol-gate` (with `symbol-gate-negative` control) verifies `plugins/main_ui/main_ui.{so,dylib}` exports zero Logos Core/SDK symbols.
  - `link-gate` (with `link-gate-negative` control) verifies the Basecamp binary and bundle have zero linkage to legacy core, `Qt6::RemoteObjects`, or legacy `LogosAPI`.
  - `phase5-e2e-test` and `live-daemon-test` boot a real `logosd` with all companion modules and all 6 ported UI apps end to end.

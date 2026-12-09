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
| **Shell ↔ Daemon IPC** | QtRO sockets + bearer tokens | Multiplexed deterministic CBOR over `basecamp.sock` (`logos-core-nim.ui-bridge.v1`, peer-UID verified, zero leaked route handles) |
| **List Models** | QtRO `QAbstractItemModelReplica` | `CborListSource` (`logos-view-module`) → `CborListModel` (`logos-view-module-runtime`) via revisioned CBOR snapshot + delta events (`lcn_ui_model.cddl`) |
| **UI Packaging** | Unverified plugin directories + `metadata.json` | Signed **LGX v1** packages (`basecamp-app.cbor`, `<backend>.lcnbd`, BLAKE3-256 `artifacts.cbor`) |
| **QML Confinement** | In-process QML engine | `QmlSandbox` (URL interceptor + deny-all NAM) + Linux out-of-process `basecamp-qml-host` over socketless `WAYLAND_SOCKET` |
| **Hygiene Enforcement** | Convention | Build-time Nix gates: `symbol-gate` (zero Logos symbols in `main_ui`) and `link-gate` (zero legacy core/QtRO linkage) |

---

## 2. System Topology & Process Boundaries

Every component lives in a well-defined OS process with explicit IPC channels and least-privilege Capability Authority boundaries.

```mermaid
flowchart TB
    subgraph ShellDomain["Host Shell Process Domain (Qt6 GUI)"]
        BC["LogosBasecamp (Qt6 Host Shell)\nLcnCoreRuntime · MainUIBackend · IntentRegistry\nSensitivePrompt · LocalFileStreamProvider"]
        MAINUI["main_ui plugin\n(zero Logos symbols, symbol-gate)"]
        INPROC["InProcessQmlSurface\n(macOS / fallback)\nQmlSandbox + LogosQmlBridge v2"]
        WCOMP["WaylandProcessQmlSurface\n(Linux QWaylandQuickCompositor)"]
        BC --- MAINUI
        BC --- INPROC
        BC --- WCOMP
    end

    subgraph LinuxViewHost["Linux Out-of-Process View Host (1 per UI app)"]
        QHOST["basecamp-qml-host\nQmlSandbox + LogosQmlBridge v2\nLandlock + PR_SET_NO_NEW_PRIVS"]
    end

    WCOMP <-->|"WAYLAND_SOCKET (socketpair) + control-fd PING/PONG"| QHOST

    subgraph DaemonDomain["Daemon Process Domain (logosd-nim)"]
        LOGOSD["logosd (Logos Core Runtime)\nOrchestrator · Capability Authority · Runtime Control"]
        KEYH["logos_keyholder\n(isolated key custody)"]
        REMOTE["logos_remote\n(mTLS remote transport)"]
        BRIDGE["basecamp_bridge / basecamp_inspector\n(ui_bridge server)"]
        LOGOSD --- KEYH
        LOGOSD --- REMOTE
        LOGOSD --- BRIDGE
    end

    BC <-->|"basecamp.sock / basecamp-inspector.sock (ui-bridge.v1 CBOR)"| BRIDGE
    BC <-->|"ctl.sock (DaemonCtlClient / logosctl)"| LOGOSD
    QHOST <-->|"basecamp.sock (1:1 app_id session)"| BRIDGE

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
| **`LogosBasecamp`** | User / desktop launcher | Normal desktop user process | Connects to `basecamp.sock`, `basecamp-inspector.sock`, `ctl.sock`; embeds `QWaylandQuickCompositor` on Linux | Owns UI chrome, host-consent dialogs (`SensitivePrompt`, `QFileDialog`), and `LcnCoreRuntime` |
| **`basecamp-qml-host`** *(Linux)* | `WaylandProcessQmlSurface` inside `LogosBasecamp` (1 child per opened UI app) | Separate Qt6 process; optional Linux Landlock + `PR_SET_NO_NEW_PRIVS` | Inherited `WAYLAND_SOCKET=<fd>` (socketpair), `--control-fd` (2 s `PING`/`PONG` watchdog), and `basecamp.sock` (bound 1:1 to `<app>_backend`) | Killed and respawned cleanly by parent shell on crash or QML infinite loop (`while(true){}`) |
| **`logosd`** | **Managed mode:** spawned & owned by `LcnCoreRuntime` inside `LogosBasecamp`<br/>**External Local mode:** spawned externally (e.g., `lcn-node` or user)<br/>**Remote mode:** runs on remote host | Daemon process (`0700` session dir, `0600` config & sockets) | Serves `ctl.sock` (`logosctl` / `DaemonCtlClient`), hosts Runtime Control, Capability Authority, and orchestrator | In Managed mode, torn down cleanly on Basecamp exit. In External/Remote mode, Basecamp never stops the daemon |
| **`logos_keyholder`** | `logosd` | Dedicated child helper process | Internal authenticated IPC with `logosd` | Isolates runtime signing/identity keys from module code |
| **`logos_remote`** | `logosd` | Dedicated child helper process | mTLS listener/connector + internal IPC with `logosd` | Handles remote Runtime enrollment and transported routes (`--node-mode remote`) |
| **`basecamp_bridge`** & **`basecamp_inspector`** | `logosd` (`ui_bridge` config block, `auto_start: true`) | Hosted module instances inside `logosd` runtime | Listens on `<session>/run/basecamp.sock` and `<session>/run/basecamp-inspector.sock` (`0600`, peer-UID checked); holds `logos_route_handle_t` routes inside Runtime | `basecamp_inspector` provides separate principal attribution for Module Inspector traffic |
| **`logos-module-host` (UI Backends)** | `logosd` orchestrator | `strategy: "hosted_dynamic"`, `placement: "sandbox"` (OS sandbox + zero filesystem/ambient privileges) | Internal framed module-host IPC to `logosd`; calls core modules exclusively over Capability Authority routes | Each UI app backend (`storage_ui_backend`, `delivery_demo_backend`, `blockchain_ui_backend`, `openmetrics_ui_backend`, `chat_ui_backend`, `package_manager_ui_backend`, `app_manager_ui_backend`) runs in its own isolated host process |
| **`logos-module-host` (Core Protocol Modules)** | `logosd` orchestrator | `strategy: "hosted_dynamic"`, `placement: "process"` (dedicated per-module OS process + `0700` per-instance state dir) | Internal framed module-host IPC to `logosd`; P2P / network sockets per module config (`chat` calls `delivery` over CA routes and reaches the contact registry over HTTPS) | Clean shutdown coordinated by W3-S `orchestration.preparations` (`prepare_grace_ms: 20000`) |

---

## 3. Node Connection Modes & Daemon Lifecycle

`LcnCoreRuntime` (`app/lcn/LcnCoreRuntime.cpp`) supports three connection modes, selectable via CLI flags (`--node-mode`, `--session-dir`, `--remote-*`) or **Settings → Node Connection**:

```mermaid
flowchart LR
    START["LogosBasecamp Startup"] --> MODE{"Node Mode"}

    MODE -->|"managed (default)"| M1["Session dir of its own:\n<data dir>/node, or ~/.lcn-bc/<8 hex>\nwhen that is too long for sun_path"]
    M1 --> M2["Generate daemon-config.cbor\n(ui_bridge + companion modules +\nembedded PM and AppMgr backends)"]
    M2 --> M3["Spawn bundled logosd subprocess\nWait for basecamp.sock and ctl.sock"]
    M3 --> CONN["Connect DaemonBridgeClient\n+ DaemonCtlClient"]

    MODE -->|"external (--session-dir)"| E1["Verify session/run/basecamp.sock\nand ctl.sock exist (peer UID match)"]
    E1 --> CONN

    MODE -->|"remote (--node-mode remote)"| R1["Connect via logos_remote mTLS\nto remote endpoint + verify runtime ID"]
    R1 --> CONN

    CONN --> READY["Discover installed LGX v1 apps\nRegister IntentRegistry + open sessions"]
```

- **Managed mode**: Logos Basecamp owns the full lifecycle of a local `logosd` process, writes a `0600` `daemon-config.cbor` with BLAKE3-256 hashes of all bundled artifacts, creates an empty `logos-core-nim.catalog.v1` in `lcn_local_store`, and shuts `logosd` down cleanly when Basecamp exits.
  - **Where the node lives.** The node's session is a directory of its own, `<data dir>/node`, never the data directory itself. When that path is too long for the node's Unix sockets (75 bytes on macOS, 79 on Linux: logosd's bound, DECISIONS G58), it is `~/.lcn-bc/<8 hex>` instead, which is persistent and owner-only. It is never under `/tmp`, which the OS clears.
  - **Nothing is deleted.** Basecamp initializes a session only where the directory is absent or empty. A node directory that holds files but no runtime state is refused with a message, and the user decides what to do with it.
  - **Development trust is off** unless the operator starts Basecamp with `--development-trust` (it then runs `logosctl init --development`, D27). Such a node is **non-production**: logosd says so in its log and every `logosctl` reply, and Basecamp shows a NON-PRODUCTION line under **Settings → Node Connection** and logs a warning. Packages signed with development keys (`devSign`) verify only on such a node.
- **External Local mode (`--session-dir`)**: Basecamp attaches to an already-running `logosd` (such as a 24-module `lcn-node` session). Basecamp inspects and interacts with the daemon via `basecamp.sock`, `basecamp-inspector.sock`, and `ctl.sock`, but leaves daemon startup/shutdown to the external supervisor.
- **Remote mode (`--node-mode remote`)**: Connects over mTLS via `logos_remote`. Capability Authority enforces `"remote": "never"` on local-only policy classes (for example, `blockchain` `spend`, `keys`, and `pow-mining`), so sensitive host operations cannot be invoked remotely.

---

## 4. Presentation Bridge Protocol (`logos-core-nim.ui-bridge.v1`)

All communication between Qt/QML (whether inside `LogosBasecamp` or a Linux `basecamp-qml-host` child) and `logosd` passes through `DaemonBridgeClient` over `<session>/run/basecamp.sock` using the binary protocol defined in `logos_daemon/ui_bridge/ui_bridge.cddl`:

- **Framing**: 4-byte big-endian unsigned length (maximum **16 MiB**) followed by one canonical deterministic-CBOR map (`lcn.ub_client_frame` or `lcn.ub_server_frame`).
- **Authentication**: Sockets are created mode `0600`. Both client (`DaemonBridgeClient`) and server (`basecamp_bridge`) verify peer UID (`SO_PEERCRED` on Linux, `LOCAL_PEERCRED` on macOS, owner-SID DACL on Windows) before exchanging a single byte.
- **Multiplexing**: A single Unix-socket connection multiplexes concurrent app sessions (`session_id`), async RPC calls (`req_id`), invocation-scoped progress streams (`scoped_event`), and route event subscriptions (`sub_id`).

### Wire Messages

| Direction | `op` / `ev` | Purpose |
|---|---|---|
| Client → Bridge | `open_session` | Bind a new `session_id` to `(app_id, target_module, expected_contract_root, ?schema_cbor, ?allowed_methods, ?allowed_events)` |
| Client → Bridge | `close_session` | Release the bound route session and its subscriptions |
| Client → Bridge | `call_submit` | Submit an async CBOR method call (`session_id`, `method`, `params_cbor`, `?timeout_ms`, `?sensitive`, `?scoped_events`) |
| Client → Bridge | `call_cancel` | Cancel an in-flight call (`target_req_id`) |
| Client → Bridge | `subscribe` / `unsubscribe` | Subscribe/unsubscribe to a named contract event on `session_id` |
| Client → Bridge | `admin_op` | Shell-only administrative call targeting `runtime_control` or `capability_authority` (rejected on app-view connections) |
| Bridge → Client | `session_opened` / `session_closed` / `session_ended` | Session lifecycle confirmation or unexpected route termination |
| Bridge → Client | `call_complete` | Final RPC result (`code`, `?payload_cbor`, `?message`, `?detail`, `?sensitive`) |
| Bridge → Client | `scoped_event` | Progress / streaming event tied to an active `req_id` |
| Bridge → Client | `sub_opened` / `event_push` / `sub_ended` | Subscription lifecycle and pushed CBOR event payloads |
| Bridge → Client | `admin_result` / `error` | Response to `admin_op` or protocol-level error |

### Security Invariants on the Bridge

1. **`[BC-C1]` Zero Leaked Capabilities**: `logos_route_handle_t` pointers and one-time 256-bit route tickets **never** cross `basecamp.sock`; only opaque `uint64` IDs (`session_id`, `sub_id`, `req_id`) are transmitted.
2. **`[BC-C2]` Strict 1:1 App Binding**: An app session binds strictly to its single `<app>_backend` instance and verified 32-byte `expected_contract_root`. A UI app cannot ask the bridge to open arbitrary routes to other modules; only the host shell holds an admin connection, and Module Inspector uses the separate `basecamp-inspector.sock` principal.
3. **`[BC-C10]` Sensitive Buffer Wiping**: When `sensitive: true` is set on `call_submit` / `call_complete` (or the CDDL method is marked `_sensitive`), both `DaemonBridgeClient` and `basecamp_bridge` securely wipe wire frames and decoded CBOR buffers immediately after use.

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
        +logos.streamUpload(token, mod, opts, ...)
    }

    class LogosQmlBridge {
        +module(name) QObject*
        +model(mod, modelName, prefetch) QObject*
        +watch(pending, onOk, onErr, onProgress)
        +streamUpload(token, mod, opts, ...)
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

    class DaemonBridgeClient {
        +openSession(OpenSessionSpec)
        +submitCall(sessionId, method, cbor)
        +subscribe(sessionId, eventName)
        +adminOp(target, method, cbor)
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
    DynamicReplica --> DaemonBridgeClient : call_submit / subscribe
    CborListModel --> DaemonBridgeClient : snapshot / delta_event
    DaemonBridgeClient ..> BackendModule : basecamp.sock -> basecamp_bridge -> logosd -> logos-module-host
```

### 5.1 End-to-End Async RPC & Scoped Progress Flow

When a user clicks a button in QML (for example, clicking **Fetch** in Storage or **Send** in Delivery Demo):

```mermaid
sequenceDiagram
    autonumber
    participant QML as "QML View (Main.qml)"
    participant Bridge as "LogosQmlBridge + DynamicReplica"
    participant Client as "DaemonBridgeClient"
    participant UBridge as "basecamp_bridge (in logosd)"
    participant Runtime as "logosd Runtime + CA"
    participant UIBack as "storage_ui_backend (sandbox)"
    participant Core as "storage (process)"

    QML->>Bridge: backend.fetch(cid, false) + logos.watch(p, onOk, onErr, onProg)
    Bridge->>Bridge: Encode QVariant args to deterministic CBOR and return LogosPendingCall*
    Bridge->>Client: call_submit(session_id, "fetch", params_cbor, scoped_events)
    Client->>UBridge: [basecamp.sock] lcn.ub_call_submit
    UBridge->>Runtime: logos_route_handle_t.call("fetch", params_cbor)
    Runtime->>Runtime: Check CA policy (basecamp_bridge -> storage_ui_backend)
    Runtime->>UIBack: [module-host IPC] invoke fetch()
    UIBack->>Runtime: RouteSet::open_route("storage", request_key="sdk-req-{128b-nonce}-{n}")
    Runtime->>Runtime: Check CA policy (storage_ui_backend -> storage)
    UIBack->>Core: [module-host IPC] storage.fetch(cid)
    Core-->>UIBack: progress / result CBOR
    UIBack-->>Runtime: publish_scoped("fetch_progress", ...)
    Runtime-->>UBridge: scoped_event
    UBridge-->>Client: [basecamp.sock] lcn.ub_scoped_event_msg
    Client-->>Bridge: QtExecutor posts to GUI thread
    Bridge-->>QML: onProg(progressObj)
    UIBack-->>Runtime: return fetch_response CBOR
    Runtime-->>UBridge: call completion
    UBridge-->>Client: [basecamp.sock] lcn.ub_call_complete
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
    participant Bridge as "basecamp_bridge (logosd)"
    participant RLN as "rln / delivery_demo_backend"

    QML->>IBA: logos.request("promptSensitive", {target, method, ...}, cb)
    IBA->>IBA: Normalize alias to "basecamp.sensitive.prompt" and check basecamp-app.cbor
    IBA->>Host: dispatchHostConsentIntent(...)
    Host->>Host: Show native Qt password dialog (QInputDialog / modal)
    Host->>Bridge: call_submit(method, params_cbor_with_secret, sensitive: true)
    Bridge->>RLN: Invoke _sensitive method over bound route
    RLN-->>Bridge: CBOR response (ok or {failure: {code, detail}})
    Bridge-->>Host: call_complete(sensitive: true)
    Host->>Host: Wipe password string & wire CBOR buffers [BC-C10]
    Host-->>QML: cb({ submitted: true, unlocked: true/false, error? })
```

### 6.2 Powerbox File Upload Flow (`basecamp.files.pick` + `logos.streamUpload`)

Because `storage_ui_backend` runs in `placement: "sandbox"` with no access to the user's home directory, uploading a file uses a two-step Powerbox token + chunked stream:

```mermaid
sequenceDiagram
    participant QML as "Storage Vault QML"
    participant Host as "MainUIBackend + LocalFileStreamProvider"
    participant Bridge as "LogosQmlBridge::streamUpload"
    participant Back as "storage_ui_backend (sandbox)"
    participant Stor as "storage (process)"

    QML->>Host: logos.request("pickFile", {title, filters}, cb)
    Host->>Host: Open native QFileDialog::getOpenFileName()
    Host->>Host: Register selected path to opaque fileToken in LocalFileStreamProvider
    Host-->>QML: cb({ token: fileToken, fileName, size })
    QML->>Bridge: logos.streamUpload(fileToken, "storage_ui_backend", opts, onOk, onErr, onProg)
    loop Bounded chunks (e.g. 64 KiB - 1 MiB)
        Bridge->>Host: Read next chunk from LocalFileStreamProvider(fileToken)
        Bridge->>Back: call_submit("upload_chunk", {session, offset, bytes})
        Back->>Stor: Stream block into Logos Storage
        Back-->>Bridge: progress
        Bridge-->>QML: onProg(bytesSent, totalBytes)
    end
    Bridge->>Back: call_submit("upload_finish", {session})
    Back-->>QML: onOk({ cid })
```

---

## 7. QML View Sandboxing & Linux Wayland Process Isolation

Untrusted UI app QML is confined at two levels: inside the QML engine (`QmlSandbox`), and—on Linux—inside a dedicated child process (`basecamp-qml-host`).

### 7.1 In-Process QML Confinement (`QmlSandbox` + `app/restricted/`)

Every UI app view loads through `QmlSandbox` (`logos-view-module-runtime` / `app/restricted/`):

- **Artifact Integrity (`InstalledIntegrity::examine()` & `BuiltInApps`)**: Before loading `Main.qml`, Basecamp verifies every QML, JS, SVG, and CBOR file in the app directory against its BLAKE3-256 digest in `artifacts.cbor`. Built-in apps (`package_manager_ui`, `app_manager_ui`) are loaded exclusively from Basecamp's own bundle directory so user-directory files cannot shadow them.
- **URL Interception (`RestrictedUrlInterceptor`)**: Rejects all network schemes (`http:`, `https:`, `ftp:`, `ws:`, `wss:`) and confines `file:` reads strictly to the app's verified root directory plus allowlisted read-only shared imports (`Logos.Theme`, `Logos.Controls`, `Logos.Layouts`).
- **Network Blocking (`DenyAllNetworkAccessManager`)**: Replaces `QQmlEngine`'s network access manager factory so `XMLHttpRequest`, remote `Image.source`, and remote QML module imports fail immediately.

### 7.2 Linux Out-of-Process View Isolation (`WaylandProcessQmlSurface`)

On Linux (`Mode V1`), `IViewSurfaceHost` selects `WaylandProcessQmlSurface` whenever `QtWaylandCompositor` and `basecamp-qml-host` are available:

```mermaid
flowchart LR
    subgraph Parent["LogosBasecamp (Parent GUI Process)"]
        COMP["QWaylandQuickCompositor\n+ QWaylandXdgShell\n(WaylandQuickItem in tab)"]
        WD["Watchdog Timer (2 s)\nPING:seq + xdg_wm_base.ping"]
        REC["Recovery Banner\n(surfaceHung / surfaceCrashed\n-> killAndRecover)"]
    end

    subgraph Child["basecamp-qml-host (Child Process, 1 per UI app)"]
        QPA["QT_QPA_PLATFORM=wayland\n(wl_shm software or DMA-BUF)"]
        SBX["QmlSandbox + LogosQmlBridge v2\nLandlock + PR_SET_NO_NEW_PRIVS"]
        CTRL["--control-fd QSocketNotifier\n(replies PONG on GUI event loop)"]
    end

    COMP <-->|"socketpair(AF_UNIX) as WAYLAND_SOCKET=fd (zero filesystem socket)"| QPA
    WD <-->|"--control-fd pipe/socketpair"| CTRL
    SBX <-->|"basecamp.sock (1:1 app session)"| BRIDGE["basecamp_bridge (logosd)"]
    WD -->|"No PONG within ~2 s"| REC
```

Key properties of Linux view isolation:
- **Zero filesystem Wayland socket**: Uses an anonymous `socketpair(AF_UNIX, SOCK_STREAM)` inherited via `WAYLAND_SOCKET=<fd>`, so it works identically on Wayland desktops, X11 desktops, and headless `QT_QPA_PLATFORM=offscreen` CI.
- **Hang & crash containment**: Because `PING:<seq>` responses are handled on the child's Qt GUI event loop, a hostile or buggy QML `while(true){}` freezes only `basecamp-qml-host`. Parent `LogosBasecamp` stays 100% responsive, detects the hang within ~2 s, displays a recovery banner, and can `SIGKILL` + respawn the view cleanly.
- **Optional Landlock confinement**: Setting `BASECAMP_QML_HOST_SANDBOX=1` enables Linux Landlock + `PR_SET_NO_NEW_PRIVS` inside `basecamp-qml-host`.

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

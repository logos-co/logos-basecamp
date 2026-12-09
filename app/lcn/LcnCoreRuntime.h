#pragma once

#include "DaemonBridgeClient.h"
#include "DaemonCtlClient.h"
#include "GrantBuilder.h"
#include "ICoreRuntime.h"

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace logos::lcn {

enum class NodeConnectionMode {
    ManagedLocal = 0,   // Default: Basecamp spawns and supervises a local logosd
    ExternalLocal = 1,  // Attach to an already running local logosd (--session-dir)
    RemoteFacades = 2,  // Mode T2-Remote: local logosd with remote-module facades ([G327]/[G758])
};

struct ExtraModuleSpec {
    QString instance;                         // e.g. "openmetrics_ui_backend"
    QString module;                           // e.g. "openmetrics_ui_backend"
    QString artifactPath;                     // path to lib<module>.{so,dylib}
    QString placement = QStringLiteral("process");  // "process" | "sandbox"
    QString stateAssignment;                  // defaults to instance if empty
    std::optional<std::array<std::uint8_t, 32>> primaryContractRoot;
    bool autoStart = true;
    bool allowBridgeAccess = true;            // grants basecamp_bridge + basecamp_inspector provider-access
};

struct NodeConnectionConfig {
    NodeConnectionMode mode = NodeConnectionMode::ManagedLocal;
    // External: the session dir. Managed and remote: Basecamp's data directory; the node's
    // session is `<sessionDir>/node`, or a short persistent directory when that is too long for
    // its sockets (LcnCoreRuntime::managedSessionDir).
    QString sessionDir;
    QString logosdPath;       // Path to logosd binary (auto-discovered beside LogosBasecamp / PATH)
    QString logosctlPath;     // Path to logosctl binary (optional)
    QString moduleHostPath;   // Optional override for logos-module-host
    QString bridgeLibPath;    // Optional override for libbasecamp_bridge.{so,dylib}
    QString pmLibPath;        // Optional override for liblogos_package_manager.{so,dylib}
    QString localStoreLibPath;// Optional override for liblcn_local_store.{so,dylib}
    QString httpsFetchLibPath;// Optional override for libhttps_fetch_module.{so,dylib}
    QString intentsLibPath;   // Optional override for libintents_module.{so,dylib}
    QString remoteEndpoint;   // Mode T2-Remote: host:port
    QString remoteNodeName;   // Mode T2-Remote: friendly name
    QString remoteRuntimeId;  // Mode T2-Remote: remote runtime UUID v4
    // Development trust (D27) for a session Basecamp initializes: off unless the operator selects
    // it (`--development-trust`), and the node then calls itself non-production (BCP l.403-404).
    // It applies only at `logosctl init`; a session keeps the switch its trust file holds.
    bool allowDevTrust = false;
    std::vector<ExtraModuleSpec> extraModules;
};

struct ModuleRecordInfo {
    QString instance;
    QString module;
    QString state;       // "running" | "stopped" | "failed" | "unloaded" | ...
    QString placement;   // "sandbox" | "process" | "direct"
    QString packageName;
    QString packageVersion;
    QString providerId;
    QString runtimeId;
    bool running = false;
    bool remote = false;
};

// LcnCoreRuntime — Logos Basecamp's `logos-core-nim` runtime implementation behind
// `ICoreRuntime`, replacing legacy `QtLogosCoreRuntime` (`liblogos_core`).
//
// Owns:
//   - Managed local `logosd` lifecycle (with macOS `sun_path <= 104` short socket dir `[G58]`,
//     clean `shutdown_runtime` drain on teardown so zero orphan `logos-module-host`s remain),
//   - External local `logosd` attach (`--session-dir`),
//   - Remote `logosd` facade mode (`Mode T2-Remote`, surfacing `remoteReadOnly` for `[G327]`/`[G758]`),
//   - `DaemonCtlClient` (`logosctl.sock`) and `DaemonBridgeClient` (`basecamp.sock` + `basecamp-inspector.sock`).
class LcnCoreRuntime final : public ICoreRuntime {
public:
    explicit LcnCoreRuntime(NodeConnectionConfig config);
    ~LcnCoreRuntime() override;

    // ── ICoreRuntime ─────────────────────────────────────────────────────
    void start() override;
    QStringList knownModules() const override;
    QStringList loadedModules() const override;
    bool loadModule(const QString& name, LoadPolicy policy = LoadPolicy::RequiredDeps) override;
    bool unloadModule(const QString& name, bool withDependents = false) override;
    QString registerModuleFile(const QString& path) override;
    QString modulesInfoJson() const override;
    void refreshModules() override;
    QVariantList allStats() const override;

    // ── Extended LCN Runtime Surface ─────────────────────────────────────
    void stop();
    bool isConnected() const;
    QString lastError() const { return m_lastError; }

    NodeConnectionMode nodeMode() const { return m_config.mode; }
    QString nodeModeName() const;
    bool isRemoteReadOnly() const { return m_config.mode == NodeConnectionMode::RemoteFacades; }
    // Whether the connected node reports itself non-production (development trust on, D27).
    bool isNonProduction() const {
        return m_cachedDaemonInfo && m_cachedDaemonInfo->deployment == "non-production";
    }
    QVariantMap nodeStatus() const;

    // Mode T2-Remote fail-closed policy guard ([G327] _sensitive, [G758] remote="never").
    // Returns false and populates `refusalReasonOut` whenever `isRemoteReadOnly()` is true
    // and the operation is marked sensitive or declares `remotePolicy == "never"`.
    bool canInvokeOperation(const QString& methodName,
                            bool isSensitive,
                            const QString& remotePolicy = {},
                            QString* refusalReasonOut = nullptr) const;

    // Reconnects in a new mode (ManagedLocal / ExternalLocal / RemoteFacades).
    bool switchNodeMode(const NodeConnectionConfig& newConfig, QString* errorOut = nullptr);

    QString activeSessionDir() const { return m_activeSessionDir; }
    QString runDir() const { return m_runDir; }
    QString ctlSocketPath() const { return m_ctlSocketPath; }
    QString bridgeSocketPath() const { return m_bridgeSocketPath; }
    QString inspectorSocketPath() const { return m_inspectorSocketPath; }

    DaemonCtlClient* ctlClient() { return m_ctl.get(); }
    const DaemonCtlClient* ctlClient() const { return m_ctl.get(); }
    std::shared_ptr<DaemonBridgeClient> bridgeClient() const { return m_bridge; }

    std::vector<ModuleRecordInfo> listModuleRecords() const;
    std::optional<DaemonInfo> daemonInfo() const;

    // Runtime Control & Capability Authority helpers for Permissions / Inspector / Installer UX.
    bool recoverModule(const QString& instance, QString* errorOut = nullptr);
    QVariantMap getPermissionSettings(const QString& instance, QString* errorOut = nullptr) const;
    bool updatePermissionSettings(const QString& instance,
                                  quint64 expectedRevision,
                                  const std::vector<PermissionSpec>& permissions,
                                  QString* errorOut = nullptr);
    QVariantList listGrants(const QString& targetInstance = {}, QString* errorOut = nullptr) const;
    QString issueGrant(const logos::sdk::cbor::Value& grantReq, QString* errorOut = nullptr);
    bool revokeGrant(const QString& grantId, const QString& reason = {}, QString* errorOut = nullptr);

    // Provider introspection (`describe_provider`) for schema-aware Module Inspector.
    QVariantMap describeProvider(const QString& moduleOrInstance, QString* errorOut = nullptr) const;

    // Dynamic CBOR call via dedicated `basecamp-inspector.sock` ([BC-C2]).
    QVariantMap invokeInspectorMethod(const QString& moduleOrInstance,
                                      const QString& methodName,
                                      const QVariantMap& paramsMap,
                                      QString* errorOut = nullptr) const;

    // Package Manager (`logos_package_manager`) queries via `basecamp_bridge`.
    QVariantList listInstalledPackages(QString* errorOut = nullptr) const;
    QVariantList listAvailablePackages(QString* errorOut = nullptr) const;

    // Full [BC-C5] / [O2/G728] uninstall teardown (stop -> retire -> revoke_grant ->
    // revoke-auto-grants -> clear-package-pin -> remove_package).
    bool uninstallModuleCleanup(const QString& instanceId,
                                const QString& moduleName,
                                const QString& packageName,
                                const QString& packageVersion,
                                QString* errorOut = nullptr);

    // Helper: builds a canonical `daemon-config.cbor` for ManagedLocal mode.
    static std::vector<std::uint8_t> buildManagedDaemonConfigCbor(
        const NodeConnectionConfig& cfg,
        const QString& runtimeInstanceId,
        const QString& runDir,
        const QString& localStoreDir,
        const std::vector<std::uint8_t>& catalogDigest32);

    static std::vector<std::uint8_t> buildInitialTrustCbor(bool development);

private:
    // The managed node's session directory, derived from the data directory in `sessionDir`
    // (never that directory itself); empty with `errorOut` set when no path fits.
    QString managedSessionDir(QString* errorOut) const;
    bool startManagedDaemon(const QString& daemonSessionDir);
    bool attachExternalDaemon(const QString& sessionDir);
    bool waitForSockets(int timeoutMs);
    void refreshCacheInternal() const;
    std::optional<std::uint64_t> queryExecutionRevision(const QString& instance) const;
    QString resolveModuleNameFor(const QString& instanceOrModule) const;
    QString resolveBinary(const QString& overridePath, const QString& name) const;
    QString resolveCompanionLib(const QString& overridePath, const QString& libBaseName) const;

    NodeConnectionConfig m_config;
    QString m_activeSessionDir;
    QString m_runDir;
    QString m_ctlSocketPath;
    QString m_bridgeSocketPath;
    QString m_inspectorSocketPath;
    QString m_runtimeInstanceId;
    QString m_lastError;

    std::unique_ptr<QProcess> m_managedDaemon;
    bool m_stopOnExit = false;
    bool m_started = false;

    std::unique_ptr<DaemonCtlClient> m_ctl;
    std::shared_ptr<DaemonBridgeClient> m_bridge;

    mutable std::vector<ModuleRecordInfo> m_cachedModules;
    mutable std::optional<DaemonInfo> m_cachedDaemonInfo;
};

}  // namespace logos::lcn

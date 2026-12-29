#pragma once

#include "ICoreRuntime.h"
#include "lcn/LcnCoreRuntime.h"
#include "utils/InstalledPlacement.h"

#include <QHash>
#include <QMap>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

class QTimer;

// CoreModuleManager — the app's module-management surface over ICoreRuntime
// (LcnCoreRuntime in live mode, FixtureCoreRuntime in mock mode).
//
// Every module-management call (known/loaded lists, load/unload, recover,
// stats, permissions, CA grants, node connection mode, CBOR introspection)
// funnels through this class; UIPluginManager, PackageCoordinator and
// MainUIBackend never reach past it.
class CoreModuleManager : public QObject {
    Q_OBJECT

public:
    explicit CoreModuleManager(ICoreRuntime* core, QObject* parent = nullptr);
    ~CoreModuleManager() override;

    ICoreRuntime* coreRuntime() const { return m_core; }
    logos::lcn::LcnCoreRuntime* lcnRuntime() const;

    // Thin wrappers over ICoreRuntime.
    QStringList knownModules() const;
    QStringList loadedModules() const;
    // Whether an instance of `module` runs. loadedModules() has the instances' names, which need
    // not be their modules'.
    bool moduleRuns(const QString& module) const;
    // While logosd's first answer is awaited nobody knows what runs.
    bool modulesUnknown() const;
    bool loadModule(const QString& name);
    void loadModuleInBackground(const QString& name, std::function<void(bool)> done);
    logos::integrity::Preflight lastRefusal(const QString& name) const;
    void setInstalledModulesRoot(const QString& dir);
    QString registerModuleFile(const QString& path);
    bool unloadModule(const QString& name);
    bool unloadModuleWithDependents(const QString& name);
    bool recoverModule(const QString& name, QString* errorOut = nullptr);

    // Cached as of the last 2s stats tick (host-stats).
    QVariantMap moduleStats(const QString& name) const;

    // Re-scans / refreshes module list from logosd, then emits coreModulesChanged().
    Q_INVOKABLE void refresh();

    // Schema-aware CBOR/CDDL introspection (via basecamp-inspector.sock `[BC-C2]`),
    // serialised to JSON for QML's Module Inspector.
    Q_INVOKABLE QString getMethods(const QString& moduleName);
    Q_INVOKABLE QString getEvents(const QString& moduleName);
    Q_INVOKABLE QString callMethod(const QString& moduleName,
                                   const QString& methodName,
                                   const QString& parametersJson,
                                   const QString& argsJson);

    // ── Permissions & Capability Grants UX ──────────────────────────────
    QVariantMap modulePermissions(const QString& instance, QString* errorOut = nullptr) const;
    bool updateModulePermissions(const QString& instance,
                                 quint64 expectedRevision,
                                 const QVariantList& permissions,
                                 QString* errorOut = nullptr);
    QVariantList moduleGrants(const QString& targetInstance = {}, QString* errorOut = nullptr) const;
    bool revokeModuleGrant(const QString& grantId, const QString& reason = {}, QString* errorOut = nullptr);

    // ── Node Connection Modes (Managed / External / Remote) ─────────────
    QVariantMap nodeStatus() const;
    QString nodeMode() const;
    bool isRemoteReadOnly() const;
    QVariantMap checkRemoteOperationPolicy(const QString& methodName,
                                           bool isSensitive,
                                           const QString& remotePolicy = {}) const;
    bool switchNodeMode(const logos::lcn::NodeConnectionConfig& config, QString* errorOut = nullptr);

signals:
    void coreModulesChanged();
    void nodeStatusChanged();
    void permissionsChanged();
    void builtInCopySetAside(const QString& name, const QString& from, const QString& to, bool stopped);

private slots:
    void updateModuleStats();

private:
    bool loadPreflighted(const QString& name, const logos::integrity::Preflight& check);

    QString m_installedModulesRoot;
    mutable QMutex m_refusalsMutex;
    QHash<QString, logos::integrity::Preflight> m_refusals;
    ICoreRuntime* m_core = nullptr;  // not owned; owned by main()
    QTimer* m_statsTimer = nullptr;  // owned (parent=this)
    QMap<QString, QVariantMap> m_moduleStats;
};

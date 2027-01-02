#pragma once

#include "ICoreRuntime.h"
#include "lcn/LcnCoreRuntime.h"
#include "utils/InstalledPlacement.h"

#include <QHash>
#include <QList>
#include <QMap>
#include <QMutex>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>
#include <optional>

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

    // Thin wrappers over ICoreRuntime. With logosd these three give the list that was read last and ask nobody: every page
    // and every signal calls them on the window's thread, which would stand still while logosd does not answer. The list
    // is read again beside the window, every two seconds and by refresh(), and after each start and stop made here.
    QStringList knownModules() const;
    QStringList loadedModules() const;
    // Whether an instance of `module` runs. loadedModules() has the instances' names, which need
    // not be their modules'.
    bool moduleRuns(const QString& module) const;
    // Until logosd has given its list once, nobody knows what runs.
    bool modulesUnknown() const;
    QString modulesInfoJson() const;
    // Waits for logosd, half a minute at most: for the thread that starts what an app needs, never for the window's.
    bool loadModule(const QString& name);
    // The check of its files and the start itself, both beside the window: a start can take logosd half a minute. Who asks for a
    // module that is being started so gets the same answer; "not started" when Basecamp leaves the node meanwhile.
    void loadModuleInBackground(const QString& name, std::function<void(bool)> done);
    logos::integrity::Preflight lastRefusal(const QString& name) const;
    void setInstalledModulesRoot(const QString& dir);
    QString registerModuleFile(const QString& path);
    bool unloadModule(const QString& name);
    // Off the window's thread, so that a busy logosd is asked again. `done` hears on the window's thread why it was not taken; empty: it was.
    void unloadModuleInBackground(const QString& name, std::function<void(const QString& why)> done);
    bool unloadModuleWithDependents(const QString& name);
    bool recoverModule(const QString& name, QString* errorOut = nullptr);

    // Cached as of the last 2s stats tick (host-stats).
    QVariantMap moduleStats(const QString& name) const;

    // Reads the module list from logosd, beside the window, then emits coreModulesChanged() and calls `then`.
    void refresh(std::function<void()> then = {});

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
    // Basecamp left its node for another one, whether or not that one could be reached.
    void nodeLeft();
    void permissionsChanged();
    void builtInCopySetAside(const QString& name, const QString& from, const QString& to, bool stopped);

private slots:
    void updateModuleStats();

private:
    // One reading at a time, load figures and modules, on a thread of its own.
    void readModules();
    void takeStats(const QVariantList& allStats);
    using Waiting = QList<std::function<void(bool)>>;
    static void tell(Waiting& waiting, bool loaded);
    // How far the module may be started after the check, which it remembers; nothing where it is refused.
    std::optional<LoadPolicy> allowedBy(const QString& name, const logos::integrity::Preflight& check);

    QString m_installedModulesRoot;
    mutable QMutex m_refusalsMutex;
    QHash<QString, logos::integrity::Preflight> m_refusals;
    ICoreRuntime* m_core = nullptr;  // not owned; owned by main()
    QTimer* m_statsTimer = nullptr;  // owned (parent=this)
    QMap<QString, QVariantMap> m_moduleStats;
    bool m_reading = false;
    bool m_refreshAsked = false;   // since the reading that is out began: that one may be from before the change
    QList<std::function<void()>> m_afterRefresh;
    QHash<QString, std::shared_ptr<Waiting>> m_starting;   // loadModuleInBackground(): who waits for the start
};

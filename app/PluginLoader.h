#pragma once

#include "CameByItself.h"
#include "lcn/ViewPairs.h"

#include <QElapsedTimer>
#include <QHash>
#include <QMutex>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVariantList>

#include <atomic>
#include <functional>
#include <memory>
#include <optional>

class CoreModuleManager;
class QTimer;
class CoreDependencyLoader;
class IntentBridgeAdapter;
class IntentsModuleHost;

namespace logos::views {
class IViewSurfaceHost;
}

enum class UIPluginType {
    UiQml
};

struct PluginLoadRequest {
    QString name;
    UIPluginType type = UIPluginType::UiQml;
    QVariantList coreDependencies;
    QVariantList optionalCoreDependencies;

    // ui_qml module fields
    QString installDir;      // Module install directory (import paths root)
    QString qmlViewPath;     // Resolved QML view entry point
    QString mainFilePath;    // Backend shared library path (empty if QML-only / asset pack)
    QString backendModule;   // The backend's module, as the app's metadata names it
    bool ownBackend = false; // The app's package brought it, by the installed package's own record
    QString viewModule;      // [B1A-R10] Q5 view module name (e.g. "b1_probe_view")
    QString backendInstance; // [G967 on] The backend instance logosd paired with the app's view
    QString viewKey;         // [G967 on] The pair id (its socket is `v<pair>`)
    bool configuredPair = false; // [G984] a built-in app's pair, stated by protected input
    QString schemaPath;      // Optional `<app>_backend.lcnbd` contract schema path
    QString expectedContractRootHex;  // Optional BLAKE3-256 contract root hex
    QStringList prefetchModels;
    QString hotReloadDir;    // Standalone --qml-source: rebuild the view on save

    std::optional<CameByItself> came;   // what somebody has stopped since is not started again
    // If set: the app was closed just now, its modules end, and what this is given goes on once they have [G1547].
    std::function<void(std::function<void()>)> after;
    std::shared_ptr<std::atomic<bool>> over;   // PluginLoader's: true once this opening has been given up, on any thread
};

// PluginLoader — verifies installed app integrity (BLAKE3-256), loads declared
// core dependencies and the app's paired backend, connects to the app's own view
// instance ([G967 on]; none for passive asset packs), and mounts
// the app's QML view behind `IViewSurfaceHost`: in a view host process that inherits
// the view connection, or in Basecamp's process for an app the operator marked
// (`ui_views.in_process`, Q-C (a)). Any other app is refused.
// Zero `ui-host`, zero `QRemoteObjectNode`, zero legacy `LogosAPI`.
class PluginLoader : public QObject {
    Q_OBJECT

public:
    explicit PluginLoader(CoreModuleManager* coreModuleManager, QObject* parent = nullptr);

    void setIntentAdapter(IntentBridgeAdapter* adapter) { m_intentAdapter = adapter; }
    void setIntentsModuleHost(IntentsModuleHost* host) { m_intentsHost = host; }

    void load(const PluginLoadRequest& request);
    // The app is taken away while it opens: nothing of that opening goes on, its view is stopped, and the person is told nothing.
    // False if it was not opening. A view that was handed over is its holder's to end.
    bool giveUp(const QString& name);

    void setInstalledAppsRoot(const QString& dir) { m_installedAppsRoot = dir; }

    bool isLoading(const QString& name) const;
    QStringList loadingPlugins() const;

    bool isRegisteredBackend(const QString& module) const { return m_registeredBackends.contains(module); }

    // Re-check open views (Fable, 2026-12-10): reads view-pairs and reports, by
    // openViewNoLongerHolds, each open view whose opening no longer holds. The shell calls it when the
    // installed set may have changed; every opening's own read checks them too. Read beside the window.
    void recheckOpenViews();
    // The view is gone (closed, unloaded or stopped for good): nothing to re-check.
    void viewClosed(const QString& name);

#ifdef LOGOS_BASECAMP_SHELL_MODULE
    // [B1-A] Factory used by `basecamp_shell` to mount Q5 Form A view surfaces inside
    // `MainShellView` without linking Stage-2 `InProcessQmlSurface` / `WaylandProcessQmlSurface`.
    using FormASurfaceFactory = std::function<logos::views::IViewSurfaceHost*(QObject* parent)>;
    static void setFormASurfaceFactory(FormASurfaceFactory factory);
#endif

signals:
    void surfaceLoaded(const QString& name, logos::views::IViewSurfaceHost* surface);
    void pluginLoadFailed(const QString& name, const QString& error, bool hasStartedModules = false);
    void moduleBackendStopped(const QString& name);   // or, in the shell module, its view
    // `why` is for the person, in f2feba2's words ("… while it was open."). The shell closes the view.
    void openViewNoLongerHolds(const QString& name, const QString& why);
    void loadingChanged();

private:
    void startLoad(const PluginLoadRequest& request);
    void startLoadVerified(const PluginLoadRequest& request);
    void loadCoreDependencies(const PluginLoadRequest& request);
    void mountSurface(const PluginLoadRequest& request);
    void notLoading(const QString& name);
    void isOpenedBy(const QString& name, logos::views::IViewSurfaceHost* surface);
    // Gives an open view to whoever takes surfaceLoaded. From then on it is theirs, and nothing here
    // deletes it: when it fails, endIfHandedOver reports its end by openViewNoLongerHolds.
    void handOver(const QString& name, logos::views::IViewSurfaceHost* surface);
    bool endIfHandedOver(const QString& name, logos::views::IViewSurfaceHost* surface, const QString& why);
    void checkOpenViews(const logos::lcn::ViewPairsSnapshot& now);
    // A view-pairs read failed: logged, and the open views close after a few in a row (Q9).
    void recheckFailed(const QString& error);
    void pollOpenViews();

    IntentBridgeAdapter* m_intentAdapter = nullptr;
    IntentsModuleHost* m_intentsHost = nullptr;
    CoreModuleManager* m_coreModuleManager = nullptr;  // not owned
    QString m_installedAppsRoot;

    CoreDependencyLoader* m_depLoader = nullptr;
    QSet<QString> m_registeredBackends;

    mutable QMutex m_mutex;
    struct Opening {
        std::shared_ptr<std::atomic<bool>> over;
        QPointer<QObject> surface;   // an IViewSurfaceHost, from its making until it is handed over
    };
    QHash<QString, Opening> m_loading;
    logos::lcn::OpenViewDecisions m_openViews;
    // [IMPL] Nothing tells the shell that logosctl changed the installed set: while a view is open,
    // view-pairs is read again every kOpenViewsCheckMs, off the GUI thread (one ctl call, up to 10 s
    // when logosd does not answer). A read that started before a view opened is dropped, since it
    // may predate what that view was opened on; the next one checks it.
    QTimer* m_openViewsCheck = nullptr;
    bool m_pollInFlight = false;
    bool m_pollAgain = false;   // asked for while one was out, which may be from before the change
    quint64 m_viewsOpened = 0;
    QElapsedTimer m_clock;  // for OpenViewDecisions' failed reads
    qint64 nowMs() const;
#ifdef BASECAMP_PLUGIN_LOADER_TESTING
public:
    // Test builds only (phase5_e2e): the time the failed reads are counted on, in place of m_clock.
    void setClockForTesting(std::function<qint64()> now) { m_clockForTesting = std::move(now); }
    // True from a poll's start until its answer is applied on the window's thread.
    bool pollInFlightForTesting() const { return m_pollInFlight; }

private:
    std::function<qint64()> m_clockForTesting;
#endif
};

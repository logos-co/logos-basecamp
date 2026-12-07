#pragma once

#include <QMutex>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QVariantList>

class CoreModuleManager;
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
    QString iconPath;
    QVariantList coreDependencies;
    QVariantList optionalCoreDependencies;

    // ui_qml module fields
    QString installDir;      // Module install directory (import paths root)
    QString qmlViewPath;     // Resolved QML view entry point
    QString mainFilePath;    // Backend shared library path (empty if QML-only / asset pack)
    QString backendModule;   // Must equal `<app>_backend` when present ([BC-C2])
    QString schemaPath;      // Optional `<app>_backend.lcnbd` contract schema path
    QString expectedContractRootHex;  // Optional BLAKE3-256 contract root hex
    QStringList prefetchModels;
    QString hotReloadDir;    // Standalone --qml-source: rebuild the view on save
};

// PluginLoader — verifies installed app integrity (BLAKE3-256), loads declared
// core dependencies and `<app>_backend`, opens a 1:1 `DaemonAppRouteSession`
// over `basecamp.sock` ([BC-C2], zero routes for passive asset packs), and
// mounts the app's QML view behind `IViewSurfaceHost` (`InProcessQmlSurface`).
// Zero `ui-host`, zero `QRemoteObjectNode`, zero legacy `LogosAPI`.
class PluginLoader : public QObject {
    Q_OBJECT

public:
    explicit PluginLoader(CoreModuleManager* coreModuleManager, QObject* parent = nullptr);

    void setIntentAdapter(IntentBridgeAdapter* adapter) { m_intentAdapter = adapter; }
    void setIntentsModuleHost(IntentsModuleHost* host) { m_intentsHost = host; }

    void load(const PluginLoadRequest& request);

    void setInstalledAppsRoot(const QString& dir) { m_installedAppsRoot = dir; }

    bool isLoading(const QString& name) const;
    QStringList loadingPlugins() const;

    bool isRegisteredBackend(const QString& module) const { return m_registeredBackends.contains(module); }

signals:
    void surfaceLoaded(const QString& name, logos::views::IViewSurfaceHost* surface);
    void pluginLoadFailed(const QString& name, const QString& error);
    void moduleBackendStopped(const QString& name);
    void loadingChanged();

private:
    void startLoad(const PluginLoadRequest& request);
    void startLoadVerified(const PluginLoadRequest& request);
    void loadCoreDependencies(const PluginLoadRequest& request);
    void mountSurface(const PluginLoadRequest& request);
    void setLoading(const QString& name, bool loading);

    IntentBridgeAdapter* m_intentAdapter = nullptr;
    IntentsModuleHost* m_intentsHost = nullptr;
    CoreModuleManager* m_coreModuleManager = nullptr;  // not owned
    QString m_installedAppsRoot;

    CoreDependencyLoader* m_depLoader = nullptr;
    QSet<QString> m_registeredBackends;

    mutable QMutex m_mutex;
    QSet<QString> m_loading;
};

#pragma once

#include "CameByItself.h"
#include "RecentlyClosedStore.h"
#include "utils/HostProfile.h"

#include <QHash>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <memory>

class CoreModuleManager;
class IntentBridgeAdapter;
class IntentsModuleHost;
class PackageCoordinator;
class ClosedApps;
class PluginLoader;
class QWidget;

namespace logos::views {
class IViewSurfaceHost;
}

// UIPluginManager — owns UI app view surfaces (`IViewSurfaceHost`) in this process.
// Zero `LogosAPI`, zero `ViewModuleHost` / `ui-host`, zero `QRemoteObjectNode`.
class UIPluginManager : public QObject {
    Q_OBJECT

public:
    explicit UIPluginManager(CoreModuleManager* coreModuleManager,
                             const LogosBasecamp::HostProfile& hostProfile = {},
                             QObject* parent = nullptr);
    ~UIPluginManager() override;

    void setPackageCoordinator(PackageCoordinator* packageCoordinator);
    void setIntentAdapter(IntentBridgeAdapter* adapter);
    void setIntentsModuleHost(IntentsModuleHost* host);

    void shutdown();

    QVariantList uiModules() const;
    QVariantList launcherApps() const;
    QVariantList recentlyClosedApps() const;
    // The app that was asked for last. It may still be starting, may never have started, and may have a page of its own.
    QString currentVisibleApp() const;
    // The app in the workspace's front tab, or none. Only the workspace says it: who may ask for a file or a secret goes by it.
    QString workspaceApp() const { return m_workspaceApp; }
    void setWorkspaceApp(const QString& appName);   // the workspace says it, and no QML: not a slot
    QStringList loadingModules() const;
    QStringList stoppedApps() const { return m_stoppedApps; }

    QStringList intersectWithLoaded(const QStringList& moduleNames) const;
    void teardownUiPluginWidget(const QString& moduleName);

    QString pluginIconUrl(const QString& moduleName) const;
    QString pluginManifestVersion(const QString& moduleName) const;

    bool isShellInternalApp(const QString& name) const;
    int sectionOfApp(const QString& name) const { return m_hostProfile.sectionOfApp(name); }

    QMap<QString, QVariantMap> uiPluginMetadataSnapshot() const;
    QString appOfBackend(const QString& module) const;
    QString appOfView(const QString& module) const;   // by the installed apps' own records
    QString viewInstanceOf(const QString& app) const;  // what its tab shows; empty: it is not open
    // `instances`: all that the Runtime has now. An open app whose view is not among them was removed by somebody else, and may have been
    // installed again. Its tab is closed, as by an uninstall.
    void closeWhatIsGone(const QStringList& instances);
    // The app of this view was open when the window crashed, and its view is stopped and not shown again: it is closed [G1517, G1547].
    void leftOut(const QString& viewModule);
    // A Quit closes every app, and logosd keeps the wish for what runs when it ends itself: the modules that are to be stopped first, by the
    // modules that run now [G1547]. An app that is opening is opened no further.
    QStringList endedByAQuit(const QSet<QString>& running);
    QString backendOfApp(const QString& app) const;

    bool isUiAppLoaded(const QString& moduleName) const;
    bool isAppBackend(const QString& moduleName) const;
    logos::views::IViewSurfaceHost* surfaceFor(const QString& appName) const;

public slots:
    void loadUiModule(const QString& moduleName);
    // An app whose view is there though nobody has asked for it in this window: by the same door, and the window is told [G1517].
    void openWhatCame(const QString& appName, const CameByItself& came);
    // Its view is gone again. An opening that is still on its way ends without a word, unless the person has asked for the app meanwhile.
    void whatCameIsGone(const QString& appName);
    void unloadUiModule(const QString& moduleName);
    void restartUiModule(const QString& moduleName);
    void activateApp(const QString& appName);

    Q_INVOKABLE void confirmUnloadCascade(const QString& moduleName);
    Q_INVOKABLE void cancelUnloadCascade(const QString& moduleName);

    void loadCoreModule(const QString& moduleName);
    void unloadCoreModule(const QString& moduleName);


    void onAppLauncherClicked(const QString& appName);

signals:
    void uiModulesChanged();
    void launcherAppsChanged();
    void recentlyClosedAppsChanged();
    void loadingModulesChanged();
    void currentVisibleAppChanged();
    void workspaceAppChanged();
    void navigateToApps();
    void coreModulesChanged();

    void missingDepsPopupRequested(const QString& name,
                                   const QVariantList& blockers,
                                   const QString& summary);
    void unloadCascadeConfirmationRequested(const QString& name,
                                            const QStringList& loadedDependents);

    void pluginLoadFailedNotice(const QString& name, const QString& error);
    void moduleNotUnloaded(const QString& name, const QString& why);
    void appBackendStopped(const QString& name, QWidget* widget);
    void stoppedAppsChanged();

    void packageInstallFailedNotice(const QString& packageName, const QString& errorMessage);
    void installerChangeEnded(const QString& change);

    void pluginWindowRequested(QWidget* widget, const QString& title, bool cameByItself);
    void pluginWindowRemoveRequested(QWidget* widget);
    void presentAppRequested(QWidget* widget);

    void appReady(const QString& name);
    void uiPluginMetadataChanged();

private slots:
    void onSurfaceLoaded(const QString& name, logos::views::IViewSurfaceHost* surface);
    void onPluginLoadFailed(const QString& name, const QString& error, bool hasStartedModules);
    void onUiPluginsFetched(const QVariantList& uiPlugins);

private:
    struct PendingUnload {
        bool active = false;
        QString name;
    };

    void setCurrentVisibleApp(const QString& pluginName);
    QStringList findAvailableUiPlugins() const;
    void reloadLoadedPluginIcon(const QString& name, QWidget* widget) const;
    // The app's picture, or nothing. Which file it is the app says itself, so only one that lies in its own folder counts, links followed,
    // and only a PNG or a JPEG of at most 1024 x 1024 and 2 MiB.
    QString pluginIconFile(const QString& name) const;
    QString resolveQmlViewPath(const QVariantMap& meta) const;
    QString backendModuleOf(const QVariantMap& meta) const;
    void openStartupApps();
    void load(const QString& moduleName);
    void letGo(logos::views::IViewSurfaceHost* surface);
    bool hasBackendPlugin(const QString& name) const;
    QStringList loadedCoreModules() const;
    QStringList loadedDependentsOf(const QString& name) const;
    void unloadUiModuleImpl(const QString& moduleName);
    void viewEnded(const QString& app);
    void endModulesOf(const QString& app);
    QStringList ownModulesOf(const QString& app) const;
    QString usedBy(const QString& app, const QSet<QString>& running, const QHash<QString, QStringList>& ending = {}) const;
    static bool isBackendNameFor(const QString& appName, const QString& backend);
    static bool isOwnBackend(const QVariantMap& meta);
    QVariantMap buildAppRow(const QString& pluginName) const;

    const LogosBasecamp::HostProfile m_hostProfile;
    CoreModuleManager* m_coreModuleManager = nullptr;
    PackageCoordinator* m_packageCoordinator = nullptr;

    QString m_pendingGatedLoadName;
    QMetaObject::Connection m_pendingGatedLoadConn;
    bool m_startupAppsOpened = false;
    QMetaObject::Connection m_startupOpenConn;
    PluginLoader* m_pluginLoader = nullptr;
    ClosedApps* m_closedApps = nullptr;

    QMap<QString, logos::views::IViewSurfaceHost*> m_surfaces;
    QMap<QString, QPointer<QWidget>> m_uiModuleWidgets;

    QSet<QString> m_loadedApps;
    QHash<QString, CameByItself> m_cameByItself;   // while their surfaces are made, and until the person asks for them
    QStringList m_stoppedApps;
    QString m_currentVisibleApp;
    QString m_workspaceApp;

    std::unique_ptr<RecentlyClosedStore> m_recentlyClosed;
    QMap<QString, QVariantMap> m_uiPluginMetadata;
    PendingUnload m_pendingUnload;
    bool m_shuttingDown = false;
};

#include "UIPluginManager.h"

#include "lcn/LcnCoreRuntime.h"

#include "AppsModel.h"
#include "CoreModuleManager.h"
#include "IntentBridgeAdapter.h"
#include "LogosQmlBridge.h"
#include "PackageCoordinator.h"
#include "ClosedApps.h"
#include "PluginLoader.h"
#include "interfaces/DefaultApps.h"
#include "utils/BuiltInApps.h"
#include "utils/DependencyBlocker.h"
#include "utils/LogosBasecampPaths.h"
#include "utils/ManifestFile.h"
#include "views/IViewSurfaceHost.h"

#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QIcon>
#include <QImageReader>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMetaObject>
#include <QPixmap>
#include <QPointer>
#include <QSet>
#include <QUrl>
#include <QWidget>

UIPluginManager::UIPluginManager(CoreModuleManager* coreModuleManager,
                                 const LogosBasecamp::HostProfile& hostProfile,
                                 QObject* parent)
    : QObject(parent)
    , m_hostProfile(hostProfile)
    , m_coreModuleManager(coreModuleManager)
{
    m_recentlyClosed = std::make_unique<RecentlyClosedStore>(
        LogosBasecampPaths::baseDirectory() + QStringLiteral("/recently-closed.ini"));

    connect(this, &UIPluginManager::launcherAppsChanged,
            this, &UIPluginManager::recentlyClosedAppsChanged);

    m_pluginLoader = new PluginLoader(m_coreModuleManager, this);
    if (m_hostProfile.useUserModules)
        m_pluginLoader->setInstalledAppsRoot(LogosBasecampPaths::pluginsDirectory());

    m_closedApps = new ClosedApps({.core = [this] { return m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr; },
                                   .usedBy = [this](const QString& app, const QSet<QString>& running) { return usedBy(app, running); },
                                   .stopped = [this] { emit coreModulesChanged(); }}, this);

    connect(m_pluginLoader, &PluginLoader::surfaceLoaded,
            this, &UIPluginManager::onSurfaceLoaded);
    connect(m_pluginLoader, &PluginLoader::pluginLoadFailed,
            this, &UIPluginManager::onPluginLoadFailed);
    connect(m_pluginLoader, &PluginLoader::loadingChanged,
            this, &UIPluginManager::loadingModulesChanged);
    connect(m_pluginLoader, &PluginLoader::moduleBackendStopped,
            this, [this](const QString& name) {
                qWarning() << name << "stopped: its backend or its view ended; reopen the app to restart it";
                if (!m_stoppedApps.contains(name)) {
                    m_stoppedApps.append(name);
                    emit stoppedAppsChanged();
                }
                emit appBackendStopped(name, m_uiModuleWidgets.value(name));
                // Unload, don't cover (Fable, 2026-12-10): the stopped panel stands in the view's place,
                // and the view stops behind it, with its view connections and every file id they held.
                // After this signal returns: it comes from inside the surface's own handlers.
                m_pluginLoader->viewClosed(name);  // reopening it is a new opening, checked as such
                QPointer<logos::views::IViewSurfaceHost> surface = m_surfaces.value(name);
                QMetaObject::invokeMethod(this, [this, name, surface] {
                    if (!surface || m_surfaces.value(name) != surface.data()) return;
                    if (!m_stoppedApps.contains(name)) return;   // started again meanwhile, and its view is there
                    surface->stopEndedView();
                    if (m_coreModuleManager)
                        if (auto* lcn = m_coreModuleManager->lcnRuntime()) lcn->closeAppView(name);
                }, Qt::QueuedConnection);
            });
    // Re-check open views (Fable, 2026-12-10): an open view whose pair changed (removed, installed
    // again, its mark gone) is closed, and the person is told why, in f2feba2's words. After the
    // signal returns: it can come from inside an opening's own handlers.
    connect(m_pluginLoader, &PluginLoader::openViewNoLongerHolds,
            this, [this](const QString& name, const QString& why) {
                QMetaObject::invokeMethod(this, [this, name, why] {
                    if (!m_surfaces.contains(name)) return;
                    teardownUiPluginWidget(name);
                    endModulesOf(name);
                    emit pluginLoadFailedNotice(name, why + QStringLiteral(" It was closed; open it again."));
                }, Qt::QueuedConnection);
            });
}

UIPluginManager::~UIPluginManager()
{
    shutdown();
}

void UIPluginManager::shutdown()
{
    if (m_shuttingDown) return;
    m_shuttingDown = true;
    m_closedApps->shutdown();

    const QStringList moduleNames = m_surfaces.keys();
    for (const QString& name : moduleNames) {
        unloadUiModule(name);
    }
}

void UIPluginManager::setPackageCoordinator(PackageCoordinator* packageCoordinator)
{
    if (m_packageCoordinator == packageCoordinator) return;
    m_packageCoordinator = packageCoordinator;
    if (!m_packageCoordinator) return;

    connect(m_packageCoordinator, &PackageCoordinator::uiPluginsFetched,
            this, &UIPluginManager::onUiPluginsFetched);
    connect(m_packageCoordinator, &PackageCoordinator::uiModulesChanged,
            this, &UIPluginManager::uiModulesChanged);
    connect(m_packageCoordinator, &PackageCoordinator::launcherAppsChanged,
            this, &UIPluginManager::launcherAppsChanged);
    connect(m_packageCoordinator, &PackageCoordinator::coreModulesChanged,
            this, &UIPluginManager::coreModulesChanged);
}

void UIPluginManager::setIntentAdapter(IntentBridgeAdapter* adapter)
{
    if (m_pluginLoader) m_pluginLoader->setIntentAdapter(adapter);
}

void UIPluginManager::setIntentsModuleHost(IntentsModuleHost* host)
{
    if (m_pluginLoader) m_pluginLoader->setIntentsModuleHost(host);
}

void UIPluginManager::onUiPluginsFetched(const QVariantList& uiPlugins)
{
    // The installed set was read again: the open views are checked on the same moment.
    if (m_pluginLoader) m_pluginLoader->recheckOpenViews();
    m_uiPluginMetadata.clear();
    for (const QVariant& item : uiPlugins) {
        const QVariantMap pluginInfo = item.toMap();
        const QString name = pluginInfo.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) continue;
        if (pluginInfo.value(QStringLiteral("view")).toString().isEmpty()) continue;
        m_uiPluginMetadata[name] = pluginInfo;
    }

    for (auto it = m_uiModuleWidgets.cbegin(); it != m_uiModuleWidgets.cend(); ++it)
        reloadLoadedPluginIcon(it.key(), it.value());

    emit uiModulesChanged();
    emit launcherAppsChanged();
    emit uiPluginMetadataChanged();
    m_closedApps->lookAgain();

    openStartupApps();
}

void UIPluginManager::openStartupApps()
{
    const QStringList& apps = m_hostProfile.appsToOpen;
    if (apps.isEmpty() || m_startupAppsOpened) return;

    if (m_packageCoordinator && !m_packageCoordinator->dependencyDataReady()) {
        if (!m_startupOpenConn) {
            m_startupOpenConn = connect(
                m_packageCoordinator, &PackageCoordinator::dependencyDataReadyChanged,
                this, &UIPluginManager::openStartupApps);
        }
        return;
    }
    QObject::disconnect(m_startupOpenConn);
    m_startupAppsOpened = true;

    for (const QString& name : apps) {
        if (!m_uiPluginMetadata.contains(name)) {
            qWarning().noquote() << "App" << name << "was not found by the package manager";
            continue;
        }
        loadUiModule(name);
    }
    setCurrentVisibleApp(apps.first());
}

namespace {
constexpr qint64 kPictureBytes = 2 * 1024 * 1024;
constexpr int kPictureSide = 1024;
}  // namespace

void UIPluginManager::reloadLoadedPluginIcon(const QString& name, QWidget* widget) const
{
    if (!widget) return;
    QFile f(pluginIconFile(name));
    QPixmap pm;
    if (!f.fileName().isEmpty() && f.open(QIODevice::ReadOnly)) pm.loadFromData(f.read(kPictureBytes));
    widget->setWindowIcon(pm.isNull() ? QIcon() : QIcon(pm));   // none any more: the tab gets the neutral one
}

QVariantList UIPluginManager::uiModules() const
{
    QVariantList modules;
    const QStringList availablePlugins = findAvailableUiPlugins();

    for (const QString& pluginName : availablePlugins) {
        const QVariantMap& meta = m_uiPluginMetadata.value(pluginName);
        const bool isInstalled = meta.value(QStringLiteral("isInstalled"), true).toBool();

        QVariantMap module;
        module[QStringLiteral("name")] = pluginName;
        module[QStringLiteral("isInstalled")] = isInstalled;
        module[QStringLiteral("isLoaded")] = m_surfaces.contains(pluginName);
        module[QStringLiteral("isMainUi")] = (pluginName == QLatin1String("main_ui"));
        module[QStringLiteral("iconPath")] = pluginIconUrl(pluginName);
        module[QStringLiteral("displayName")] = meta.value(QStringLiteral("displayName"));
        module[QStringLiteral("description")] = meta.value(QStringLiteral("description"));
        module[QStringLiteral("repositoryUrl")] = meta.value(QStringLiteral("repositoryUrl"));
        module[QStringLiteral("version")] = meta.value(QStringLiteral("version"));

        const QStringList missing = (isInstalled && m_packageCoordinator)
            ? m_packageCoordinator->missingDepsOf(pluginName)
            : QStringList{};
        module[QStringLiteral("installType")] = (isInstalled && m_packageCoordinator)
            ? m_packageCoordinator->installType(pluginName)
            : QString();
        module[QStringLiteral("hasMissingDeps")] = !missing.isEmpty();
        module[QStringLiteral("missingDeps")] = missing;
        module[QStringLiteral("depBlockKind")] = (isInstalled && m_packageCoordinator)
            ? logos::summariseDependencyBlockers(
                  m_packageCoordinator->blockingDepsOf(pluginName))
            : QString();

        modules.append(module);
    }

    return modules;
}

// Under this mark PackageCoordinator names a backend only from the installed record's modules, or from what comes with Basecamp. All else
// is the app's own word (a local folder's files, `backendModuleOf`, `basecamp-app.cbor` in PluginLoader) and may name another's module.
bool UIPluginManager::isOwnBackend(const QVariantMap& meta)
{
    return meta.value(QStringLiteral("isQ5View")).toBool() && !meta.value(QStringLiteral("backend")).toString().isEmpty();
}

void UIPluginManager::loadUiModule(const QString& moduleName)
{
    m_cameByItself.remove(moduleName);
    load(moduleName);
}

void UIPluginManager::openWhatCame(const QString& appName, const CameByItself& came)
{
    if (m_surfaces.contains(appName)) return;
    m_cameByItself.insert(appName, came);
    load(appName);
}

void UIPluginManager::whatCameIsGone(const QString& appName)
{
    if (m_cameByItself.remove(appName)) m_pluginLoader->giveUp(appName);
}

void UIPluginManager::load(const QString& moduleName)
{
    qDebug() << "Loading UI module:" << moduleName;

    if (m_surfaces.contains(moduleName)) {
        activateApp(moduleName);
        return;
    }

    // While the installed packages cannot be read, an app that needs no package (a built-in one) opens all the same.
    const bool knownWithout = m_packageCoordinator && m_packageCoordinator->installedUnknown()
        && m_uiPluginMetadata.contains(moduleName);
    if (m_packageCoordinator && !m_packageCoordinator->dependencyDataReady() && !knownWithout) {
        QObject::disconnect(m_pendingGatedLoadConn);
        m_pendingGatedLoadName = moduleName;
        QPointer<UIPluginManager> self(this);
        m_pendingGatedLoadConn = connect(
            m_packageCoordinator, &PackageCoordinator::dependencyDataReadyChanged,
            this, [self, moduleName]() {
                if (!self) return;
                if (self->m_pendingGatedLoadName != moduleName) return;
                self->m_pendingGatedLoadName.clear();
                QObject::disconnect(self->m_pendingGatedLoadConn);
                self->load(moduleName);
            });
        return;
    }

    if (logos::builtin::isBuiltIn(moduleName) && m_uiPluginMetadata.contains(moduleName)
        && m_uiPluginMetadata.value(moduleName).value(QStringLiteral("installType")).toString()
               != QLatin1String("embedded")) {
        const QString dir = QDir::toNativeSeparators(
            m_uiPluginMetadata.value(moduleName).value(QStringLiteral("installDir")).toString());
        qWarning() << "Refusing to load" << moduleName << "from" << dir
                   << "- not the copy that came with Basecamp";
        emit pluginLoadFailedNotice(moduleName,
            QStringLiteral("It was not started because it comes with Basecamp, and this copy is "
                           "not the one that did. Remove %1, then restart Basecamp.").arg(dir));
        return;
    }

    const QVariantList blockers = m_packageCoordinator
        ? m_packageCoordinator->blockingDepsOf(moduleName)
        : QVariantList{};
    if (!blockers.isEmpty()) {
        const QString summary = logos::summariseDependencyBlockers(blockers);
        emit missingDepsPopupRequested(moduleName, blockers, summary);
        return;
    }

    const QVariantMap& meta = m_uiPluginMetadata.value(moduleName);
    PluginLoadRequest request;
    request.name = moduleName;
    request.type = UIPluginType::UiQml;
    request.installDir = meta.value(QStringLiteral("installDir")).toString();
    request.qmlViewPath = resolveQmlViewPath(meta);

    const QString qmlSource = m_hostProfile.qmlSources.value(moduleName);
    if (!qmlSource.isEmpty()) {
        const QString entry = QDir(qmlSource).filePath(
            QFileInfo(request.qmlViewPath).fileName());
        if (QFileInfo(entry).isFile()) {
            request.qmlViewPath = entry;
            if (qgetenv("LOGOS_QML_HOT_RELOAD") != "0")
                request.hotReloadDir = qmlSource;
        }
    }

    if (hasBackendPlugin(moduleName))
        request.mainFilePath = meta.value(QStringLiteral("mainFilePath")).toString();
    request.backendModule = backendModuleOf(meta);
    request.viewModule = meta.value(QStringLiteral("viewModule")).toString();
    request.schemaPath = meta.value(QStringLiteral("schemaPath")).toString();
    request.expectedContractRootHex = meta.value(QStringLiteral("contractRoot")).toString();
    request.prefetchModels = meta.value(QStringLiteral("prefetchModels")).toStringList();
    request.ownBackend = isOwnBackend(meta);
    request.coreDependencies = meta.value(QStringLiteral("dependencies")).toList();
    request.optionalCoreDependencies = meta.value(QStringLiteral("optionalDependencies")).toList();
    if (const auto it = m_cameByItself.constFind(moduleName); it != m_cameByItself.cend()) request.came = *it;
    request.after = m_closedApps->openedAgain(moduleName);

    m_pluginLoader->load(request);
}

void UIPluginManager::onSurfaceLoaded(const QString& name, logos::views::IViewSurfaceHost* surface)
{
    if (!surface || !surface->widget()) return;

    m_surfaces[name] = surface;
    m_uiModuleWidgets[name] = surface->widget();
    m_loadedApps.insert(name);
    reloadLoadedPluginIcon(name, surface->widget());   // before the workspace makes its tab
    // Started again by command under its stopped panel: it runs, and the window takes the panel away.
    if (m_stoppedApps.removeAll(name) > 0) emit stoppedAppsChanged();

    // Wire installer app signals from DynamicReplica if present.
    if (LogosQmlBridge* bridge = surface->bridge()) {
        const auto* defaultApp = logos::defaultapps::appNamed(name);
        if (defaultApp && defaultApp->app == name && !defaultApp->mayAsk.isEmpty()) {
            QObject* installer = bridge->module(name);
            if (installer && installer->metaObject()->indexOfSignal("changeEnded(QString)") != -1) {
                connect(installer, SIGNAL(changeEnded(QString)),
                        this, SIGNAL(installerChangeEnded(QString)));
            }
        }
    }

    emit uiModulesChanged();
    emit launcherAppsChanged();
    emit pluginWindowRequested(surface->widget(), name, m_cameByItself.remove(name));
    emit navigateToApps();
    emit appReady(name);

    qDebug() << "Successfully loaded UI app surface:" << name;
}

void UIPluginManager::onPluginLoadFailed(const QString& name, const QString& error, bool hasStartedModules)
{
    qWarning().noquote() << "Failed to load UI module" << name << ":\n" << error;
    m_cameByItself.remove(name);
    viewEnded(name);
    if (hasStartedModules) endModulesOf(name);   // it has no tab, as if it was closed. A start that failed is PluginLoader's to end [G1501].
    emit pluginLoadFailedNotice(name, error);
}

QStringList UIPluginManager::loadingModules() const
{
    return m_pluginLoader ? m_pluginLoader->loadingPlugins() : QStringList{};
}

void UIPluginManager::unloadUiModule(const QString& moduleName)
{
    if (m_shuttingDown) {
        unloadUiModuleImpl(moduleName);
        return;
    }
    QMetaObject::invokeMethod(this, [this, moduleName] {
        unloadUiModuleImpl(moduleName);
    }, Qt::QueuedConnection);
}

void UIPluginManager::restartUiModule(const QString& moduleName)
{
    QMetaObject::invokeMethod(this, [this, moduleName] {
        unloadUiModuleImpl(moduleName);
        if (m_surfaces.contains(moduleName)) return;
        loadUiModule(moduleName);
    }, Qt::QueuedConnection);
}

void UIPluginManager::unloadUiModuleImpl(const QString& moduleName)
{
    if (!m_surfaces.contains(moduleName)) return;

    const bool reentryForSameModule =
        m_pendingUnload.active && m_pendingUnload.name == moduleName;
    if (!m_shuttingDown && !reentryForSameModule) {
        const QStringList loadedDeps = loadedDependentsOf(moduleName);
        if (!loadedDeps.isEmpty()) {
            m_pendingUnload = {true, moduleName};
            emit unloadCascadeConfirmationRequested(moduleName, loadedDeps);
            return;
        }
    }

    QPointer<QWidget> widget(m_uiModuleWidgets.take(moduleName));
    logos::views::IViewSurfaceHost* surface = m_surfaces.take(moduleName);

    if (widget) emit pluginWindowRemoveRequested(widget);
    if (surface) letGo(surface);
    if (widget) widget->deleteLater();

    viewEnded(moduleName);
    endModulesOf(moduleName);

    m_loadedApps.remove(moduleName);
    if (m_stoppedApps.removeAll(moduleName) > 0) emit stoppedAppsChanged();

    if (m_recentlyClosed && !m_shuttingDown && !isShellInternalApp(moduleName)) {
        m_recentlyClosed->record(moduleName);
        emit recentlyClosedAppsChanged();
    }

    emit uiModulesChanged();
    emit launcherAppsChanged();

    if (m_currentVisibleApp == moduleName) {
        m_currentVisibleApp.clear();
        emit currentVisibleAppChanged();
    }
}

// The loader names an app, not a surface, when it says that a view ended: what an old surface still reports until it
// is deleted would close the view that took its place.
void UIPluginManager::letGo(logos::views::IViewSurfaceHost* surface)
{
    surface->disconnect(m_pluginLoader);
    surface->unload();
    surface->deleteLater();
}

void UIPluginManager::teardownUiPluginWidget(const QString& moduleName)
{
    // An app can be on its way still, and what opens it would go on beside the uninstall.
    const bool wasOpening = m_pluginLoader->giveUp(moduleName);
    if (!wasOpening && !m_surfaces.contains(moduleName) && !m_uiModuleWidgets.contains(moduleName))
        return;

    QPointer<QWidget> widget(m_uiModuleWidgets.take(moduleName));
    logos::views::IViewSurfaceHost* surface = m_surfaces.take(moduleName);

    if (widget) emit pluginWindowRemoveRequested(widget);
    if (surface) letGo(surface);
    if (widget) widget->deleteLater();

    viewEnded(moduleName);

    m_loadedApps.remove(moduleName);
    if (m_stoppedApps.removeAll(moduleName) > 0) emit stoppedAppsChanged();

    if (m_recentlyClosed) {
        m_recentlyClosed->forget(moduleName);
        emit recentlyClosedAppsChanged();
    }

    if (m_currentVisibleApp == moduleName) {
        m_currentVisibleApp.clear();
        emit currentVisibleAppChanged();
    }
}

void UIPluginManager::activateApp(const QString& appName)
{
    QWidget* widget = m_uiModuleWidgets.value(appName);
    if (!widget) return;
    setCurrentVisibleApp(appName);
    emit presentAppRequested(widget);
}

QMap<QString, QVariantMap> UIPluginManager::uiPluginMetadataSnapshot() const
{
    return m_uiPluginMetadata;
}

QString UIPluginManager::appOfView(const QString& module) const
{
    for (const auto& [app, meta] : m_uiPluginMetadata.asKeyValueRange())
        if (!module.isEmpty() && meta.value(QStringLiteral("viewModule")).toString() == module) return app;
    return {};
}

QString UIPluginManager::viewInstanceOf(const QString& app) const
{
    const auto* surface = m_surfaces.value(app);
    return surface ? surface->viewInstance() : QString();
}

void UIPluginManager::closeWhatIsGone(const QStringList& instances)
{
    for (const QString& app : m_surfaces.keys()) {
        const QString shown = viewInstanceOf(app);
        if (shown.isEmpty() || instances.contains(shown) || logos::builtin::isBuiltIn(app)) continue;
        qInfo().noquote() << app << "was removed, or is installed anew: its tab is closed";
        teardownUiPluginWidget(app);
    }
}

QString UIPluginManager::appOfBackend(const QString& module) const
{
    const QString suffix = QStringLiteral("_backend");
    if (!module.endsWith(suffix)) return {};
    const QString app = module.chopped(suffix.size());
    if (backendOfApp(app) != module) return {};
    if (m_coreModuleManager && m_coreModuleManager->knownModules().contains(module)
        && !isAppBackend(module))
        return {};
    return app;
}

QString UIPluginManager::backendOfApp(const QString& app) const
{
    const auto it = m_uiPluginMetadata.constFind(app);
    if (it == m_uiPluginMetadata.cend()) return {};
    const QString backend = backendModuleOf(it.value());
    return isBackendNameFor(app, backend) ? backend : QString();
}

bool UIPluginManager::isUiAppLoaded(const QString& moduleName) const
{
    return m_surfaces.contains(moduleName) || m_uiModuleWidgets.contains(moduleName);
}

bool UIPluginManager::isAppBackend(const QString& moduleName) const
{
    return m_pluginLoader && m_pluginLoader->isRegisteredBackend(moduleName);
}

logos::views::IViewSurfaceHost* UIPluginManager::surfaceFor(const QString& appName) const
{
    return m_surfaces.value(appName, nullptr);
}

void UIPluginManager::setCurrentVisibleApp(const QString& pluginName)
{
    if (m_currentVisibleApp != pluginName) {
        m_currentVisibleApp = pluginName;
        emit currentVisibleAppChanged();
        emit launcherAppsChanged();
    }
}

void UIPluginManager::setWorkspaceApp(const QString& appName)
{
    setCurrentVisibleApp(appName);
    if (m_workspaceApp == appName) return;
    m_workspaceApp = appName;
    emit workspaceAppChanged();
}

QString UIPluginManager::currentVisibleApp() const
{
    return m_currentVisibleApp;
}

void UIPluginManager::loadCoreModule(const QString& moduleName)
{
    QMetaObject::invokeMethod(this, [this, moduleName] {
        if (!m_coreModuleManager) return;
        QPointer<UIPluginManager> self(this);
        m_coreModuleManager->loadModuleInBackground(moduleName, [self](bool success) {
            if (self && success) emit self->coreModulesChanged();
        });
    }, Qt::QueuedConnection);
}

void UIPluginManager::unloadCoreModule(const QString& moduleName)
{
    if (m_shuttingDown) {
        if (m_coreModuleManager) m_coreModuleManager->unloadModule(moduleName);
        return;
    }

    QMetaObject::invokeMethod(this, [this, moduleName] {
        const bool reentryForSameModule =
            m_pendingUnload.active && m_pendingUnload.name == moduleName;
        if (!reentryForSameModule) {
            const QStringList loadedDeps = loadedDependentsOf(moduleName);
            if (!loadedDeps.isEmpty()) {
                m_pendingUnload = {true, moduleName};
                emit unloadCascadeConfirmationRequested(moduleName, loadedDeps);
                return;
            }
        }
        if (!m_coreModuleManager) return;
        m_coreModuleManager->unloadModuleInBackground(moduleName, [self = QPointer<UIPluginManager>(this), moduleName](const QString& why) {
            if (!self) return;
            if (why.isEmpty()) emit self->coreModulesChanged();
            else emit self->moduleNotUnloaded(moduleName, why);
        });
    }, Qt::QueuedConnection);
}

bool UIPluginManager::isShellInternalApp(const QString& name) const
{
    if (name == QLatin1String("main_ui")) return true;
    return m_hostProfile.isSectionApp(name);
}

QVariantMap UIPluginManager::buildAppRow(const QString& pluginName) const
{
    QVariantMap app;
    app[QStringLiteral("name")] = pluginName;
    app[QStringLiteral("displayName")] =
        m_uiPluginMetadata.value(pluginName).value(QStringLiteral("displayName")).toString();
    app[QStringLiteral("isLoaded")] = m_loadedApps.contains(pluginName);
    app[QStringLiteral("iconPath")] = pluginIconUrl(pluginName);
    app[QStringLiteral("supportsFullBleedIcon")] =
        AppsModel::supportsFullBleedIcon(pluginManifestVersion(pluginName));
    const QStringList missing = m_packageCoordinator
        ? m_packageCoordinator->missingDepsOf(pluginName)
        : QStringList{};
    app[QStringLiteral("hasMissingDeps")] = !missing.isEmpty();
    app[QStringLiteral("depBlockKind")] = m_packageCoordinator
        ? logos::summariseDependencyBlockers(
              m_packageCoordinator->blockingDepsOf(pluginName))
        : QString();
    return app;
}

QVariantList UIPluginManager::launcherApps() const
{
    QVariantList apps;
    QStringList availablePlugins = findAvailableUiPlugins();

    if (m_hostProfile.launcherLimitedToOpenedApps) {
        QStringList shown;
        for (const QString& name : m_hostProfile.appsToOpen)
            if (availablePlugins.contains(name)) shown << name;
        for (const QString& name : availablePlugins)
            if (!shown.contains(name) && m_loadedApps.contains(name)) shown << name;
        availablePlugins = shown;
    }

    for (const QString& pluginName : availablePlugins) {
        if (isShellInternalApp(pluginName)) continue;
        apps.append(buildAppRow(pluginName));
    }
    return apps;
}

QVariantList UIPluginManager::recentlyClosedApps() const
{
    QVariantList apps;
    if (!m_recentlyClosed) return apps;
    const QStringList available = findAvailableUiPlugins();
    for (const QString& name : m_recentlyClosed->names()) {
        if (isShellInternalApp(name) || !available.contains(name)) continue;
        apps.append(buildAppRow(name));
    }
    return apps;
}

void UIPluginManager::onAppLauncherClicked(const QString& appName)
{
    setCurrentVisibleApp(appName);
    if (m_loadedApps.contains(appName))
        activateApp(appName);
    else
        loadUiModule(appName);
}

void UIPluginManager::confirmUnloadCascade(const QString& moduleName)
{
    if (!m_pendingUnload.active || m_pendingUnload.name != moduleName) return;
    m_pendingUnload = {};

    QMetaObject::invokeMethod(this, [this, moduleName] {
        if (!m_coreModuleManager) return;
        const auto ended = [self = QPointer<UIPluginManager>(this), moduleName, loadedDeps = loadedDependentsOf(moduleName)](const QString& why) {
            if (!self) return;
            if (!why.isEmpty()) {
                emit self->moduleNotUnloaded(moduleName, why);
                return;
            }
            for (const QString& dep : loadedDeps)
                self->teardownUiPluginWidget(dep);

            self->unloadUiModuleImpl(moduleName);

            emit self->coreModulesChanged();
            emit self->uiModulesChanged();
            emit self->launcherAppsChanged();
        };
        if (m_coreModuleManager->lcnRuntime()) m_coreModuleManager->unloadModuleInBackground(moduleName, ended);
        else ended(m_coreModuleManager->unloadModuleWithDependents(moduleName) ? QString() : QStringLiteral("It could not be stopped."));
    }, Qt::QueuedConnection);
}

void UIPluginManager::cancelUnloadCascade(const QString& moduleName)
{
    if (!m_pendingUnload.active || m_pendingUnload.name != moduleName) return;
    m_pendingUnload = {};
}

bool UIPluginManager::isBackendNameFor(const QString& appName, const QString& backend)
{
    return !backend.isEmpty() && backend == appName + QStringLiteral("_backend");
}

void UIPluginManager::viewEnded(const QString& app)
{
    // [G967 on] The app's view connections end with it, and every file id it was given.
    if (m_pluginLoader) m_pluginLoader->viewClosed(app);
    if (m_coreModuleManager) {
        if (auto* lcn = m_coreModuleManager->lcnRuntime()) lcn->closeAppView(app);
    }
}

// [G1547] An app that was closed runs no more. What came with Basecamp does, and so does everything when the window itself ends.
void UIPluginManager::endModulesOf(const QString& app)
{
    if (m_shuttingDown || isShellInternalApp(app) || logos::builtin::isBuiltIn(app)) return;
    m_closedApps->close({app, m_uiPluginMetadata.value(app).value(QStringLiteral("viewModule")).toString(), ownModulesOf(app)});
}

void UIPluginManager::leftOut(const QString& viewModule)
{
    const QString app = appOfView(viewModule);
    if (!app.isEmpty() && !isUiAppLoaded(app) && !m_pluginLoader->isLoading(app)) endModulesOf(app);
}

QStringList UIPluginManager::endedByAQuit(const QSet<QString>& running)
{
    QHash<QString, QStringList> ending = m_closedApps->notEnded();
    for (const QString& app : m_surfaces.keys() + m_pluginLoader->loadingPlugins()) {
        if (isShellInternalApp(app) || logos::builtin::isBuiltIn(app)) continue;
        ending.insert(app, ownModulesOf(app));
        if (m_pluginLoader->isLoading(app)) teardownUiPluginWidget(app);
    }
    // What another package needs goes on, and what that one needs then does too.
    for (bool again = true; again;) {
        again = false;
        for (const QString& app : ending.keys())
            if (!usedBy(app, running, ending).isEmpty()) again = ending.remove(app);
    }
    QStringList modules;
    for (const QStringList& its : std::as_const(ending)) modules << its;
    return modules;
}

// Without its view, its backend first. A package's are in the Package Manager's record of it, whatever they are called. Of an app from a local
// folder only the app's own word is there, and that may name another's module: it counts where the module is called after the app.
QStringList UIPluginManager::ownModulesOf(const QString& app) const
{
    const QVariantMap meta = m_uiPluginMetadata.value(app);
    const QString backend = backendModuleOf(meta);
    QStringList modules = m_packageCoordinator ? m_packageCoordinator->modulesOf(app) : QStringList();
    const bool isOwn = modules.removeAll(backend) > 0 || isOwnBackend(meta) || isBackendNameFor(app, backend);
    modules.removeAll(meta.value(QStringLiteral("viewModule")).toString());
    if (isOwn) modules.prepend(backend);
    return modules;
}

QString UIPluginManager::usedBy(const QString& app, const QSet<QString>& running, const QHash<QString, QStringList>& ending) const
{
    if (!m_packageCoordinator) return {};
    for (const QString& other : m_packageCoordinator->neededBy(app)) {
        if (other == app || ending.contains(other)) continue;
        if (isUiAppLoaded(other) || m_pluginLoader->isLoading(other)) return other;
        const QStringList modules = m_packageCoordinator->modulesOf(other);
        if (std::any_of(modules.cbegin(), modules.cend(), [&running](const QString& m) { return running.contains(m); })) return other;
    }
    return {};
}

QString UIPluginManager::backendModuleOf(const QVariantMap& meta) const
{
    QString backend = meta.value(QStringLiteral("backend")).toString();
    QByteArray bytes;
    if (backend.isEmpty()
        && logos::manifest::read(meta.value(QStringLiteral("installDir")).toString(), &bytes)
               == logos::manifest::Read::Ok) {
        backend = QJsonDocument::fromJson(bytes).object()
                      .value(QStringLiteral("backend")).toString();
    }
    return backend;
}

QString UIPluginManager::resolveQmlViewPath(const QVariantMap& meta) const
{
    const QString installDir = meta.value(QStringLiteral("installDir")).toString();
    const QString viewField = meta.value(QStringLiteral("view")).toString();
    if (viewField.isEmpty()) return QString();
    return QDir(installDir).filePath(viewField);
}

bool UIPluginManager::hasBackendPlugin(const QString& name) const
{
    const QString mainPath = m_uiPluginMetadata.value(name).value(QStringLiteral("mainFilePath")).toString();
    if (mainPath.isEmpty()) return false;
    return mainPath.endsWith(QStringLiteral(".so"), Qt::CaseInsensitive)
        || mainPath.endsWith(QStringLiteral(".dylib"), Qt::CaseInsensitive)
        || mainPath.endsWith(QStringLiteral(".dll"), Qt::CaseInsensitive);
}

QStringList UIPluginManager::findAvailableUiPlugins() const
{
    return m_uiPluginMetadata.keys();
}

QStringList UIPluginManager::loadedCoreModules() const
{
    return m_coreModuleManager ? m_coreModuleManager->loadedModules() : QStringList{};
}

QStringList UIPluginManager::loadedDependentsOf(const QString& name) const
{
    const QStringList dependents = m_packageCoordinator
        ? m_packageCoordinator->dependentsOf(name)
        : QStringList{};
    if (dependents.isEmpty()) return {};

    const QStringList loadedCore = loadedCoreModules();
    QSet<QString> loadedSet(loadedCore.cbegin(), loadedCore.cend());
    for (auto it = m_surfaces.cbegin(); it != m_surfaces.cend(); ++it)
        loadedSet.insert(it.key());

    QStringList result;
    for (const QString& dep : dependents) {
        if (loadedSet.contains(dep)) result << dep;
    }
    return result;
}

QString UIPluginManager::pluginIconFile(const QString& pluginName) const
{
    const QVariantMap meta = m_uiPluginMetadata.value(pluginName);
    QString icon = meta.value(QStringLiteral("icon")).toString();
    if (icon.startsWith(QLatin1String(":/"))) icon.remove(0, 2);
    const QString folder = QFileInfo(meta.value(QStringLiteral("installDir")).toString()).canonicalFilePath();
    if (icon.isEmpty() || folder.isEmpty()) return {};
    const QFileInfo file(QFileInfo(QDir(folder).filePath(icon)).canonicalFilePath());
    if (!file.isFile() || !file.filePath().startsWith(folder + QLatin1Char('/')) || file.size() > kPictureBytes) return {};
    // By its first bytes, before anything is decoded. No SVG: one can name any other file, and Qt then opens that.
    QFile picture(file.filePath());
    if (!picture.open(QIODevice::ReadOnly)) return {};
    QImageReader reader(&picture);
    reader.setDecideFormatFromContent(true);
    const QByteArray format = reader.format();
    if (format != "png" && format != "jpeg") return {};
    const QSize size = reader.size();
    return !size.isEmpty() && size.width() <= kPictureSide && size.height() <= kPictureSide ? file.filePath() : QString();
}

QString UIPluginManager::pluginIconUrl(const QString& pluginName) const
{
    const QString filePath = pluginIconFile(pluginName);
    if (filePath.isEmpty()) return {};
    const qint64 mtimeMs = QFileInfo(filePath).lastModified().toMSecsSinceEpoch();
    return QUrl::fromLocalFile(filePath).toString() + QStringLiteral("?v=") + QString::number(mtimeMs);
}

QString UIPluginManager::pluginManifestVersion(const QString& pluginName) const
{
    return m_uiPluginMetadata.value(pluginName).value(QStringLiteral("manifestVersion")).toString();
}

QStringList UIPluginManager::intersectWithLoaded(const QStringList& moduleNames) const
{
    if (moduleNames.isEmpty()) return {};

    const QStringList loadedCore = loadedCoreModules();
    QSet<QString> loadedSet(loadedCore.cbegin(), loadedCore.cend());
    for (auto it = m_surfaces.cbegin(); it != m_surfaces.cend(); ++it)
        loadedSet.insert(it.key());

    QStringList result;
    for (const QString& name : moduleNames) {
        if (loadedSet.contains(name)) result << name;
    }
    return result;
}

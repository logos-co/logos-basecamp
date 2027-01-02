#include "MainUIBackend.h"
#include "OfflineCatalogueController.h"
#include "dialogs/SheetGate.h"
#include "lcn/CatalogueOps.h"
#include "lcn/HiddenWindow.h"
#include "lcn/LcnCoreRuntime.h"
#ifndef LOGOS_BASECAMP_SHELL_MODULE
#include "lcn/SensitivePrompt.h"
#endif
#include "lcn/StoreOrderRunner.h"
#include "views/DialogFolder.h"
#include "views/IViewSurfaceHost.h"


#include <QApplication>
#include <QDebug>
#include <QFileDialog>
#include <QFileInfo>
#include <QMessageBox>
#include <QUuid>

#include "IntentBridgeAdapter.h"
#include "IntentBroker.h"
#include "IntentRegistry.h"
#include "LogosIntent.h"
#include "ShellIntentChooser.h"
#include "ShellIntentInstaller.h"
#include "ShellIntentEndpoint.h"
#include "ShellIntents.h"
#include "DefaultApps.h"
#include "IntentChooserQueue.h"
#include "ConfirmationQueue.h"
#include "links/LinkRequestCoordinator.h"
#include "UIPluginPresenter.h"
#include "intents/IntentsEventFeed.h"
#include "intents/IntentsModuleHost.h"
#include "AppsModel.h"
#include "BasecampModelRoles.h"
#include "ShellSections.h"
#include "CoreModuleManager.h"
#include "ModuleInstanceModel.h"
#include "UIPluginManager.h"
#include "PackageCoordinator.h"
#include "BuildInfo.h"
#include "utils/BuiltInApps.h"
#include "utils/InstallTrust.h"
#include "utils/InstalledPlacement.h"
#include "utils/LogosBasecampPaths.h"
#include "utils/RevealInFileManager.h"

#include <QDebug>
#include <QJSValue>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QPointer>
#include <QLoggingCategory>
#include <QMap>
#include <QNetworkInformation>
#include <QTimer>

#include <tuple>
#include <type_traits>

// Off below warnings by default:
//   QT_LOGGING_RULES="logos.basecamp.intents.debug=true"
Q_LOGGING_CATEGORY(lcBasecampIntents, "logos.basecamp.intents", QtInfoMsg)

// The shell's own capability tables and their registration live in
// ShellIntents so a unit test can reach them; this file cannot be linked into
// the test harness. Unqualified below to keep the use sites unchanged.
using namespace ShellIntents;

namespace {

// Qt's file dialog says "File not found" in an event loop of its own, in a box on the stack that is the dialog's child. When the
// window goes meanwhile, it deletes that box, and the program ends with it. So the shell says it first, and without a loop.
// Qt asks before it deletes a file in the same way. This dialog only chooses what is there: it renames, deletes and makes nothing.
class OpenDialog final : public QFileDialog {
public:
    OpenDialog(QWidget* parent, const QString& title, const QString& filter = {})
        : QFileDialog(parent, title, logos::views::dialogFolder(), filter)
    {
        setOption(QFileDialog::ReadOnly);
        connect(this, &QFileDialog::fileSelected, &logos::views::chosenInDialog);
    }

protected:
    void accept() override
    {
        for (const QString& path : selectedFiles()) {
            if (QFileInfo::exists(path)) continue;
            auto* box = new QMessageBox(QMessageBox::Warning, windowTitle(), MainUIBackend::tr("There is no \"%1\".").arg(path),
                                        QMessageBox::Ok, this);
            box->setTextFormat(Qt::PlainText);
            box->setAttribute(Qt::WA_DeleteOnClose);
            box->open();
            return;
        }
        QFileDialog::accept();
    }
};

template <typename> struct SignalArgs;
template <typename Class, typename... Args>
struct SignalArgs<void (Class::*)(Args...)> { using type = std::tuple<std::decay_t<Args>...>; };

// Re-emits `signal` as the backend's `reemitted`. connect() accepts a re-emit
// that declares fewer arguments and drops the rest without a word, so it must
// declare every one.
template <typename Sender, typename Signal, typename Reemitted>
void reemit(Sender* sender, Signal signal, MainUIBackend* backend, Reemitted reemitted)
{
    static_assert(std::is_same_v<typename SignalArgs<Signal>::type,
                                 typename SignalArgs<Reemitted>::type>,
                  "a re-emitted signal must declare every argument of the one it re-emits");
    QObject::connect(sender, signal, backend, reemitted);
}

} // namespace

MainUIBackend::MainUIBackend(ICoreRuntime* core,
                             const LogosBasecamp::HostProfile& hostProfile,
                             IntentsModuleHost* intentsHost, QObject* parent)
    : QObject(parent)
    , m_hostProfile(hostProfile)
    , m_currentActiveSectionIndex(0)
    , m_core(core)
    , m_coreModuleManager(nullptr)
    , m_uiPluginManager(nullptr)
    , m_packageCoordinator(nullptr)
    , m_uiModulesModel(new ModuleInstanceModel(this))
    , m_coreModulesModel(new ModuleInstanceModel(this))
{

    // Order matters: CoreModuleManager must exist before UIPluginManager so
    // the latter's ctor can receive a valid pointer; UIPluginManager must
    // exist before PackageCoordinator for the same reason. Qt tears children
    // down in reverse order at destruction, so PackageCoordinator dies first
    // (stops talking to the module), then UIPluginManager (tears down
    // widgets while CoreModuleManager's C API handle is still valid).


    m_appsModel         = new AppsModel(this);

    // ── Intents: constructed FIRST, and the order is load-bearing ───────
    //
    // Qt destroys children in reverse construction order, and IntentBridgeAdapter
    // tracks bridges that UIPluginManager owns indirectly. Built after it, the
    // adapter would die first and those bridge destructors would call
    // bridgeDestroyed() on freed memory. See ~IntentBridgeAdapter.
    m_intentRegistry = new IntentRegistry(this);
    m_intentBroker   = new IntentBroker(m_intentRegistry, /*presenter=*/nullptr, this);
    m_intentAdapter  = new IntentBridgeAdapter(m_intentBroker, this);
    m_chooserQueue   = new IntentChooserQueue(this);
    m_confirmations  = new ConfirmationQueue(this);
    connect(m_chooserQueue, &IntentChooserQueue::show, this,
            [this](const QString& id, const QString& intent, const QString& requester,
                   const QVariantList& providers) {
                // Its details and its not-installed section come from the
                // catalog, which is fetched the first time something needs it.
                if (m_packageCoordinator) m_packageCoordinator->requestCatalog();
                emit intentChooserRequested(id, intent, requester, providers);
            });
    connect(m_chooserQueue, &IntentChooserQueue::close, this, &MainUIBackend::intentChooserDismissed);
    // Claimed in main.cpp as soon as intents_module loaded; null when it is off.
    m_intentsHost = m_hostProfile.intentsModule ? intentsHost : nullptr;
    if (m_intentsHost) {
        m_intentsHost->setParent(this);
        m_intentsHost->setAttention(m_hostProfile.intentsAttention);
    } else if (intentsHost) {
        delete intentsHost;
    }

    m_coreModuleManager = new CoreModuleManager(m_core, this);
    // Only what the package manager installed is integrity-checked: the user
    // modules dir, which standalone mode does not use.
    if (m_hostProfile.useUserModules)
        m_coreModuleManager->setInstalledModulesRoot(LogosBasecampPaths::modulesDirectory());
    m_uiPluginManager   = new UIPluginManager(m_coreModuleManager, m_hostProfile, this);
    m_packageCoordinator    = new PackageCoordinator(m_coreModuleManager, m_uiPluginManager, m_appsModel, m_hostProfile, this);
    // Version changes: off unless the runtime is the legacy one. Under Logos Core they stay off whatever
    // else does or does not start (the owner's "7 yes"; Fable's F2: no intents_module claim needed).
    {
        const bool legacyRuntime = !m_coreModuleManager->lcnRuntime();
        m_appsModel->setVersionChangesOffered(legacyRuntime);
        m_packageCoordinator->setVersionChangesOffered(legacyRuntime);
    }
    // It shows each one, or answers it at once.
    m_confirmations->setBegin([this](const ConfirmationQueue::Request& r) {
        m_packageCoordinator->beginPackageConfirmation(r.id, r.intent, r.params, r.requester);
        return true;
    });
    m_packageCoordinator->setChangeInFlight([this]() { return !m_confirmations->changing().isEmpty(); });
    connect(m_packageCoordinator, &PackageCoordinator::installedPackagesRead,
            m_confirmations, &ConfirmationQueue::installedChanged);
    connect(m_uiPluginManager, &UIPluginManager::installerChangeEnded,
            m_confirmations, &ConfirmationQueue::changeEnded);
    // The app making a change closed: nothing is making it any more.
    connect(m_uiPluginManager, &UIPluginManager::uiModulesChanged, this, [this]() {
        const QString changing = m_confirmations->changing();
        if (!changing.isEmpty() && !m_uiPluginManager->isUiAppLoaded(changing))
            m_confirmations->requesterGone(changing);
    });
    // The platform's own backend: by features alone Qt can pick glib, which
    // outside Linux never sees the connection go.
    if (QNetworkInformation::loadDefaultBackend()) {
        qInfo() << "MainUIBackend: reachability from"
                << QNetworkInformation::instance()->backendName();
        connect(QNetworkInformation::instance(), &QNetworkInformation::reachabilityChanged,
                this, &MainUIBackend::onlineChanged);
    }

    // Setter-injection closes the cycle — UIPluginManager queries
    // PackageCoordinator for installType / missing-deps when building its
    // uiModules() list, and consumes uiPluginsFetched for its UI-specific
    // metadata cache. See UIPluginManager::setPackageCoordinator for the signal
    // connections it sets up internally.
    m_uiPluginManager->setPackageCoordinator(m_packageCoordinator);

    // Bridges become intent-capable from here on. PluginLoader attaches each
    // ui_qml app's bridge as it loads, before its QML runs.
    m_uiPluginManager->setIntentAdapter(m_intentAdapter);

    m_intentPresenter = new UIPluginPresenter(
        m_uiPluginManager,
        [this]() { return m_currentActiveSectionIndex; },
        this);
    m_intentPresenter->setDialogProbe([this]() { return m_overlayActive || (m_sheets && m_sheets->isBusy()); });
    m_intentBroker->setPresenter(m_intentPresenter);
    wireIntents();
    if (m_intentsHost) wireIntentsModule();
    wireOfflineCatalogue();

    // Forward manager signals into our own signals of the same name. QML
    // binds to these; by funneling through the facade we keep a stable
    // surface regardless of which manager emitted them.
    //
    // UIPluginManager drives uiModulesChanged/launcherAppsChanged on load/
    // unload events; PackageCoordinator's own uiModulesChanged/launcherAppsChanged
    // already flow through UIPluginManager (wired in setPackageCoordinator) so
    // we only need to listen to UIPluginManager here. The refresh slot
    // repopulates m_uiModulesModel in one shot; QML consumers listen to the
    // model's own dataChanged/modelReset signals rather than any signal here.
    connect(m_uiPluginManager, &UIPluginManager::uiModulesChanged,
            this,              &MainUIBackend::refreshUiModulesModel);
    reemit(m_uiPluginManager, &UIPluginManager::launcherAppsChanged,
           this,              &MainUIBackend::launcherAppsChanged);
    reemit(m_uiPluginManager, &UIPluginManager::recentlyClosedAppsChanged,
           this,              &MainUIBackend::recentlyClosedAppsChanged);
    reemit(m_uiPluginManager, &UIPluginManager::loadingModulesChanged,
           this,              &MainUIBackend::loadingModulesChanged);
    reemit(m_uiPluginManager, &UIPluginManager::stoppedAppsChanged,
           this,              &MainUIBackend::stoppedAppsChanged);
    reemit(m_uiPluginManager, &UIPluginManager::currentVisibleAppChanged,
           this,              &MainUIBackend::currentVisibleAppChanged);
    reemit(m_uiPluginManager, &UIPluginManager::workspaceAppChanged,
           this,              &MainUIBackend::workspaceAppChanged);
    reemit(m_uiPluginManager, &UIPluginManager::navigateToApps,
           this,              &MainUIBackend::navigateToApps);
    reemit(m_uiPluginManager, &UIPluginManager::packageInstallFailedNotice,
           this,              &MainUIBackend::installFailureNoticeRequested);
    reemit(m_uiPluginManager, &UIPluginManager::pluginLoadFailedNotice,
           this,              &MainUIBackend::loadFailureNoticeRequested);
    connect(m_uiPluginManager, &UIPluginManager::moduleNotUnloaded, this, [this](const QString& name, const QString& why) {
        emit startupNoticeRequested(QStringLiteral("Logos Basecamp — Couldn't Unload Module"),
                                    m_packageCoordinator ? m_packageCoordinator->displayNameFor(name) : name, why);
    });
    reemit(m_uiPluginManager, &UIPluginManager::missingDepsPopupRequested,
           this,              &MainUIBackend::missingDepsPopupRequested);
    reemit(m_uiPluginManager, &UIPluginManager::unloadCascadeConfirmationRequested,
           this,              &MainUIBackend::unloadCascadeConfirmationRequested);
    reemit(m_uiPluginManager, &UIPluginManager::pluginWindowRequested,
           this,              &MainUIBackend::pluginWindowRequested);
    reemit(m_uiPluginManager, &UIPluginManager::pluginWindowRemoveRequested,
           this,              &MainUIBackend::pluginWindowRemoveRequested);
    reemit(m_uiPluginManager, &UIPluginManager::presentAppRequested,
           this,              &MainUIBackend::presentAppRequested);

    // Forward PackageCoordinator dialog signals. One uninstallPlanRequested
    // serves one package or several — see buildPlanPayload.
    reemit(m_packageCoordinator, &PackageCoordinator::uninstallPlanRequested,
           this,             &MainUIBackend::uninstallPlanRequested);
    reemit(m_packageCoordinator, &PackageCoordinator::dependencyDataReadyChanged,
           this,             &MainUIBackend::dependencyDataReadyChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::installedUnknownChanged,
           this,             &MainUIBackend::installedUnknownChanged);
    // Distinct upgrade/downgrade/reinstall cascade signal — same dialog shape
    // as the uninstall variant, but the title + body need the target version +
    // UpgradeMode so a downgrade doesn't look like a bare uninstall.
    reemit(m_packageCoordinator, &PackageCoordinator::upgradeCascadeConfirmationRequested,
           this,             &MainUIBackend::upgradeCascadeConfirmationRequested);
    reemit(m_packageCoordinator, &PackageCoordinator::optionalGatePreviewUpdated,
           this, &MainUIBackend::optionalGatePreviewUpdated);
    reemit(m_packageCoordinator, &PackageCoordinator::installGateConfirmationRequested,
           this,             &MainUIBackend::installGateConfirmationRequested);
    reemit(m_packageCoordinator, &PackageCoordinator::confirmationWithdrawn,
           this,             &MainUIBackend::confirmationWithdrawn);
    connect(m_packageCoordinator, &PackageCoordinator::launchAppRequested,
            this, [this](const QString& name) {
        m_uiPluginManager->onAppLauncherClicked(name);
    }, Qt::QueuedConnection);
    // An app goes to App Manager, any other package to Package Manager.
    connect(m_packageCoordinator, &PackageCoordinator::installRequested,
            this, [this](const QString& name, const QString& repositoryUrl) {
        const QString type = m_appsModel
            ? m_appsModel->rowDataByName(name, repositoryUrl).value(QStringLiteral("type")).toString()
            : QString();
        if (logos::defaultapps::installSlotFor(type) == logos::defaultapps::Slot::Apps)
            requestAppInstall(name, repositoryUrl);
        else
            requestPackageInstall(name, repositoryUrl);
    }, Qt::QueuedConnection);

    // Package repositories — pure re-emits so QML binding to backend.*
    reemit(m_packageCoordinator, &PackageCoordinator::repositoriesChanged,
           this,             &MainUIBackend::repositoriesChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::installTrustUpdated,
           this,             &MainUIBackend::installTrustUpdated);
    reemit(m_packageCoordinator, &PackageCoordinator::trustedPublishersChanged,
           this,             &MainUIBackend::trustedPublishersChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::trustedPublisherChangeFailed,
           this,             &MainUIBackend::trustedPublisherChangeFailed);
    reemit(m_packageCoordinator, &PackageCoordinator::installRefused,
           this,             &MainUIBackend::installFailureNoticeRequested);
    connect(m_packageCoordinator, &PackageCoordinator::builtInCopySetAside,
            this,             &MainUIBackend::noticeBuiltInCopy);
    connect(m_coreModuleManager,  &CoreModuleManager::builtInCopySetAside,
            this,             &MainUIBackend::noticeBuiltInCopy);
    reemit(m_packageCoordinator, &PackageCoordinator::repositoriesLoadingChanged,
           this,             &MainUIBackend::repositoriesLoadingChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::downloadSourceChanged,
           this,             &MainUIBackend::downloadSourceChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::onboardingRequiredChanged,
           this,             &MainUIBackend::onboardingRequiredChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::storageStateChanged,
           this,             &MainUIBackend::storageStateChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::appsLoadingChanged,
           this,             &MainUIBackend::appsLoadingChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::repositoryOperationCompleted,
           this,             &MainUIBackend::repositoryOperationCompleted);

    // Any of the three managers can trigger coreModulesChanged:
    //   * CoreModuleManager on stats-tick / refresh
    //   * UIPluginManager on cascade-induced state changes (re-emits
    //     PackageCoordinator's coreModulesChanged as part of that wiring)
    // Both fan into the same refresh slot. Qt coalesces redundant dataChanged
    // notifies within a frame, so the two-connect layout doesn't cause
    // visible flicker.
    connect(m_uiPluginManager,   &UIPluginManager::coreModulesChanged,
            this, &MainUIBackend::refreshCoreModulesModel);
    connect(m_coreModuleManager, &CoreModuleManager::coreModulesChanged,
            this, &MainUIBackend::refreshCoreModulesModel);
    reemit(m_coreModuleManager, &CoreModuleManager::nodeStatusChanged,
           this, &MainUIBackend::nodeStatusChanged);
    reemit(m_coreModuleManager, &CoreModuleManager::permissionsChanged,
           this, &MainUIBackend::permissionsChanged);

    // Kick the first catalog scan now that all wiring is in place. We do
    // this AFTER setPackageCoordinator (and its signal connections) so the
    // resulting uiPluginsFetched / uiModulesChanged land on live slots.
    QTimer::singleShot(0, this, [this]() {
        m_packageCoordinator->refresh();
    });

    // What main() found before this window existed. After the event loop
    // starts, so the QML is up to show it; several share one dialog.
    const auto notices = logos::integrity::takeStartupNotices();
    if (!notices.isEmpty()) {
        QTimer::singleShot(0, this, [this, notices]() {
            if (notices.size() == 1) {
                emit startupNoticeRequested(notices.first().title, notices.first().module,
                                            notices.first().message);
                return;
            }
            QStringList names, messages;
            for (const auto& notice : notices) {
                names << notice.module;
                messages << notice.module + QStringLiteral(": ") + notice.message;
            }
            emit startupNoticeRequested(notices.first().title, names.join(QStringLiteral(", ")),
                                        messages.join(QStringLiteral("\n\n")));
        });
    }

    qDebug() << "MainUIBackend created";
}

MainUIBackend::~MainUIBackend() = default;

QAbstractItemModel* MainUIBackend::appsModel() const
{
    return m_appsModel;
}

void MainUIBackend::beginShutdown()
{
    if (m_intentsHost) m_intentsHost->shutdown();   // modules stopping now stay stopped
    if (m_uiPluginManager) {
        m_uiPluginManager->shutdown();
    }
}

int MainUIBackend::currentActiveSectionIndex() const
{
    return m_currentActiveSectionIndex;
}

void MainUIBackend::setCurrentActiveSectionIndex(int index)
{
    // Section list is owned by QML (SidebarPanel). The upper bound is
    // self-policed there; we only guard against negative indices.
    // Per-section side effects (e.g., the Modules-view auto-refresh) live
    // in the QML view that becomes visible, not here.
    if (m_currentActiveSectionIndex != index && index >= 0) {
        m_currentActiveSectionIndex = index;
        emit currentActiveSectionIndexChanged();
    } else if (index >= 0) {
        emit currentSectionChosenAgain();
    }
}

// --- coreModules() composer ------------------------------------------------
//
// coreModules is the one QML-visible property that spans multiple managers.
// Known + loaded + stats come from CoreModuleManager (raw liblogos state);
// installType comes from PackageCoordinator (populated during its dep-info
// refresh). We compose here so neither manager has to know about the other's
// schema.
QVariantList MainUIBackend::buildCoreModulesSnapshot() const
{
    QVariantList modules;
    if (!m_coreModuleManager) return modules;

    const QStringList known  = m_coreModuleManager->knownModules();
    const QStringList loaded = m_coreModuleManager->loadedModules();

    for (const QString& name : known) {
        if (m_uiPluginManager && m_uiPluginManager->isAppBackend(name)) continue;
        QVariantMap module;
        module["name"] = name;
        module["displayName"] = m_packageCoordinator ? m_packageCoordinator->displayNameFor(name) : name;
        module["isLoaded"] = loaded.contains(name);
        // installType populated lazily by refreshDependencyInfo's full-scan
        // pass on PackageCoordinator. Empty means "not known yet" — QML treats
        // that as a non-user module and hides Uninstall, which is the safe
        // default.
        module["installType"] = m_packageCoordinator ? m_packageCoordinator->installType(name) : QString();

        const QVariantMap stats = m_coreModuleManager->moduleStats(name);
        if (!stats.isEmpty()) {
            module["cpu"] = stats["cpu"];
            module["memory"] = stats["memory"];
        } else {
            module["cpu"] = "0.0";
            module["memory"] = "0.0";
        }

        modules.append(module);
    }

    return modules;
}

// --- Manager delegations ---------------------------------------------------
//
// Each slot is a one-liner routing to the right manager. These stay on
// MainUIBackend so the QML `backend.foo(...)` contract is untouched by the
// refactor (QML still sees one receiver).

QVariantList MainUIBackend::buildUiModulesSnapshot() const { return m_uiPluginManager->uiModules(); }

// Refresh slots — fold "compute snapshot + push into model" into one call
// so the ctor can wire signal→slot directly rather than routing through a
// lambda for each source of change.
void MainUIBackend::refreshUiModulesModel()
{
    m_uiModulesModel->replaceRows(buildUiModulesSnapshot());
}

void MainUIBackend::refreshCoreModulesModel()
{
    m_coreModulesModel->replaceRows(buildCoreModulesSnapshot());
}

QVariantList MainUIBackend::launcherApps() const     { return m_uiPluginManager->launcherApps(); }
QVariantList MainUIBackend::recentlyClosedApps() const { return m_uiPluginManager->recentlyClosedApps(); }
QString      MainUIBackend::currentVisibleApp() const{ return m_uiPluginManager->currentVisibleApp(); }
QString      MainUIBackend::workspaceApp() const     { return m_uiPluginManager->workspaceApp(); }
QString      MainUIBackend::appOfView(const QString& module) const { return m_uiPluginManager->appOfView(module); }
QString      MainUIBackend::viewInstanceOf(const QString& app) const { return m_uiPluginManager->viewInstanceOf(app); }
void         MainUIBackend::closeWhatIsGone(const QStringList& instances) { m_uiPluginManager->closeWhatIsGone(instances); }
void         MainUIBackend::leftOut(const QString& viewModule) { m_uiPluginManager->leftOut(viewModule); }
QStringList  MainUIBackend::endedByAQuit(const QSet<QString>& running) { return m_uiPluginManager->endedByAQuit(running); }
QStringList  MainUIBackend::loadingModules() const   { return m_uiPluginManager->loadingModules(); }
QStringList  MainUIBackend::stoppedApps() const      { return m_uiPluginManager->stoppedApps(); }

void MainUIBackend::setWaitingApps(const QSet<QString>& apps)
{
    QStringList waiting(apps.cbegin(), apps.cend());
    waiting.sort();
    if (waiting == m_waitingApps) return;
    m_waitingApps = waiting;
    emit waitingAppsChanged();
}

// UIPluginManager — UI plugin widget lifecycle + local unload cascade.
void MainUIBackend::loadUiModule(const QString& n)            { m_uiPluginManager->loadUiModule(n); }
void MainUIBackend::openWhatCame(const QString& n, const CameByItself& came) { m_uiPluginManager->openWhatCame(n, came); }
void MainUIBackend::whatCameIsGone(const QString& n)          { m_uiPluginManager->whatCameIsGone(n); }
void MainUIBackend::unloadUiModule(const QString& n)          { m_uiPluginManager->unloadUiModule(n); }
void MainUIBackend::restartUiModule(const QString& n)         { m_uiPluginManager->restartUiModule(n); }
void MainUIBackend::activateApp(const QString& n)             { m_uiPluginManager->activateApp(n); }
void MainUIBackend::confirmUnloadCascade(const QString& n)    { m_uiPluginManager->confirmUnloadCascade(n); }
void MainUIBackend::loadCoreModule(const QString& n)          { m_uiPluginManager->loadCoreModule(n); }
void MainUIBackend::unloadCoreModule(const QString& n)        { m_uiPluginManager->unloadCoreModule(n); }
void MainUIBackend::refreshUiModules()
{
    // The page's overlay stays until the list has been read, or could not be.
    beginModulesLoading();
    m_packageCoordinator->whenInstalledRead([this]() { endModulesLoading(); });
}
void MainUIBackend::whenAppsRead(std::function<void()> then) { m_packageCoordinator->whenInstalledRead(std::move(then)); }
void MainUIBackend::appsInspectorShown()
{
    if (dependencyDataReady()) whenAppsRead();
    else refreshUiModules();
}
void MainUIBackend::moduleInspectorShown()
{
    if (m_coreModuleManager->modulesUnknown()) refreshCoreModules();
    else m_coreModuleManager->refresh();
}
void MainUIBackend::onAppLauncherClicked(const QString& n)    { m_uiPluginManager->onAppLauncherClicked(n); }
void MainUIBackend::setWorkspaceApp(const QString& n)         { m_uiPluginManager->setWorkspaceApp(n); }
void MainUIBackend::setOverlayActive(bool active)             { m_overlayActive = active; }

// PackageCoordinator — package_manager IPC and package-lifecycle cascade.
void MainUIBackend::wireIntents()
{
    // Registry rebuilds follow the UI-plugin metadata cache, which
    // PackageCoordinator reads again on refresh(): at start and from Settings.
    // No package event reaches it (none is subscribed since the move to
    // logosd), so a change made outside Basecamp shows at the next refresh.
    // Label and icon are injected as callables so the chooser can never
    // disagree with the sidebar about what an app is called or what it looks
    // like.
    connect(m_uiPluginManager, &UIPluginManager::uiPluginMetadataChanged,
            this, &MainUIBackend::rebuildIntentRegistry);

    // Activation queue drains. appReady is the success edge; the other two are
    // the failure edges. Without the missing-deps one a request sits for the
    // full activation deadline while the user stares at a modal dialog.
    connect(m_uiPluginManager, &UIPluginManager::appReady,
            m_intentBroker, &IntentBroker::onAppReady);
    connect(m_uiPluginManager, &UIPluginManager::pluginLoadFailedNotice,
            this, [this](const QString& name, const QString&) {
                m_intentBroker->onAppUnavailable(name);
            });
    connect(m_uiPluginManager, &UIPluginManager::appBackendStopped,
            this, [this](const QString& name, QWidget* widget) {
                m_intentBroker->onAppUnavailable(name);
                m_confirmations->requesterGone(name);
                emit appStopped(widget, name);
            });
    connect(m_uiPluginManager, &UIPluginManager::missingDepsPopupRequested,
            this, [this](const QString& name, const QVariantList&, const QString&) {
                m_intentBroker->onAppUnavailable(name);
            });

    // The chooser reaches QML through this seam alone, which also tells the
    // broker whether anyone is listening. The broker itself is NOT put into
    // the QML context — that would break the facade contract this class holds.
    m_intentChooser = std::make_unique<ShellIntentChooser>(
        [this](const QString& dispatchId, const QString& intent,
               const QString& requesterName, const QVariantList& providers) {
            const int receivers = this->receivers(
                SIGNAL(intentChooserRequested(QString, QString, QString, QVariantList)));
            if (receivers > 0)
                askForChoice(dispatchId, intent, requesterName, providers);
            return receivers;
        },
        [this](const QString& dispatchId) {
            m_chooserQueue->withdraw(dispatchId);
        });
    m_intentBroker->setChooser(m_intentChooser.get());

    // The install suggestion. No receiver count and no withdraw: the request
    // that prompted this is already answered, so a prompt that fails to mount
    // costs nothing and there is nothing to take back.
    m_intentInstaller = std::make_unique<ShellIntentInstaller>(
        [this](const QString& intent, const QStringList& candidates) {
            QVariantList detailed;
            for (const QString& name : candidates)
                detailed.append(installCandidateDetails(name));
            emit intentInstallOffered(intent, candidates, detailed);
        },
        // The catalog is fetched the first time something needs it, so "no
        // candidate" may only mean "not fetched yet": look again once it is.
        [this](const QString& intent) {
            if (!m_packageCoordinator || m_packageCoordinator->catalogFetched())
                return;
            m_packageCoordinator->whenCatalogLoaded([this, intent]() {
                const QStringList candidates = m_intentRegistry
                    ? m_intentRegistry->installableProvidersFor(intent)
                    : QStringList{};
                if (!candidates.isEmpty())
                    m_intentInstaller->offerInstall(intent, candidates);
            });
        });
    m_intentBroker->setInstaller(m_intentInstaller.get());

    // Catalog-sourced providers follow the apps model, which is what carries
    // packages that are NOT installed. Kept in a table the resolver never
    // consults — see IntentRegistry::setInstallableProviders.
    if (m_appsModel) {
        // ALL FOUR SIGNALS. Catalog rows arrive via beginInsertRows /
        // endInsertRows, not a model reset — connecting only modelReset and
        // dataChanged meant a freshly fetched catalog never reached the
        // registry, so an intent nothing installed could service went straight
        // to `unavailable` even with a package for it sitting in the catalog.
        connect(m_appsModel, &QAbstractItemModel::modelReset,
                this, &MainUIBackend::rebuildInstallableProviders);
        connect(m_appsModel, &QAbstractItemModel::dataChanged,
                this, &MainUIBackend::rebuildInstallableProviders);
        connect(m_appsModel, &QAbstractItemModel::rowsInserted,
                this, &MainUIBackend::rebuildInstallableProviders);
        connect(m_appsModel, &QAbstractItemModel::rowsRemoved,
                this, &MainUIBackend::rebuildInstallableProviders);
        rebuildInstallableProviders();
    }

    // The shell's endpoint. deliverRequest returns the receiver count of the
    // QML-facing signal: zero means nothing in ContentViews.qml is listening,
    // and the broker must turn that into a timeout rather than waiting forever
    // on a handler that does not exist.
    m_shellEndpoint = std::make_unique<ShellIntentEndpoint>(
        [this](const QString& dispatchId, const QString& intent,
               const QVariantMap& params, const QString& requesterName) {
            return deliverShellIntent(dispatchId, intent, params, requesterName);
        });
    // The confirmation lets go of it before the queue shows the next, which
    // it would otherwise refuse as one already open.
    m_shellEndpoint->setOnEnded([this](const QString& dispatchId) {
        if (m_packageCoordinator) m_packageCoordinator->shellIntentEnded(dispatchId);
        m_confirmations->withdrawn(dispatchId);
    });
    m_intentBroker->registerEndpoint(QStringLiteral("main_ui"), m_shellEndpoint.get());

    // How PackageCoordinator answers. A callback rather than the broker itself,
    // so it never has to know one exists.
    if (m_packageCoordinator) {
        m_packageCoordinator->setIntentResponder(
            [this](const QString& requestId, bool ok, const QString& error, const QVariant& data,
                   std::function<void(bool)> heard) {
                // [Fable's (b)] An approved install the shell inspected: the store step first, and
                // its outcome is the answer. A denied one is forgotten and changes nothing.
                const auto route = logos::lcn::routeAnswer(ok, m_storeOrdered.remove(requestId),
                                                           m_storeOrder && m_storeOrder->prepared(requestId));
                if (route == logos::lcn::ConfirmRoute::FailClosed) {
                    // Approved, and no inspected plan to install: fail closed, never a plain approval.
                    qWarning().noquote() << "Approval of" << requestId << "has no inspected plan; answered failed";
                    if (finishesSetup(requestId)) sayNotSetUp(m_settingUp.value(requestId), QStringLiteral("Open it to try again."));
                    answerShellIntent(requestId, false, QVariant(), QStringLiteral("failed"),
                                      [this, requestId, heard](bool taken) {
                                          m_confirmations->answered(requestId, false, QVariant());
                                          if (heard) heard(taken);
                                      });
                    return;
                }
                if (route == logos::lcn::ConfirmRoute::StoreStep) {
                    QPointer<MainUIBackend> self(this);
                    const QString package = m_storeOrder->packageOf(requestId);
                    auto run = [self, requestId, package, heard]() {
                        if (!self || !self->m_storeOrder) return;
                        self->m_storeOrder->runApproved(requestId, [self, requestId, package, heard](
                                                                       const logos::lcn::InstallOutcome& o) {
                            if (!self) return;
                            if (!o.ok)
                                qWarning().noquote() << "Store step for" << requestId << "failed:" << o.message << o.toPerson;
                            // The app that asked hears only that it failed.
                            if (const auto n = self->finishesSetup(requestId) ? logos::lcn::toldWhole(o) : logos::lcn::onlyForThePerson(o))
                                emit self->startupNoticeRequested(n->title, package, n->message);
                            const QVariant result = o.ok
                                ? QVariant(QVariantMap{{QStringLiteral("module"), o.module},
                                                       {QStringLiteral("instance"), o.instance}})
                                : QVariant();
                            self->answerShellIntent(
                                requestId, o.ok, result, o.ok ? QString() : o.message,
                                [self, requestId, package, made = o.ok, result, heard](bool taken) {
                                    if (!self) return;
                                    self->confirmationAnswered(requestId, made && taken, result);
                                    // Fable's F5: made, and nobody heard it: the person is told.
                                    if (const auto n = logos::lcn::madeButNotHeard(package, true, made, taken))
                                        emit self->startupNoticeRequested(n->title, package, n->message);
                                    if (heard) heard(taken);
                                });
                        });
                    };
                    // Fable's F5: one of intents_module's requests is carried out only if it is still
                    // pending right before the store step; a failed listing counts as not.
                    if (m_intentsHost && m_intentsHost->ownsShellDelivery(requestId)) {
                        m_intentsHost->stillPending(requestId, [self, requestId, package, run,
                                                                heard](logos::lcn::PendingCheck check) {
                            if (!self) return;
                            const auto route = logos::lcn::routePending(check);
                            if (route == logos::lcn::PendingRoute::Run) {
                                run();
                                return;
                            }
                            if (self->m_storeOrder) self->m_storeOrder->forget(requestId);
                            if (route == logos::lcn::PendingRoute::Ended) {
                                // Its delivery ended (noteListed), and the queue moved on with it.
                                qWarning().noquote() << "Store step for" << requestId
                                                     << "not run: the request is no longer pending";
                                const auto n = logos::lcn::withdrawnBeforeChange(package, true);
                                emit self->startupNoticeRequested(n.title, package, n.message);
                                if (heard) heard(false);
                                return;
                            }
                            // A1 on 8d64782: the list could not be read, so the request may still be
                            // pending. It is answered failed, and the queue is told, as when no plan is held.
                            qWarning().noquote() << "Store step for" << requestId
                                                 << "not run: the pending list could not be read; answered failed";
                            const auto n = logos::lcn::uncheckedBeforeChange(package, true);
                            emit self->startupNoticeRequested(n.title, package, n.message);
                            self->answerShellIntent(requestId, false, QVariant(), QStringLiteral("failed"),
                                                    [self, requestId, heard](bool taken) {
                                                        if (!self) return;
                                                        self->m_confirmations->answered(requestId, false, QVariant());
                                                        if (heard) heard(taken);
                                                    });
                        });
                        return;
                    }
                    run();
                    return;
                }
                if (m_storeOrder) m_storeOrder->forget(requestId);
                answerShellIntent(requestId, ok, data, error,
                                  [this, requestId, ok, data, heard = std::move(heard)](bool taken) {
                                      confirmationAnswered(requestId, ok && taken, data);
                                      if (heard) heard(taken);
                                  });
            });
    }

    // Fable's F5: one of intents_module's requests is carried out only if it is still pending right
    // before the change; a failed listing counts as not. Anything else goes on.
    if (m_packageCoordinator) {
        m_packageCoordinator->setBeforeChange(
            [this](const QString& requestId, std::function<void(logos::lcn::PendingCheck)> go) {
                if (m_intentsHost && m_intentsHost->ownsShellDelivery(requestId))
                    m_intentsHost->stillPending(requestId, go);
                else
                    go(logos::lcn::PendingCheck::Listed);
            });
        connect(m_packageCoordinator, &PackageCoordinator::changeNotice, this, &MainUIBackend::startupNoticeRequested);
        // Fable's F7: the sheet shows who signed what was inspected.
        m_packageCoordinator->setInspectedSigner([this](const QString& requestId) {
            return m_storeOrder ? m_storeOrder->signerOf(requestId) : QByteArray();
        });
    }

    // The shell's own provided capabilities, its `uses`, and the requester
    // restrictions on the destructive ones. main_ui is the only module allowed
    // a "basecamp.*" name; IntentRegistry refuses that namespace, and the
    // platform's "logos.*", from any disk record.
    //
    // In ShellIntents rather than inline so shell_intents_test.cpp can assert
    // against this exact registration — this file cannot be linked into the
    // unit-test harness, and the shell's capability list is the last thing that
    // should be covered only by reading.
    ShellIntents::registerWith(
        m_intentRegistry,
        QStringLiteral("main_ui"),
        QStringLiteral("Logos"),
        QStringLiteral("qrc:/qt/qml/Basecamp/Icons/assets/settings.svg"));

    // The synthetic requester a clicked URL submits under. Registered as a
    // REQUESTER ONLY — never through registerShellProvider — because the broker
    // skips the chooser when the shell is either party, and a URL inheriting
    // that would dispatch with no consent at all.
    //
    // Its `uses` is derived on every rebuild from these plus every app that
    // opted in with `"web": true`, so the broker's ordinary `declaresUse` gate
    // is what enforces web reachability. No link-shaped special case exists
    // anywhere inside the broker.
    m_intentRegistry->registerLinkRequester(
        LinkRequestCoordinator::requesterName(), ShellIntents::kWebReachableIntents);

    m_linkRequests = new LinkRequestCoordinator(m_intentBroker, m_intentRegistry, this);
    reemit(m_linkRequests, &LinkRequestCoordinator::linkFailed,
           this, &MainUIBackend::linkFailed);
    if (m_hostProfile.packageCatalog && m_packageCoordinator) {
        m_linkRequests->setCatalogGate([this](std::function<void()> then) {
            m_packageCoordinator->whenCatalogLoaded(std::move(then));
        });
    }
    // Under Logos Core a link never goes to intents_module: `invoke_intent` cannot mark a link, so it
    // would be the shell's own request (Fable's F1). Links reach only the shell's own web-reachable
    // intents, here, with or without intents_module; an app's intent is refused. Once intents_module's
    // contract carries `from_link` (G1039, with its K1), setLinkSender(m_intentsHost) sends those by
    // IntentsModuleHost::linkRequest, the one function that sends a link (K3). Not before: a module
    // without the field could take a link as the shell's own request.
    if (m_coreModuleManager && m_coreModuleManager->lcnRuntime()) m_linkRequests->setShellIntentsOnly(true);

    rebuildIntentRegistry();
    m_intentRegistryBootstrapped = true;
}

int MainUIBackend::deliverShellIntent(const QString& dispatchId, const QString& intent,
                                      const QVariantMap& params, const QString& requesterName)
{
    // Package confirmations are serviced in C++, NOT through the QML
    // relay below: PackageCoordinator owns the cascade-unload that must
    // finish before the requester is told it may delete anything, the
    // dependent caches the dialog is drawn from, and the pending
    // dispatch id that binds an answer to the dialog it came from.
    //
    // They also could not use the relay's receiver count: that counts
    // ContentViews' connections, and these dialogs live in the separate
    // OverlayDialogs widget.
    // Also serviced in C++ rather than the QML relay: it takes a
    // parameter, has to decide whether the named app is installed, and
    // must answer on a timing floor. A `case` in ContentViews' switch
    // could do none of that.
    if (intent == kAppLaunchIntent)
        return beginAppLaunch(dispatchId, params, requesterName);

#ifndef LOGOS_BASECAMP_SHELL_MODULE
    // C++-owned sensitive passphrase entry ([BC-C10]): never pass secrets through QML!
    // [G1285] Removed from B1 `basecamp_shell`; all backend secret prompts flow through
    // `logos-ui-contracts`'s `consent_prompt` interface contract (`O4`).
    if (intent == QLatin1String("basecamp.sensitive.prompt")
        || intent == QLatin1String("promptSensitive")) {
        // [G327]: Mode T2-Remote unconditionally refuses `_sensitive` operations fail-closed.
        if (isRemoteReadOnly()) {
            const QString targetMethod = params.value(QStringLiteral("targetMethod")).toString();
            const QString errMsg = QStringLiteral(
                "Sensitive operation '%1' refused in Mode T2-Remote [G327]").arg(targetMethod);
            QTimer::singleShot(0, this, [this, dispatchId, errMsg]() {
                respondToShellIntent(dispatchId, false, QVariant(), errMsg);
            });
            return 1;
        }
        auto* surface = m_uiPluginManager ? m_uiPluginManager->surfaceFor(requesterName) : nullptr;
        auto session = surface ? surface->routeSession() : nullptr;
        if (!session) {
            QTimer::singleShot(0, this, [this, dispatchId]() {
                respondToShellIntent(dispatchId, false, QVariant(),
                                     QStringLiteral("No backend route session for requester"));
            });
            return 1;
        }
        logos::lcn::SensitivePrompt::Request req;
        req.title = params.value(QStringLiteral("title"), QStringLiteral("Authentication Required")).toString();
        req.prompt = params.value(QStringLiteral("prompt"), QStringLiteral("Enter passphrase:")).toString();
        req.fieldName = params.value(QStringLiteral("fieldName"), QStringLiteral("password")).toString();
        req.targetMethod = params.value(QStringLiteral("targetMethod")).toString();
        req.extraFields = params.value(QStringLiteral("extraFields")).toMap();
        QPointer<MainUIBackend> self(this);
        logos::lcn::SensitivePrompt::promptAndSubmit(
            QApplication::activeWindow(), session, req,
            [self, dispatchId](bool ok, const QString& err) {
                if (self) {
                    self->respondToShellIntent(
                        dispatchId,
                        ok,
                        QVariantMap{
                            {QStringLiteral("submitted"), ok},
                            {QStringLiteral("unlocked"), ok},
                        },
                        err);
                }
            });
        return 1;
    }
#endif

    // One approved change at a time, whichever app asks (ConfirmationQueue).
    if (kPackageConfirmIntents.contains(intent)) {
        if (!m_packageCoordinator) return 0;
        // Adding an offline catalogue stops the Package Manager twice, and changes what it offers.
        if (m_offlineCatalogue && m_offlineCatalogue->busy()) {
            QTimer::singleShot(0, this, [this, dispatchId]() {
                respondToShellIntent(dispatchId, false, QVariant(), OfflineCatalogueController::busyText());
            });
            return 1;
        }
        // Before the package is looked at, which takes a while.
        if (const QString why = turnedAway(requesterName); !why.isEmpty()) {
            QTimer::singleShot(0, this, [this, dispatchId, why]() { respondToShellIntent(dispatchId, false, QVariant(), why); });
            return 1;
        }
        // [Fable's (b)] From intents_module the shell makes the change itself, so the sheet is
        // shown for what the Package Manager says the package is now, and only that is installed.
        if (m_storeOrder && m_intentsHost && m_intentsHost->ownsShellDelivery(dispatchId)) {
            // The owner's "7 yes": no version change until Logos Core keeps an app's data across
            // one. Never update_package.
            if (const auto refusal = logos::lcn::confirmationRefusal(
                    intent, params.value(QStringLiteral("package_name"), params.value(QStringLiteral("name"))).toString(),
                    /*versionChangesOffered=*/false)) {
                QTimer::singleShot(0, this, [this, dispatchId, reason = *refusal]() {
                    respondToShellIntent(dispatchId, false, QVariant(), reason);
                });
                return 1;
            }
            if (intent == QLatin1String("basecamp.confirm_install")) {
                // The source the module checked, passed on as it is; the sheet shows where from.
                std::optional<logos::lcn::PackageSource> source;
                if (params.contains(QStringLiteral("source"))) {
                    source = logos::lcn::sourceFromJson(
                        QJsonObject::fromVariantMap(params.value(QStringLiteral("source")).toMap()));
                    if (!source) {
                        QTimer::singleShot(0, this, [this, dispatchId]() {
                            respondToShellIntent(dispatchId, false, QVariant(), QStringLiteral("bad_request"));
                        });
                        return 1;
                    }
                }
                QVariantMap shown = params;
                shown.remove(QStringLiteral("source"));
                if (source) {
                    // The owner's "5 yes": an address source shows its host; a URL its provider
                    // would refuse is refused here.
                    auto* lcnRt = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
                    const auto label = logos::lcn::sourceLabel(
                        *source, lcnRt ? lcnRt->storageBindingKind(source->storage) : logos::lcn::BindingKind::Unknown);
                    if (!label) {
                        QTimer::singleShot(0, this, [this, dispatchId]() {
                            respondToShellIntent(dispatchId, false, QVariant(), QStringLiteral("bad_request"));
                        });
                        return 1;
                    }
                    shown.insert(QStringLiteral("sourceLabel"), *label);
                }
                // Under (b) the approval is what installs: the sheet names who asked, App Manager
                // included (Fable's condition 3).
                shown.insert(QStringLiteral("namesRequester"), true);
                QPointer<MainUIBackend> self(this);
                m_storeOrder->prepare(
                    dispatchId, params.value(QStringLiteral("name")).toString(),
                    params.value(QStringLiteral("version")).toString(), source,
                    [self, dispatchId, intent, shown, requesterName](bool ok, const QString& error) {
                        if (!self) return;
                        if (!ok) {
                            self->respondToShellIntent(dispatchId, false, QVariant(), error);
                            return;
                        }
                        // The sheet is up for an inspected plan: its approval is the store step.
                        // Looked at again: the window may be hidden since, and several of the app's may have been on their way.
                        if (const QString why = self->turnedAway(requesterName); !why.isEmpty()) {
                            self->m_storeOrder->forget(dispatchId);
                            self->respondToShellIntent(dispatchId, false, QVariant(), why);
                            return;
                        }
                        self->m_storeOrdered.insert(dispatchId);
                        self->m_confirmations->submit({dispatchId, intent, shown, requesterName});
                    });
                return 1;
            }
        }
        m_confirmations->submit({dispatchId, intent, params, requesterName});
        return 1;
    }
    const int receivers =
        this->receivers(SIGNAL(shellIntentRequested(QString, QString, QVariantMap, QString)));
    if (receivers > 0)
        emit shellIntentRequested(dispatchId, intent, params, requesterName);
    return receivers;
}

// Once, as the window is built, so that no connection doubles. The claim may come later, and again
// after each restart of the module: the host then sends what it was told here.
void MainUIBackend::wireIntentsModule()
{
#ifdef ENABLE_QML_INSPECTOR
    m_intentsHost->setAcceptSynthesizedInput(true);
#endif
    m_intentsHost->declareShell(ShellIntents::moduleDeclaration(
        QStringLiteral("main_ui"),
        QStringLiteral("Logos"),
        QStringLiteral("qrc:/qt/qml/Basecamp/Icons/assets/settings.svg"),
        LinkRequestCoordinator::requesterName()));
    m_intentsHost->setPresenter(m_intentPresenter);
    m_intentsHost->setShellProvider([this](const QString& id, const QString& intent,
                                           const QVariantMap& params, const QString& requester) {
        return deliverShellIntent(id, intent, params, requester);
    });
    // A core module the person chose starts as the Module Inspector would
    // start it; an app's backend starts with its app, in the host.
    m_intentsHost->setAppOfModule([this](const QString& module) {
        return m_uiPluginManager->appOfBackend(module);
    });
    // Its package: an app's backend ships in its app's.
    m_intentsHost->setRequesterBundled([this](const QString& module) {
        const QString app = m_uiPluginManager->appOfBackend(module);
        return m_packageCoordinator
            && m_packageCoordinator->requesterIsBundled(app.isEmpty() ? module : app);
    });
    // Basecamp's own requests go to the default app for them with no chooser:
    // its Install to App Manager, its Details to Package Manager.
    m_intentsHost->setDefaultProvider([](const QString& intent) {
        return logos::defaultapps::defaultProviderFor(intent);
    });
    m_intentsHost->setProviderStarter([this](const QString& provider, std::function<void()> done) {
        if (!m_coreModuleManager->knownModules().contains(provider)
            || m_coreModuleManager->loadedModules().contains(provider)) {
            done();
            return;
        }
        m_coreModuleManager->loadModuleInBackground(provider, [done](bool) { done(); });
    });
    m_uiPluginManager->setIntentsModuleHost(m_intentsHost);

    // [Fable's (b)] The store step for its confirmations, on the node's own calls (lcn_call for the
    // Package Manager's writes, logosctl.sock for the pin and the create).
    if (auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr) {
        m_storeOrder = std::make_shared<logos::lcn::StoreOrderRunner>(
            this,
            [lcn](const QString& package, const QString& version,
                  const std::optional<logos::lcn::PackageSource>& source, QString* err) {
                auto seen = lcn->inspectPackage(package, version, source, err);
                if (seen) seen->kept = lcn->keptFor(package, version, *seen);
                return seen;
            },
            [lcn](const logos::lcn::InstallPlan& plan, const std::function<void(logos::lcn::InstallStep)>& step) {
                return lcn->runApprovedInstall(plan, step);
            });
        m_storeOrder->setStepObserver([](const QString& id, const QString& package, logos::lcn::InstallStep s) {
            static const char* const names[] = {"installing", "comparing", "pinning", "creating"};
            qInfo().noquote() << "Store step for" << id << ":" << package << names[static_cast<int>(s)];
        });
    }

    // intents_module's work reaches the shell on its events (IntentsEventFeed): the pending list
    // once now (what was asked before anyone listened), on every intent_requested_event and
    // intent_resolved_event, and after basecamp_shell's connection is made again; a slow timer only
    // as the fallback.
    {
        auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
        // Only a node with a `ui_views` section has that connection. basecamp_shell itself hears the
        // events on its own route; asking for the connection there would hold this thread for 10 s.
        logos::lcn::ShellClient* shell = lcn && lcn->uiViews()->present ? lcn->shellClient() : nullptr;
        IntentsEventFeed::Subscribe subscribe;
        IntentsEventFeed::Unsubscribe unsubscribe;
        IntentsEventFeed::Generation generation;
        if (shell) {
            subscribe = [shell](const QString& event, std::function<void()> onEvent) -> std::uint64_t {
                QString err;
                const std::uint64_t id = shell->subscribe(
                    QLatin1String(logos::lcn::kShellTargetIntents), event,
                    [onEvent](std::span<const std::uint8_t>) { onEvent(); }, &err);
                if (id == 0) qWarning().noquote() << "intents_module:" << err;
                return id;
            };
            unsubscribe = [shell](std::uint64_t id) { shell->unsubscribe(id); };
            generation = [shell]() { return shell->connectionGeneration(); };
        }
        auto* feed = new IntentsEventFeed(m_intentsHost, std::move(subscribe), std::move(unsubscribe),
                                          std::move(generation));
        QMetaObject::invokeMethod(feed, [feed]() { feed->start(); }, Qt::QueuedConnection);
    }

    connect(m_intentsHost, &IntentsModuleHost::chooserRequested, this,
            [this](const QString& id, const QString& intent, const QString& requester,
                   const QVariantList& providers) {
                askForChoice(id, intent, requester, providers);
            });
    connect(m_intentsHost, &IntentsModuleHost::chooserDismissed,
            m_chooserQueue, &IntentChooserQueue::withdraw);
    connect(m_intentsHost, &IntentsModuleHost::shellDeliveryEnded, this,
            [this](const QString& id) {
                if (m_storeOrder) m_storeOrder->forget(id);
                m_storeOrdered.remove(id);
                if (m_packageCoordinator) m_packageCoordinator->shellIntentEnded(id);
                m_confirmations->withdrawn(id);
            });
    // Someone else may hold it now: it does not keep running.
    connect(m_intentsHost, &IntentsModuleHost::presenterRoleLost, this, [this]() {
        qWarning() << "intents_module could not be claimed again; unloading it";
        m_coreModuleManager->unloadModuleInBackground(QStringLiteral("intents_module"), [](const QString& why) {
            if (!why.isEmpty()) qWarning().noquote() << "intents_module is not unloaded:" << why;
        });
    });
    connect(m_intentsHost, &IntentsModuleHost::installOffered, this,
            [this](const QString& intent) {
                // Basecamp's own requests fall back to the App Manager instead.
                if (ShellIntents::kShellUses.contains(intent)) return;
                const QStringList candidates = m_intentRegistry
                    ? m_intentRegistry->installableProvidersFor(intent) : QStringList{};
                if (candidates.isEmpty()) m_intentInstaller->nothingInstallable(intent);
                else m_intentInstaller->offerInstall(intent, candidates);
            });
    connect(m_uiPluginManager, &UIPluginManager::pluginLoadFailedNotice, this,
            [this](const QString& name, const QString&) { m_intentsHost->appLoadFailed(name); });
    connect(m_uiPluginManager, &UIPluginManager::missingDepsPopupRequested, this,
            [this](const QString& name, const QVariantList&, const QString&) {
                m_intentsHost->appLoadFailed(name);
            });
    connect(m_uiPluginManager, &UIPluginManager::appReady,
            m_intentsHost, &IntentsModuleHost::appReady);
    connect(m_uiPluginManager, &UIPluginManager::appBackendStopped, this,
            [this](const QString& name, QWidget*) { m_intentsHost->unregisterBackend(name); });
    connect(m_coreModuleManager, &CoreModuleManager::coreModulesChanged,
            this, &MainUIBackend::pushInstalledToIntentsModule);
    connect(m_coreModuleManager, &CoreModuleManager::coreModulesChanged,
            this, &MainUIBackend::keepIntentsModuleRunning);
}

void MainUIBackend::keepIntentsModuleRunning()
{
    if (m_coreModuleManager->modulesUnknown()) return;   // not known to run is not stopped
    if (!m_intentsHost->takeReload(m_coreModuleManager->moduleRuns(QStringLiteral("intents_module")))) return;
    qWarning() << "intents_module stopped; loading it again";
    QPointer<IntentsModuleHost> host(m_intentsHost);
    m_coreModuleManager->loadModuleInBackground(QStringLiteral("intents_module"), [host](bool loaded) {
        if (host) host->reloadFinished(loaded);
    });
}

// Apps and core modules alike. An app asks and answers through its backend,
// which goes in with the app's name and icon; the app itself is only a name there.
void MainUIBackend::pushInstalledToIntentsModule()
{
    if (!m_intentsHost || !m_uiPluginManager || !m_coreModuleManager) return;
    if (!m_intentsHost->takesInstalled()) return;
    const QMap<QString, QVariantMap> plugins = m_uiPluginManager->uiPluginMetadataSnapshot();
    const QStringList known = m_coreModuleManager->knownModules();
    QJsonArray installed;
    for (auto it = plugins.cbegin(); it != plugins.cend(); ++it) {
        const QString installDir = it.value().value(QStringLiteral("installDir")).toString();
        const QString displayName = displayNameFor(it.key());
        const QString icon = m_uiPluginManager->pluginIconUrl(it.key());
        installed.append(QJsonObject{
            {QStringLiteral("name"), it.key()},
            {QStringLiteral("installDir"), installDir},
            {QStringLiteral("displayName"), displayName},
            {QStringLiteral("iconSource"), icon}});
        // From the metadata.json its app ships for it, under its name, whether
        // or not it ran yet: the core knows it only once the app first opens.
        // Not when an installed module has the name: that one runs instead
        // (PluginLoader refuses the app's), and is only itself.
        const QString backend = m_uiPluginManager->backendOfApp(it.key());
        if (backend.isEmpty() || (known.contains(backend) && !m_uiPluginManager->isAppBackend(backend)))
            continue;
        installed.append(QJsonObject{
            {QStringLiteral("name"), backend},
            {QStringLiteral("installDir"), QDir(installDir).filePath(backend)},
            {QStringLiteral("displayName"), displayName},
            {QStringLiteral("iconSource"), icon}});
    }
    if (m_core) {
        for (const QJsonValue& v : QJsonDocument::fromJson(m_coreModuleManager->modulesInfoJson().toUtf8()).array()) {
            const QJsonObject module = v.toObject();
            const QString name = module.value(QStringLiteral("name")).toString();
            if (name.isEmpty() || plugins.contains(name) || m_uiPluginManager->isAppBackend(name)) continue;
            const QFileInfo path(module.value(QStringLiteral("path")).toString());
            installed.append(QJsonObject{
                {QStringLiteral("name"), name},
                {QStringLiteral("installDir"), path.isDir() ? path.absoluteFilePath() : path.absolutePath()},
                {QStringLiteral("displayName"), displayNameFor(name)}});
        }
    }
    m_intentsHost->setInstalled(installed);
}

void MainUIBackend::rebuildIntentRegistry()
{
    if (!m_intentRegistry || !m_uiPluginManager) return;
    pushInstalledToIntentsModule();
    m_intentRegistry->rebuild(
        m_uiPluginManager->uiPluginMetadataSnapshot(),
        [this](const QString& name) { return displayNameFor(name); },
        [this](const QString& name) {
            return m_uiPluginManager->pluginIconUrl(name);
        });

    // Surface what was skipped or refused. Without this a malformed `uses`
    // block is invisible: the app's request comes back `not_declared` and the
    // only clue is on the requester's side, which cannot see why.
    const QStringList problems = m_intentRegistry->diagnostics();
    for (const QString& problem : problems)
        qWarning().noquote() << "IntentRegistry:" << problem;

    // THE COLD-START GATE, and it must skip the bootstrap call above.
    //
    // A URL that launched the app has been sitting in the inbox since main().
    // Replaying it needs the registry to know what is INSTALLED, which the
    // constructor-time rebuild does not — its snapshot is empty because the
    // plugin scan has not run. Opening the gate there made shell intents work
    // (they are registered in code) while `basecamp://app/<name>` silently did
    // nothing: the name was absent from an empty snapshot, so it fell through
    // to the install branch and there was nothing to install it with either.
    //
    // uiPluginMetadataChanged is emitted unconditionally once the scan
    // completes — including with nothing installed, which is still a truthful
    // "here is what is on disk" — so this cannot strand a link on a clean
    // machine. The coordinator's park deadline remains the backstop.
    // A scan without the Package Manager's answer is not that: the link waits for the answer.
    if (m_intentRegistryBootstrapped && m_linkRequests && !m_packageCoordinator->installedUnknown())
        m_linkRequests->onRegistryReady();
}

void MainUIBackend::rebuildInstallableProviders()
{
    if (!m_intentRegistry || !m_appsModel) return;

    QMap<QString, QStringList> byModule;
    QMap<QString, QStringList> webByModule;
    for (int row = 0; row < m_appsModel->rowCount(); ++row) {
        const QModelIndex idx = m_appsModel->index(row, 0);

        // Installed packages are answered by the real registry. Offering to
        // install something already present would be nonsense.
        if (idx.data(AppsModelRoles::IsInstalledRole).toBool())
            continue;

        const QStringList provides =
            idx.data(AppsModelRoles::ProvidesRole).toStringList();
        if (provides.isEmpty())
            continue;

        const QString name = idx.data(AppsModelRoles::NameRole).toString();
        byModule.insert(name, provides);
        const QStringList web = idx.data(AppsModelRoles::WebProvidesRole).toStringList();
        if (!web.isEmpty()) webByModule.insert(name, web);
    }
    // Runs on every apps-model change, download progress included; only a
    // changed list does anything.
    if (!m_intentRegistry->setInstallableProviders(byModule, webByModule))
        return;
    // An empty list is what made an install offer never appear, so say so.
    qCDebug(lcBasecampIntents).noquote()
        << "installable providers ="
        << (byModule.isEmpty() ? QStringLiteral("(none)")
                               : QStringList(byModule.keys()).join(QStringLiteral(", ")));
}

// ── Intent surface for QML — all delegating one-liners ──────────────────────

bool MainUIBackend::respondToShellIntent(const QString& requestId, bool ok,
                                         const QVariant& data, const QString& error)
{
    return answerShellIntent(requestId, ok, data, error, {});
}

void MainUIBackend::confirmationAnswered(const QString& requestId, bool approved, const QVariant& data)
{
    m_confirmations->answered(requestId, approved, data);
    // Under Logos Core the shell made the change before it answered, so the next is not held for it.
    if (m_storeOrder) m_confirmations->changeEnded(requestId);
}

bool MainUIBackend::answerShellIntent(const QString& requestId, bool ok, const QVariant& data,
                                      const QString& error, std::function<void(bool)> heard)
{
    // `data` is an untyped QVariant, so QML hands over the QJSValue wrapper
    // untouched — and a QJSValue is engine-bound, hence non-canonical, so the
    // broker would drop the response and mint `failed` at a caller that did
    // nothing wrong. LogosQmlBridge::respond flattens for the same reason on
    // the app path; this is the shell's copy of that boundary.
    const QVariant flat = data.userType() == qMetaTypeId<QJSValue>()
                        ? data.value<QJSValue>().toVariant()
                        : data;

    // The node's failure text (the Package Manager's, lcn_call's, logosd's) never takes a local
    // path to the requester (Fable's smaller point on 70b4d0a).
    const QString shown = logos::lcn::withoutPaths(error);
    if (const QString app = m_settingUp.take(requestId); !app.isEmpty()) {   // why not was said where it happened
        if (heard) heard(true);
        if (ok) m_packageCoordinator->whenInstalledRead([this, app]() { launchApp(app); });
        return true;
    }
    if (m_intentsHost && m_intentsHost->ownsShellDelivery(requestId))
        return m_intentsHost->respondShell(requestId, ok, flat, shown, std::move(heard));
    // The apps' own broker has codes alone.
    const QString code = shown == QLatin1String(logos::lcn::kWindowClosed) ? logos::intent::errUnavailable() : shown;
    const bool taken = m_intentBroker && m_shellEndpoint
        && m_intentBroker->submitResponse(m_shellEndpoint.get(), requestId, ok, flat, code);
    if (heard) heard(taken);
    return taken;
}

void MainUIBackend::resolveIntentChooser(const QString& dispatchId,
                                         const QString& providerName)
{
    if (m_intentsHost && m_intentsHost->ownsChoice(dispatchId))
        m_intentsHost->choose(dispatchId, providerName);
    else if (m_intentBroker)
        m_intentBroker->resolveChooser(dispatchId, providerName);
}

void MainUIBackend::cancelIntentChooser(const QString& dispatchId)
{
    if (m_intentsHost && m_intentsHost->ownsChoice(dispatchId))
        m_intentsHost->cancelChoice(dispatchId);
    else if (m_intentBroker)
        m_intentBroker->cancelChooser(dispatchId);
}

void MainUIBackend::refuseIntentChooser(const QString& dispatchId, const QString& error)
{
    if (m_intentsHost && m_intentsHost->ownsChoice(dispatchId))
        m_intentsHost->cancelChoice(dispatchId, error);
    else if (m_intentBroker)
        m_intentBroker->refuseChooser(dispatchId, error == QLatin1String(logos::lcn::kWindowClosed)
                                                      ? logos::intent::errUnavailable() : error);
}

void MainUIBackend::refuseConfirmation(const QString& requestId, const QString& error)
{
    m_packageCoordinator->refuseConfirmation(requestId, error);
}

// What waits is bounded as the secrets are: one for each asker, and SheetGate::kMostWaiting in all. intents_module ends each after
// 30 minutes.
QString MainUIBackend::turnedAway(const QString& asker) const
{
    if (!m_sheets || m_sheets->mayOpen()) return {};
    if (!m_sheets->canTell()) return QLatin1String(logos::lcn::kWindowClosed);
    const int waiting = m_confirmations->waiting() + (m_confirmations->onScreen().isEmpty() ? 0 : 1)
        + m_chooserQueue->waiting() + (m_chooserQueue->onScreen().isEmpty() ? 0 : 1);
    if (m_confirmations->holds(asker) || m_chooserQueue->holds(asker) || waiting >= logos::dialogs::SheetGate::kMostWaiting)
        return QStringLiteral("busy");
    return {};
}

void MainUIBackend::askForChoice(const QString& id, const QString& intent, const QString& requester, const QVariantList& providers)
{
    if (const QString why = turnedAway(requester); !why.isEmpty()) {
        QTimer::singleShot(0, this, [this, id, why]() { refuseIntentChooser(id, why); });
        return;
    }
    m_chooserQueue->request({id, intent, requester, providers});
}

QString MainUIBackend::repositoryUrlFor(const QString& packageName) const
{
    if (!m_appsModel) return QString();
    for (int row = 0; row < m_appsModel->rowCount(); ++row) {
        const QModelIndex idx = m_appsModel->index(row, 0);
        if (idx.data(AppsModelRoles::NameRole).toString() == packageName)
            return idx.data(AppsModelRoles::RepositoryUrlRole).toString();
    }
    return QString();   // installed but not in any catalog we know
}

// Carry WHERE a candidate comes from. A package suggested by a repo the user
// added for something unrelated deserves to be recognised as such before it is
// installed. Shared by the install offer and the chooser's not-installed
// section, so the same package cannot be described two ways.
QVariantMap MainUIBackend::installCandidateDetails(const QString& name) const
{
    const QString repoUrl = repositoryUrlFor(name);
    const QVariantMap src = m_packageCoordinator
        ? m_packageCoordinator->repositorySource(repoUrl)
        : QVariantMap{};
    return QVariantMap{
        {QStringLiteral("moduleName"), name},
        {QStringLiteral("displayName"), displayNameFor(name)},
        {QStringLiteral("repositoryUrl"), repoUrl},
        {QStringLiteral("repositoryLabel"), src.value(QStringLiteral("label"))},
        {QStringLiteral("repositoryLink"),  src.value(QStringLiteral("link"))},
    };
}

// Catalog packages that could service `intent` and are NOT installed — the
// registry drops any entry already on disk, so this never overlaps the
// chooser's real providers.
QVariantList MainUIBackend::installableProvidersFor(const QString& intent) const
{
    if (!m_intentRegistry) return {};
    QVariantList out;
    for (const QString& name : m_intentRegistry->installableProvidersFor(intent))
        out.append(installCandidateDetails(name));
    return out;
}

// Raise the install offer for ONE package, for a user who picked it out of the
// chooser's not-installed section. The request it came from has already been
// answered `cancelled` by the dialog — installing resumes nothing, exactly as
// on the nothing-installed path.
void MainUIBackend::offerInstallFor(const QString& intent, const QString& moduleName)
{
    if (intent.isEmpty() || moduleName.isEmpty()) return;
    emit intentInstallOffered(intent, QStringList{moduleName},
                              QVariantList{installCandidateDetails(moduleName)});
}

QVariantMap MainUIBackend::providerDetailsFor(const QString& packageName) const
{
    QVariantMap out;
    out.insert(QStringLiteral("moduleName"), packageName);
    out.insert(QStringLiteral("displayName"), displayNameFor(packageName));

    // Basecamp's own requests and links come from no package.
    const bool aPackage = packageName != QLatin1String("main_ui")
                          && packageName != LinkRequestCoordinator::requesterName();
    if (m_packageCoordinator && aPackage) {
        out.insert(QStringLiteral("trust"), m_packageCoordinator->installedTrust(packageName));
        out.insert(QStringLiteral("installType"),
                   m_packageCoordinator->installType(packageName));
    }

    for (int row = 0; m_appsModel && row < m_appsModel->rowCount(); ++row) {
        const QModelIndex idx = m_appsModel->index(row, 0);
        if (idx.data(AppsModelRoles::NameRole).toString() != packageName)
            continue;

        out.insert(QStringLiteral("version"),
                   idx.data(AppsModelRoles::InstalledVersionRole).toString());
        out.insert(QStringLiteral("repositoryUrl"),
                   idx.data(AppsModelRoles::RepositoryUrlRole).toString());
        out.insert(QStringLiteral("description"),
                   idx.data(AppsModelRoles::DescriptionRole).toString());
        break;
    }

    if (m_packageCoordinator) {
        const QVariantMap src = m_packageCoordinator->repositorySource(
            out.value(QStringLiteral("repositoryUrl")).toString());
        out.insert(QStringLiteral("repositoryLabel"), src.value(QStringLiteral("label")));
        out.insert(QStringLiteral("repositoryLink"),  src.value(QStringLiteral("link")));
    }
    return out;
}

void MainUIBackend::showPackageDetails(const QString& packageName)
{
    if (packageName.isEmpty()) return;

    // Ask whoever provides `packages.show` — in practice the Package Manager,
    // which renders it in its own details panel.
    //
    // An intent rather than a direct call into package_manager_ui on purpose.
    // basecamp used to carry exactly one hardcoded edge into that app — a .rep
    // SIGNAL, a replica connect, two forwarding C++ signals and a QML handler,
    // all to reach one settings screen — and it has since been deleted in
    // favour of the generic path. Adding a second would be walking backwards.
    // This also means the shell dogfoods the mechanism it asks apps to use.
    QPointer<MainUIBackend> self(this);
    askInstallerApp(QStringLiteral("packages.show"), {{QStringLiteral("name"), packageName}},
                    [self, packageName]() {
        if (self) self->showPackageDetailsFallback(packageName);
    });
}

void MainUIBackend::requestAppInstall(const QString& appName, const QString& repositoryUrl)
{
    if (appName.isEmpty()) return;
    QVariantMap params{{QStringLiteral("name"), appName}};
    // Two repositories can list it: the one its tile came from.
    if (!repositoryUrl.isEmpty()) params.insert(QStringLiteral("repositoryUrl"), repositoryUrl);
    QPointer<MainUIBackend> self(this);
    askInstallerApp(QStringLiteral("apps.install"), params, [self]() {
        if (self) self->setCurrentActiveSectionIndex(ShellSection::AppManager);
    });
}

void MainUIBackend::requestPackageInstall(const QString& packageName, const QString& repositoryUrl)
{
    if (packageName.isEmpty()) return;
    QVariantMap params{{QStringLiteral("name"), packageName}};
    if (!repositoryUrl.isEmpty()) params.insert(QStringLiteral("repositoryUrl"), repositoryUrl);
    QPointer<MainUIBackend> self(this);
    askInstallerApp(QStringLiteral("packages.install"), params, [self]() {
        if (self) self->setCurrentActiveSectionIndex(ShellSection::PackageManager);
    });
}

void MainUIBackend::searchApps(const QString& query)
{
    setCurrentActiveSectionIndex(ShellSection::AppManager);
    if (query.isEmpty()) return;
    // Its section is in front already; the query reaches App Manager only
    // through intents_module.
    askInstallerApp(QStringLiteral("apps.search"), {{QStringLiteral("query"), query}}, []() {});
}

void MainUIBackend::askInstallerApp(const QString& intent, const QVariantMap& params,
                                    std::function<void()> orElse)
{
    const QString subject =
        params.value(QStringLiteral("name"), params.value(QStringLiteral("query"))).toString();
    const auto fallBack = [intent, subject, orElse]() {
        qWarning().noquote() << QStringLiteral("intents_module did not take %1 for %2; showing its section")
                                    .arg(intent, subject);
        orElse();
    };
    if (!m_intentsHost) {
        fallBack();
        return;
    }
    // Refused, nothing it knows provides it, or it is gone; a cancel is the
    // person's answer.
    m_intentsHost->shellRequest(
        intent, params,
        [fallBack](const QVariantMap& result) {
            const QString error = result.value(QStringLiteral("error")).toString();
            if (error == QLatin1String("unavailable") || error == QLatin1String("failed")) fallBack();
        });
}

void MainUIBackend::intentChooserClosed(const QString& dispatchId)
{
    m_chooserQueue->closed(dispatchId);
}

void MainUIBackend::noticeBuiltInCopy(const QString& name, const QString& from, const QString& to,
                                      bool stopped)
{
    if (to.isEmpty()) {
        if (m_builtInCopiesLeft.contains(from))
            return;
        m_builtInCopiesLeft.insert(from);
    }
    const logos::builtin::SetAside copy{name, from, to, true, stopped};
    qWarning().noquote() << logos::builtin::setAsideMessage(copy);
    emit startupNoticeRequested(logos::builtin::setAsideTitle(copy), name,
                                logos::builtin::setAsideMessage(copy));
}

void MainUIBackend::offerInstallForUnknownApp(const QString& appName)
{
    // It may be installed: that is not known without the Package Manager's answer, and it opens with that.
    if (appName.isEmpty() || !m_appsModel || !m_packageCoordinator || m_packageCoordinator->installedUnknown())
        return;

    // The offer needs the app's catalog row, which may not be fetched yet.
    m_packageCoordinator->whenCatalogLoaded([this, appName]() {
        const QVariantMap row = m_appsModel->rowDataByName(appName, QString());
        if (row.isEmpty())
            return;

        const QVariantList detailed{ QVariantMap{
            { QStringLiteral("moduleName"),    appName },
            { QStringLiteral("displayName"),   displayNameFor(appName) },
            { QStringLiteral("repositoryUrl"), repositoryUrlFor(appName) },
        } };

        emit intentInstallOffered(kAppLaunchIntent, QStringList{ appName }, detailed);
    });
}

int MainUIBackend::beginAppLaunch(const QString& dispatchId,
                                  const QVariantMap& params,
                                  const QString& requesterName)
{
    // The shell's `provides` carries no `params` — registerShellProvider takes
    // no spec — so nothing upstream has type-checked this. Validate here, and
    // treat a bad payload exactly like a missing app: same answer, same floor.
    // Reporting `bad_request` would leak that the name was well-formed but
    // absent, which is half the oracle back.
    const QVariant raw = params.value(kAppLaunchParam);
    const QString appName =
        raw.typeId() == QMetaType::QString ? raw.toString().trimmed() : QString();

    // ALWAYS ATTEMPT THE LAUNCH; the snapshot only decides whether to ALSO
    // offer an install.
    //
    // Gating the launch on the snapshot made this silently do nothing whenever
    // the snapshot was empty or stale — the name was absent, so it fell to the
    // install branch, and with nothing to install it with the click vanished.
    // onAppLauncherClicked/activateApp already no-op on a name they do not
    // recognise, so trying first and asking questions after is both simpler and
    // strictly harder to break.
    //
    // One that is not known may be new, or its install stopped in between: the lists are read again first.
    if (appName.isEmpty() || !m_packageCoordinator || isKnownApp(appName))
        launchApp(appName);
    else
        m_packageCoordinator->whenInstalledRead([this, appName, requesterName]() { if (!finishSettingUp(appName, requesterName)) launchApp(appName); });

    constexpr int kLaunchAnswerFloorMs = 400;
    QTimer::singleShot(kLaunchAnswerFloorMs, this, [this, dispatchId]() {
        respondToShellIntent(dispatchId, true, QVariant(), QString());
    });

    return 1;
}

bool MainUIBackend::isKnownApp(const QString& appName) const
{
    return m_uiPluginManager && (m_uiPluginManager->sectionOfApp(appName) >= 0 || m_uiPluginManager->uiPluginMetadataSnapshot().contains(appName));
}

void MainUIBackend::launchApp(const QString& appName)
{
    const int appSection = m_uiPluginManager ? m_uiPluginManager->sectionOfApp(appName) : -1;
    if (appSection >= 0) {
        setCurrentActiveSectionIndex(appSection);
    } else if (!appName.isEmpty() && m_intentPresenter) {
        const bool known = isKnownApp(appName);
        m_intentPresenter->ensureAppLoaded(appName);
        m_intentPresenter->presentApp(appName);

        if (!known)
            offerInstallForUnknownApp(appName);
    }
}

bool MainUIBackend::finishSettingUp(const QString& appName, const QString& requesterName)
{
    if (!m_settingUp.key(appName).isEmpty()) return true;   // the sheet is on its way, or answered
    const auto left = m_packageCoordinator->unfinished(appName);
    auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
    if (left.version.isEmpty() || !m_storeOrder || !lcn || !nodeChangeRefusal().isEmpty()) return false;
    const QString id = QStringLiteral("setup-") + QUuid::createUuid().toString(QUuid::WithoutBraces);
    m_settingUp.insert(id, appName);
    qInfo().noquote() << "basecamp:" << requesterName << "asked for" << appName << "whose install stopped in between";
    const auto wayOut = std::make_shared<QString>();
    // What is installed is what the sheet shows and what is set up: it needs no catalogue, which may have another build, or none.
    m_storeOrder->prepare(
        id, appName, left.version, std::nullopt,
        [this, id, appName, version = left.version, wayOut](bool ok, const QString& why) {
            const QString asker = QStringLiteral("main_ui");
            const QString refused = ok ? turnedAway(asker) : QString();
            if (ok && refused.isEmpty()) {
                m_storeOrdered.insert(id);
                m_confirmations->submit({id, QStringLiteral("basecamp.confirm_install"),
                                         {{QStringLiteral("name"), appName}, {QStringLiteral("version"), version}}, asker});
                return;
            }
            m_settingUp.remove(id);
            m_storeOrder->forget(id);
            if (ok) qWarning().noquote() << "The sheet to finish the setup of" << appName << "cannot be shown now:" << refused;
            else sayNotSetUp(appName, wayOut->isEmpty() ? logos::lcn::withoutPaths(why) : *wayOut);
        },
        [lcn, view = left.viewModule, wayOut](const QString& package, const QString& version, const std::optional<logos::lcn::PackageSource>&, QString* err) {
            using logos::lcn::LeftOver;
            auto seen = lcn->inspectInstalled(package, version, view, err);
            if (!seen) return seen;
            // The order would end there, after the person's yes.
            const LeftOver left = logos::lcn::leftOver(lcn->storeOps(), package, version, seen->modules.programs + seen->modules.views);
            if (left.is == LeftOver::Is::Kept) *wayOut = QStringLiteral("What its install left cannot be used any more. Uninstall it, then install it again.");
            if (left.is == LeftOver::Is::Kept || left.is == LeftOver::Is::Unknown) {
                *err = left.why;
                return decltype(seen)();
            }
            seen->kept = lcn->keptFor(package, version, *seen);
            return seen;
        });
    return true;
}

void MainUIBackend::sayNotSetUp(const QString& appName, const QString& why)
{
    emit startupNoticeRequested(QStringLiteral("Logos Basecamp — Couldn't Set Up App"), appName,
                                QStringLiteral("%1 is not fully set up yet. ").arg(appName) + why);
}

void MainUIBackend::showPackageDetailsFallback(const QString&)
{
    // No Package Manager to ask: intents_module, the only way it answers, is
    // not running. Its section still does something rather than nothing.
    setCurrentActiveSectionIndex(ShellSection::PackageManager);
}

void MainUIBackend::beginIntentInstall(const QString& providerName)
{
    // The normal install path: its installer app, then Basecamp's gate. Being
    // prompted by an intent buys no shortcut past the confirmation the user
    // would see anywhere else — it is the same install, started for a
    // different reason.
    if (m_packageCoordinator) m_packageCoordinator->openApp(providerName, {}, /*allowFastLaunch=*/false);
}

QString MainUIBackend::displayNameFor(const QString& n) const {
    return m_packageCoordinator ? m_packageCoordinator->displayNameFor(n) : n;
}
void MainUIBackend::confirmUninstallCascade(const QString& requestId, const QString& n, const QStringList& optionalNames, const QVariantMap& optionalVersionPins, bool trustPublishers) { m_packageCoordinator->confirmUninstallCascade(requestId, n, optionalNames, optionalVersionPins, trustPublishers); }
void MainUIBackend::confirmUninstallMultiCascade(const QString& requestId, const QStringList& names) { m_packageCoordinator->confirmUninstallMultiCascade(requestId, names); }
void MainUIBackend::cancelMultiUninstall(const QStringList& names)         { m_packageCoordinator->cancelMultiUninstall(names); }
void MainUIBackend::refreshOptionalPreview(const QString& n, const QVariantMap& selection,
                                            const QVariantMap& optionalPins)
{ m_packageCoordinator->refreshOptionalPreview(n, selection, optionalPins); }
void MainUIBackend::confirmInstallGate(const QString& requestId, const QString& n, const QStringList& optionalNames, const QVariantMap& optionalVersionPins, bool trustPublishers) { m_packageCoordinator->confirmInstallGate(requestId, n, optionalNames, optionalVersionPins, trustPublishers); }
logos::lcn::KeptOffer MainUIBackend::keptOf(const QString& requestId) const
{ return m_storeOrder ? m_storeOrder->keptOf(requestId) : logos::lcn::KeptOffer{}; }
bool MainUIBackend::givesKeptStatesBack() const
{ const auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr; return lcn && lcn->givesKeptStatesBack(); }
void MainUIBackend::chooseKept(const QString& requestId, const QString& instance)
{ if (m_storeOrder && m_storeOrder->prepared(requestId) && !m_storeOrder->chooseKept(requestId, instance)) qWarning().noquote() << "The data chosen for" << requestId << "were not offered: the install does not run"; }
void MainUIBackend::cancelInstallGate(const QString& n)       { m_packageCoordinator->cancelInstallGate(n); }
void MainUIBackend::openApp(const QString& name, const QString& repositoryUrl, bool allowFastLaunch)
{ m_packageCoordinator->openApp(name, repositoryUrl, allowFastLaunch); }
void MainUIBackend::refreshTrustedPublishers()                  { m_packageCoordinator->refreshTrustedPublishers(); }
void MainUIBackend::removeTrustedPublisher(const QString& keyName) { m_packageCoordinator->removeTrustedPublisher(keyName); }
QStringList MainUIBackend::installedFromPublisher(const QString& did) const
{ return m_packageCoordinator->installedFromPublisher(did); }

// cancelPendingAction is the one slot that doesn't route to a single manager:
// a pending action lives on either UIPluginManager (local unload cascade) or
// PackageCoordinator (uninstall/upgrade cascade) but not both. Fan out to both —
// the un-involved manager no-ops on name-mismatch. This preserves the QML
// contract (single `backend.cancelPendingAction(name)` call for either dialog).
void MainUIBackend::cancelPendingAction(const QString& n) {
    m_uiPluginManager->cancelUnloadCascade(n);
    m_packageCoordinator->cancelPendingAction(n);
}

// Package repositories — delegations + cache pass-through.
QVariantList MainUIBackend::repositories() const        { return m_packageCoordinator->repositories(); }
QVariantList MainUIBackend::trustedPublishers() const   { return m_packageCoordinator->trustedPublishers(); }
bool         MainUIBackend::repositoriesLoading() const { return m_packageCoordinator->repositoriesLoading(); }
QString      MainUIBackend::downloadSource() const      { return m_packageCoordinator->downloadSource(); }
bool         MainUIBackend::onboardingRequired() const  { return m_packageCoordinator->onboardingRequired(); }
QString      MainUIBackend::storageState() const        { return m_packageCoordinator->storageState(); }
QString      MainUIBackend::storageError() const        { return m_packageCoordinator->storageError(); }
bool MainUIBackend::online() const
{
    // Test switch: 1 offline, 0 online (a sandbox has no network).
    const QByteArray forced = qgetenv("BASECAMP_FORCE_OFFLINE");
    if (forced == "1" || forced == "0") return forced == "0";
    const QNetworkInformation* info = QNetworkInformation::instance();
    if (!info) return true;
    const auto r = info->reachability();
    return r != QNetworkInformation::Reachability::Disconnected
        && r != QNetworkInformation::Reachability::Local;
}

bool MainUIBackend::appsLoading() const
{ return !m_packageCoordinator || m_packageCoordinator->appsLoading(); }

bool MainUIBackend::installedUnknown() const
{ return m_packageCoordinator && m_packageCoordinator->installedUnknown(); }
bool MainUIBackend::dependencyDataReady() const
{ return m_packageCoordinator && m_packageCoordinator->dependencyDataReady(); }

bool MainUIBackend::modulesLoading() const
{ return m_modulesLoadingCount > 0; }

void MainUIBackend::beginModulesLoading()
{
    if (++m_modulesLoadingCount == 1)
        emit modulesLoadingChanged();
}

void MainUIBackend::endModulesLoading()
{
    if (m_modulesLoadingCount <= 0) return;
    if (--m_modulesLoadingCount == 0)
        emit modulesLoadingChanged();
}

void MainUIBackend::refreshRepositories()                                  { m_packageCoordinator->refreshRepositories(); }
void MainUIBackend::refreshCatalogs()                                      { m_packageCoordinator->refreshCatalogs(); }
void MainUIBackend::requestCatalog()                                       { m_packageCoordinator->requestCatalog(); }
void MainUIBackend::removeRepository(const QString& url)                   { m_packageCoordinator->removeRepository(url); }
void MainUIBackend::setRepositoryEnabled(const QString& url, bool enabled) { m_packageCoordinator->setRepositoryEnabled(url, enabled); }
void MainUIBackend::refreshDownloadSource()                                { m_packageCoordinator->refreshDownloadSource(); }
void MainUIBackend::setDownloadSource(const QString& source)               { m_packageCoordinator->setDownloadSource(source); }
void MainUIBackend::chooseOnboardingSource(const QString& source)          { m_packageCoordinator->chooseOnboardingSource(source); }
void MainUIBackend::completeOnboarding()                                    { m_packageCoordinator->completeOnboarding(); }
void MainUIBackend::retryStorage()                                         { m_packageCoordinator->retryStorage(); }

// --- CoreModuleManager delegations ----------------------------------------

void MainUIBackend::refreshCoreModules()
{
    beginModulesLoading();
    m_coreModuleManager->refresh([this]() { endModulesLoading(); });
}
QString MainUIBackend::getCoreModuleMethods(const QString& n)       { return m_coreModuleManager->getMethods(n); }
QString MainUIBackend::getCoreModuleEvents(const QString& n)        { return m_coreModuleManager->getEvents(n); }
QString MainUIBackend::callCoreModuleMethod(const QString& n,
                                             const QString& m,
                                             const QString& p,
                                             const QString& a)      { return m_coreModuleManager->callMethod(n, m, p, a); }

QVariantMap MainUIBackend::recoverCoreModule(const QString& instance)
{
    QString err;
    const bool ok = m_coreModuleManager && m_coreModuleManager->recoverModule(instance, &err);
    return QVariantMap{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), err}};
}

QVariantMap MainUIBackend::modulePermissions(const QString& instance) const
{
    QString err;
    QVariantMap out = m_coreModuleManager ? m_coreModuleManager->modulePermissions(instance, &err) : QVariantMap{};
    if (!err.isEmpty()) out.insert(QStringLiteral("error"), err);
    return out;
}

QVariantMap MainUIBackend::updateModulePermissions(const QString& instance,
                                                   qulonglong expectedRevision,
                                                   const QVariantList& permissions)
{
    QString err;
    const bool ok = m_coreModuleManager
        && m_coreModuleManager->updateModulePermissions(instance, expectedRevision, permissions, &err);
    return QVariantMap{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), err}};
}

QVariantList MainUIBackend::moduleGrants(const QString& targetInstance) const
{
    QString err;
    return m_coreModuleManager ? m_coreModuleManager->moduleGrants(targetInstance, &err) : QVariantList{};
}

QVariantMap MainUIBackend::revokeModuleGrant(const QString& grantId, const QString& reason)
{
    QString err;
    const bool ok = m_coreModuleManager && m_coreModuleManager->revokeModuleGrant(grantId, reason, &err);
    return QVariantMap{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), err}};
}

void MainUIBackend::setOwnRules(const QVariantMap& facts)
{
    if (facts == m_ownRules) return;
    m_ownRules = facts;
    emit ownRulesChanged();
}

QVariantMap MainUIBackend::nodeStatus() const
{
    return m_coreModuleManager ? m_coreModuleManager->nodeStatus() : QVariantMap{};
}

QString MainUIBackend::nodeMode() const
{
    return m_coreModuleManager ? m_coreModuleManager->nodeMode() : QStringLiteral("managed");
}

bool MainUIBackend::isRemoteReadOnly() const
{
    return m_coreModuleManager && m_coreModuleManager->isRemoteReadOnly();
}

QVariantMap MainUIBackend::connectManagedLocal()
{
    if (const QString no = nodeChangeRefusal(); !no.isEmpty())
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), no}};
    if (!m_coreModuleManager) return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("No runtime")}};
    logos::lcn::NodeConnectionConfig cfg;
    cfg.mode = logos::lcn::NodeConnectionMode::ManagedLocal;
    cfg.sessionDir = LogosBasecampPaths::baseDirectory();
    QString err;
    const bool ok = m_coreModuleManager->switchNodeMode(cfg, &err);
    return QVariantMap{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), err}};
}

QVariantMap MainUIBackend::connectExternalLocal(const QString& sessionDir)
{
    if (const QString no = nodeChangeRefusal(); !no.isEmpty())
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), no}};
    if (!m_coreModuleManager) return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("No runtime")}};
    logos::lcn::NodeConnectionConfig cfg;
    cfg.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
    cfg.sessionDir = sessionDir.trimmed();
    QString err;
    const bool ok = m_coreModuleManager->switchNodeMode(cfg, &err);
    return QVariantMap{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), err}};
}

QVariantMap MainUIBackend::connectRemoteFacades(const QString& endpoint,
                                                const QString& nodeName,
                                                const QString& runtimeId)
{
    if (const QString no = nodeChangeRefusal(); !no.isEmpty())
        return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), no}};
    if (!m_coreModuleManager) return {{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("No runtime")}};
    logos::lcn::NodeConnectionConfig cfg;
    cfg.mode = logos::lcn::NodeConnectionMode::RemoteFacades;
    cfg.sessionDir = LogosBasecampPaths::baseDirectory();
    cfg.remoteEndpoint = endpoint.trimmed();
    cfg.remoteNodeName = nodeName.trimmed();
    cfg.remoteRuntimeId = runtimeId.trimmed();
    QString err;
    const bool ok = m_coreModuleManager->switchNodeMode(cfg, &err);
    return QVariantMap{{QStringLiteral("ok"), ok}, {QStringLiteral("error"), err}};
}

QVariantMap MainUIBackend::checkRemoteOperationPolicy(const QString& methodName,
                                                      bool isSensitive,
                                                      const QString& remotePolicy) const
{
    if (!m_coreModuleManager) {
        return QVariantMap{
            {QStringLiteral("allowed"), true},
            {QStringLiteral("remoteReadOnly"), false},
            {QStringLiteral("reason"), QString()},
        };
    }
    return m_coreModuleManager->checkRemoteOperationPolicy(methodName, isSensitive, remotePolicy);
}

void MainUIBackend::refreshNodeStatus()
{
    emit nodeStatusChanged();
}

// --- Build info -----------------------------------------------------------
//
// Thin QML-facing wrappers over the shared LogosBasecampBuildInfo helper
// (app/utils/BuildInfo.h), which reads the nix-generated logos_build_info.h.

QString      MainUIBackend::buildVersion() const    { return LogosBasecampBuildInfo::version(); }
bool         MainUIBackend::isPortableBuild() const { return LogosBasecampBuildInfo::isPortableBuild(); }
bool         MainUIBackend::packageCatalog() const { return m_hostProfile.packageCatalog; }
bool         MainUIBackend::repositoryManagement() const { return m_hostProfile.repositoryManagement; }
bool         MainUIBackend::devHost() const { return m_hostProfile.devHost; }

QStringList  MainUIBackend::absentApps() const { return m_hostProfile.absentApps; }

QVariantList MainUIBackend::availableSections() const
{
    QVariantList sections;
    for (int s : m_hostProfile.availableSections()) sections << s;
    return sections;
}

QVariantMap MainUIBackend::sectionApps() const
{
    QVariantMap apps;
    for (const QString& app : logos::defaultapps::apps()) {
        const int section = m_hostProfile.sectionOfApp(app);
        if (section >= 0) apps.insert(QString::number(section), app);
    }
    return apps;
}

// Read the environment rather than a compile-time flag.
bool         MainUIBackend::isMockBackend() const
{
    return qEnvironmentVariableIsSet("LOGOS_MOCK_FIXTURE");
}
QVariantList MainUIBackend::buildCommits() const    { return LogosBasecampBuildInfo::commits(); }

QString MainUIBackend::userDirectory() const
{
    return QDir::toNativeSeparators(LogosBasecampPaths::baseDirectory());
}

bool MainUIBackend::openUserDirectory() const
{
    return LogosBasecamp::revealInFileManager(LogosBasecampPaths::baseDirectory(),
                                              LogosBasecamp::currentFileManagerPlatform(),
                                              LogosBasecamp::systemFileManagerLauncher());
}

void MainUIBackend::chooseThemeFile()
{
    auto* dialog = new OpenDialog(QApplication::activeWindow(), tr("Choose a theme file"), tr("Logos theme (*.json)"));
    dialog->setObjectName(QStringLiteral("appearance.fileDialog"));
    dialog->setFileMode(QFileDialog::ExistingFile);
    dialog->setAcceptMode(QFileDialog::AcceptOpen);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    // Non-modal, as the QML dialog it replaces was: the rest of Basecamp stays usable.
    dialog->setWindowModality(Qt::NonModal);
    connect(dialog, &QFileDialog::fileSelected, this,
            [this](const QString& path) { emit themeFileChosen(QUrl::fromLocalFile(path)); });
    m_sheets->open(dialog);
}


// --- The offline catalogue [G1479] ------------------------------------------

void MainUIBackend::wireOfflineCatalogue()
{
    const auto node = [this]() { return m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr; };
    OfflineCatalogueController::Parts parts;
    parts.catalogue = [node]() -> std::shared_ptr<logos::lcn::OfflineCatalogue> {
        auto* lcn = node();
        // A node elsewhere has a session of its own, which is not ours to write.
        if (!lcn || lcn->isRemoteReadOnly() || lcn->activeSessionDir().isEmpty()) return nullptr;
        const QStringList reserved = logos::trust::identityNames()
            + logos::trust::reservedNames({}, logos::builtin::apps());
        return std::make_shared<logos::lcn::OfflineCatalogue>(
            lcn->activeSessionDir(), lcn->pmStateDir(), reserved,
            logos::lcn::catalogueOps(*lcn, logos::lcn::lcnPkgBeside(QCoreApplication::applicationDirPath())));
    };
    parts.session = [node]() { auto* lcn = node(); return lcn ? lcn->activeSessionDir() : QString(); };
    parts.changing = [this]() { return appsChanging(); };
    m_offlineCatalogue = new OfflineCatalogueController(std::move(parts), this);
    connect(m_offlineCatalogue, &OfflineCatalogueController::stateChanged, this, &MainUIBackend::offlineCatalogueChanged);
    connect(m_offlineCatalogue, &OfflineCatalogueController::offered, this, &MainUIBackend::offlineCatalogueOffered);
    connect(m_offlineCatalogue, &OfflineCatalogueController::refused, this,
            [this](const QString& title, const QString& message) {
                emit startupNoticeRequested(title, tr("Offline catalogue"), message);
            });
    connect(m_offlineCatalogue, &OfflineCatalogueController::changed, this, [this]() {
        refreshTrustedPublishers();
        refreshCatalogs();
    });
}

void MainUIBackend::chooseOfflineCatalogue()
{
    if (m_offlineCatalogue->busy()) return;
    auto* dialog = new OpenDialog(QApplication::activeWindow(), tr("Choose the folder of the offline catalogue"));
    dialog->setObjectName(QStringLiteral("offlineCatalogue.folderDialog"));
    dialog->setFileMode(QFileDialog::Directory);
    dialog->setAcceptMode(QFileDialog::AcceptOpen);
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    connect(dialog, &QFileDialog::fileSelected, this,
            [this](const QString& path) { m_offlineCatalogue->add(path); });
    m_sheets->open(dialog);
}

void MainUIBackend::removeOfflineCatalogue()         { m_offlineCatalogue->remove(); }
void MainUIBackend::refreshOfflineCatalogue()        { m_offlineCatalogue->look(); }
void MainUIBackend::answerOfflineCatalogue(bool yes) { m_offlineCatalogue->answer(yes); }

QVariantMap MainUIBackend::offlineCatalogue() const
{
    return m_offlineCatalogue ? m_offlineCatalogue->state() : QVariantMap{};
}

// From the question about an app to the end of what was approved.
bool MainUIBackend::appsChanging() const
{
    return !m_confirmations->onScreen().isEmpty() || m_confirmations->waiting() > 0 || !m_confirmations->changing().isEmpty()
        || (m_storeOrder && m_storeOrder->preparing());
}

QString MainUIBackend::nodeChangeRefusal() const
{
    // The next steps of an install or an uninstall would go to the other node, where an app of the same name may be.
    return appsChanging() || (m_offlineCatalogue && m_offlineCatalogue->busy()) ? OfflineCatalogueController::busyText() : QString();
}

void MainUIBackend::setLinkRaiseHandler(std::function<void()> raise)
{
    if (m_linkRequests)
        m_linkRequests->setRaiseHandler(std::move(raise));
}

#include "MainUIBackend.h"
#include "logos_api_client.h"

#include <QDebug>

#include "IntentBridgeAdapter.h"
#include "IntentBroker.h"
#include "IntentRegistry.h"
#include "ShellIntentChooser.h"
#include "ShellIntentInstaller.h"
#include "ShellIntentEndpoint.h"
#include "ShellIntents.h"
#include "DefaultApps.h"
#include "IntentChooserQueue.h"
#include "IntentChoices.h"
#include "ConfirmationQueue.h"
#include "links/LinkRequestCoordinator.h"
#include "links/LinkFetch.h"
#include "links/LinkInstallFlow.h"
#include "UIPluginPresenter.h"
#include "intents/IntentsModuleHost.h"
#include "AppsModel.h"
#include "BasecampModelRoles.h"
#include "ShellSections.h"
#include "CoreModuleManager.h"
#include "UIPluginManager.h"
#include "PackageCoordinator.h"
#include "SettingsService.h"
#include "HomeService.h"
#include "FrameService.h"
#include "BuildInfo.h"
#include "utils/AppNotComing.h"
#include "utils/BuiltInApps.h"
#include "utils/CatalogNames.h"
#include "utils/InstalledPlacement.h"
#include "utils/LogosBasecampPaths.h"
#include "utils/RevealInFileManager.h"
#include "utils/ShellChoice.h"
#include "utils/ShellStart.h"

#include <QDebug>
#include <QJSValue>
#include <QDir>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonArray>
#include <QJsonObject>
#include <QNetworkAccessManager>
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

template <typename> struct SignalArgs;
template <typename Class, typename... Args>
struct SignalArgs<void (Class::*)(Args...)> { using type = std::tuple<std::decay_t<Args>...>; };

// Re-emits `signal` as the receiver's `reemitted`. connect() accepts a re-emit
// that declares fewer arguments and drops the rest without a word, so it must
// declare every one.
template <typename Sender, typename Signal, typename Receiver, typename Reemitted>
void reemit(Sender* sender, Signal signal, Receiver* receiver, Reemitted reemitted)
{
    static_assert(std::is_same_v<typename SignalArgs<Signal>::type,
                                 typename SignalArgs<Reemitted>::type>,
                  "a re-emitted signal must declare every argument of the one it re-emits");
    QObject::connect(sender, signal, receiver, reemitted);
}

// The frame's service on UIPluginManager.
class BackendFrameHost final : public FrameHost {
public:
    BackendFrameHost(MainUIBackend* backend, UIPluginManager* ui) : m_backend(backend), m_ui(ui) {}

    QVariantList launcherApps() const override { return m_ui->launcherApps(); }
    QStringList loadingApps() const override { return m_ui->loadingModules(); }
    QString displayNameFor(const QString& name) const override { return m_backend->displayNameFor(name); }
    int sectionOf(const QString& name) const override { return m_ui->sectionOfApp(name); }
    void load(const QString& name) override { m_ui->loadUiModule(name); }
    // Both wait a turn themselves.
    void unload(const QString& name) override { m_ui->unloadUiModule(name); }
    void restart(const QString& name) override { m_ui->restartUiModule(name); }
    void reopened(const QString& name) override { m_ui->recordOpened(name); }
    void whenAppsKnown(std::function<void()> then) override { m_ui->whenAppsKnown(std::move(then)); }

private:
    MainUIBackend* const m_backend;
    UIPluginManager* const m_ui;
};

// Home's service on the backend: what the Welcome page asked of it before.
class BackendHomeHost final : public HomeHost {
public:
    BackendHomeHost(MainUIBackend* backend, UIPluginManager* ui, FrameService* frame)
        : m_backend(backend), m_ui(ui), m_frame(frame) {}

    QAbstractItemModel* catalog() const override { return m_backend->appsModel(); }
    bool catalogLoading() const override { return m_backend->appsLoading(); }
    QVariantList installedApps() const override { return m_ui->launcherApps(); }
    QVariantList recentApps() const override { return m_ui->recentApps(); }
    QVariantList recentlyClosedApps() const override { return m_ui->recentlyClosedApps(); }
    void refreshCatalog() override { m_backend->requestCatalog(); }
    // allowFastLaunch: launch when installed, App Manager on it if not.
    void openApp(const QString& name, const QString& repositoryUrl) override
    { m_backend->openApp(name, repositoryUrl, true); }
    // Later, as the sidebar's launcher does: the click that asked is still
    // being handled.
    void reopenApp(const QString& name) override
    {
        QMetaObject::invokeMethod(m_frame, [frame = QPointer<FrameService>(m_frame), name]() {
            if (frame) frame->open(name);
        }, Qt::QueuedConnection);
    }
    void showPackage(const QString& name, const QString& repositoryUrl) override
    { m_backend->showPackageDetails(name, repositoryUrl); }
    void installPackage(const QString& name, const QString& repositoryUrl) override
    { m_backend->requestPackageInstall(name, repositoryUrl); }
    bool showApps(const QString& query) override
    {
        if (query.isEmpty()) return m_frame->goTo(ShellSection::AppManager);
        if (!m_frame->sections().contains(ShellSection::nameOf(ShellSection::AppManager))) return false;
        m_backend->searchApps(query);
        return true;
    }
    bool showPackages() override { return m_frame->goTo(ShellSection::PackageManager); }

private:
    MainUIBackend* const m_backend;
    UIPluginManager* const m_ui;
    FrameService* const m_frame;
};

// Settings' service on Basecamp's managers.
class ManagerSettingsHost final : public SettingsHost {
public:
    ManagerSettingsHost(CoreModuleManager* core, UIPluginManager* ui, PackageCoordinator* packages)
        : m_core(core), m_ui(ui), m_packages(packages) {}

    QVariantList apps() const override { return m_ui->uiModules(); }
    bool isAppBackend(const QString& name) const override { return m_ui->isAppBackend(name); }

    // Known, loaded and stats from CoreModuleManager; the name shown and the
    // install type from PackageCoordinator. App backends are their apps'.
    QVariantList coreModules() const override
    {
        QVariantList modules;
        const QStringList loaded = m_core->loadedModules();
        for (const QString& name : m_core->knownModules()) {
            if (m_ui->isAppBackend(name)) continue;
            QVariantMap module;
            module["name"] = name;
            module["displayName"] = m_packages->displayNameFor(name);
            module["isLoaded"] = loaded.contains(name);
            module["installType"] = m_packages->installType(name);
            const QVariantMap stats = m_core->moduleStats(name);
            module["cpu"] = stats.isEmpty() ? QVariant(QStringLiteral("0.0")) : stats["cpu"];
            module["memory"] = stats.isEmpty() ? QVariant(QStringLiteral("0.0")) : stats["memory"];
            modules.append(module);
        }
        return modules;
    }

    // Load and unload go through UIPluginManager, for its dependents check.
    void loadApp(const QString& name) override { m_ui->loadUiModule(name); }
    void unloadApp(const QString& name) override { m_ui->unloadUiModule(name); }
    void loadModule(const QString& name) override { m_ui->loadCoreModule(name); }
    void unloadModule(const QString& name) override { m_ui->unloadCoreModule(name); }
    void refreshApps() override { m_ui->refreshUiModules(); }
    void refreshModules() override { m_core->refresh(); }
    QString downloadSource() const override { return m_packages->downloadSource(); }
    void refreshDownloadSource() override { m_packages->refreshDownloadSource(); }
    void setDownloadSource(const QString& source) override { m_packages->setDownloadSource(source); }
    bool openUserDirectory() override
    {
        return LogosBasecamp::revealInFileManager(LogosBasecampPaths::baseDirectory(),
                                                  LogosBasecamp::currentFileManagerPlatform(),
                                                  LogosBasecamp::systemFileManagerLauncher());
    }
    QVariantList repositories() const override { return m_packages->repositories(); }
    bool repositoriesLoading() const override { return m_packages->repositoriesLoading(); }
    void refreshRepositories() override { m_packages->refreshRepositories(); }
    void refreshCatalogs() override { m_packages->refreshCatalogs(); }
    void addRepository(const QString& url) override { m_packages->addRepository(url); }
    void removeRepository(const QString& url) override { m_packages->removeRepository(url); }
    void setRepositoryEnabled(const QString& url, bool enabled) override
    { m_packages->setRepositoryEnabled(url, enabled); }
    QVariantList trustedPublishers() const override { return m_packages->trustedPublishers(); }
    QStringList installedFromPublisher(const QString& did) const override
    { return m_packages->installedFromPublisher(did); }
    void refreshTrustedPublishers() override { m_packages->refreshTrustedPublishers(); }
    void removeTrustedPublisher(const QString& keyName) override
    { m_packages->removeTrustedPublisher(keyName); }
    QString moduleMethods(const QString& name) override { return m_core->getMethods(name); }
    QString moduleEvents(const QString& name) override { return m_core->getEvents(name); }
    // `parametersJson` is the method's parameter list from moduleMethods;
    // `argsJson` a JSON array of what was typed for each, read as its type.
    QString callModuleMethod(const QString& name, const QString& method,
                             const QString& parametersJson, const QString& argsJson) override
    { return m_core->callMethod(name, method, parametersJson, argsJson); }

    QString chosenShell() const override
    { return ShellStart::chosen(LogosBasecampPaths::baseDirectory()); }
    bool chooseShell(const QString& id) override
    { return ShellStart::choose(LogosBasecampPaths::baseDirectory(), id); }

private:
    CoreModuleManager* m_core;
    UIPluginManager* m_ui;
    PackageCoordinator* m_packages;
};

} // namespace

MainUIBackend::MainUIBackend(LogosAPI* logosAPI, ICoreRuntime* core,
                             const LogosBasecamp::HostProfile& hostProfile,
                             IntentsModuleHost* intentsHost, QObject* parent)
    : QObject(parent)
    , m_hostProfile(hostProfile)
    , m_logosAPI(logosAPI)
    , m_core(core)
    , m_ownsLogosAPI(false)
    , m_coreModuleManager(nullptr)
    , m_uiPluginManager(nullptr)
    , m_packageCoordinator(nullptr)
{
    if (!m_logosAPI) {
        m_logosAPI = new LogosAPI("core", this);
        m_ownsLogosAPI = true;
    }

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
    m_intentChoices  = std::make_unique<IntentChoices>(
        LogosBasecampPaths::baseDirectory() + QStringLiteral("/intent-choices.json"));
    m_confirmations  = new ConfirmationQueue(this);
    connect(m_chooserQueue, &IntentChooserQueue::show, this,
            [this](const QString& id, const QString& intent, const QString& requester,
                   const QVariantList& providers) {
                // Its details and its not-installed section come from the
                // catalog, which is fetched the first time something needs it.
                if (m_packageCoordinator) m_packageCoordinator->requestCatalog();
                // Who each app is as the person sees it: a choice is kept
                // only for those (resolveIntentChooser()). Each provider says
                // whether a choice of it can be: the options follow the one
                // selected, so none is offered that would be dropped.
                const auto ask = m_chooserAsks.find(id);
                if (ask != m_chooserAsks.end()) {
                    QStringList names{requester};
                    for (const QVariant& provider : providers)
                        names.append(provider.toMap().value(QStringLiteral("moduleName")).toString());
                    ask->parties = IntentChoices::whoTheyAre(names, intentPartyIdentity());
                }
                const bool requesterKept = ask != m_chooserAsks.end() && canRememberIntentChoice(requester)
                    && !ask->parties.value(requester).isEmpty();
                QVariantList shown;
                for (const QVariant& provider : providers) {
                    QVariantMap entry = provider.toMap();
                    const QString name = entry.value(QStringLiteral("moduleName")).toString();
                    entry.insert(QStringLiteral("canRemember"),
                                 requesterKept && !ask->parties.value(name).isEmpty());
                    shown.append(entry);
                }
                emit intentChooserRequested(id, intent, requester, shown);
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

    m_coreModuleManager = new CoreModuleManager(m_logosAPI, m_core, this);
    // Only what the package manager installed is integrity-checked: the user
    // modules dir, which standalone mode does not use.
    if (m_hostProfile.useUserModules)
        m_coreModuleManager->setInstalledModulesRoot(LogosBasecampPaths::modulesDirectory());
    m_uiPluginManager   = new UIPluginManager(m_logosAPI, m_coreModuleManager, m_hostProfile, this);
    m_packageCoordinator    = new PackageCoordinator(m_logosAPI, m_coreModuleManager, m_uiPluginManager, m_appsModel, m_hostProfile, this);
    // It shows each one, or answers it at once.
    m_confirmations->setBegin([this](const ConfirmationQueue::Request& r) {
        m_packageCoordinator->beginPackageConfirmation(r.id, r.intent, r.params, r.requester);
        return true;
    });
    m_packageCoordinator->setChangeInFlight([this]() { return !m_confirmations->changing().isEmpty(); });
    connect(m_packageCoordinator, &PackageCoordinator::installedPackagesRead,
            m_confirmations, &ConfirmationQueue::installedChanged);
    connect(m_packageCoordinator, &PackageCoordinator::packageOnItsWay,
            m_confirmations, &ConfirmationQueue::progressed);
    connect(m_packageCoordinator, &PackageCoordinator::packageFilesChanged,
            m_confirmations, &ConfirmationQueue::activity);
    connect(m_uiPluginManager, &UIPluginManager::installerChangeEnded,
            m_confirmations, &ConfirmationQueue::changeEnded);
    // Uninstalled on purpose, not for an update: what was remembered for it
    // goes, so installing it again asks again (#612).
    connect(m_packageCoordinator, &PackageCoordinator::uninstallConfirmed, this,
            [this](const QStringList& names) {
                for (const QString& name : names) m_intentChoices->forget(name);
            });
    // A change is over once what its update stopped is running again (#596).
    m_confirmations->setSettle([this](const QString& id, bool made, std::function<void()> settled,
                                      std::function<void()> moving) {
        m_packageCoordinator->restoreAfterChange(id, made, std::move(settled), std::move(moving));
    });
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

    SettingsService::Facts facts;
    facts.buildVersion = LogosBasecampBuildInfo::version();
    facts.portableBuild = LogosBasecampBuildInfo::isPortableBuild();
    facts.devPortableBuild = LogosBasecampBuildInfo::isDevPortableBuild();
    facts.reservesCatalogNames = logos::trust::reservesCatalogNames();
    facts.buildCommits = LogosBasecampBuildInfo::commits();
    facts.userDirectory = QDir::toNativeSeparators(LogosBasecampPaths::baseDirectory());
    facts.repositoryManagement = m_hostProfile.repositoryManagement;
    for (const ShellChoice::Shell& shell : ShellChoice::shipped())
        facts.shells.append(QVariantMap{ { QStringLiteral("id"), shell.id },
                                         { QStringLiteral("name"), shell.name } });
    facts.runningShell = m_hostProfile.runningShell;
    facts.shellSetAside = m_hostProfile.shellSetAside;
    m_settings = new SettingsService(
        std::move(facts),
        std::make_unique<ManagerSettingsHost>(m_coreModuleManager, m_uiPluginManager,
                                              m_packageCoordinator),
        this);
    connect(m_uiPluginManager, &UIPluginManager::uiModulesChanged,
            m_settings, &SettingsService::onAppsChanged);
    // Both managers can change the core modules; Qt coalesces the repaints.
    connect(m_uiPluginManager, &UIPluginManager::coreModulesChanged,
            m_settings, &SettingsService::onModulesChanged);
    connect(m_coreModuleManager, &CoreModuleManager::coreModulesChanged,
            m_settings, &SettingsService::onModulesChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::downloadSourceChanged,
           m_settings,           &SettingsService::downloadSourceChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::repositoriesChanged,
           m_settings,           &SettingsService::repositoriesChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::repositoriesLoadingChanged,
           m_settings,           &SettingsService::repositoriesLoadingChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::trustedPublishersChanged,
           m_settings,           &SettingsService::trustedPublishersChanged);
    connect(m_packageCoordinator, &PackageCoordinator::repositoryOperationCompleted, m_settings,
            [settings = m_settings](const QString& operation, const QString& url,
                                    bool success, const QString& error) {
                if (operation == QLatin1String("setDownloadSource"))
                    settings->onDownloadSourceAnswered(success, error);
                else
                    settings->onRepositoryAnswered(operation, url, success, error);
            });
    connect(m_packageCoordinator, &PackageCoordinator::trustedPublisherChangeFailed, m_settings,
            [settings = m_settings](const QString&, const QString& message) {
                settings->onTrustedPublisherChangeFailed(message);
            });

    wireFrame();

    m_home = new HomeService(m_hostProfile.packageCatalog,
                             std::make_unique<BackendHomeHost>(this, m_uiPluginManager, m_frame),
                             this);
    reemit(this, &MainUIBackend::appsLoadingChanged, m_home, &HomeService::catalogLoadingChanged);
    reemit(m_uiPluginManager, &UIPluginManager::launcherAppsChanged,
           m_home, &HomeService::installedAppsChanged);
    reemit(m_uiPluginManager, &UIPluginManager::recentAppsChanged,
           m_home, &HomeService::recentAppsChanged);
    reemit(m_uiPluginManager, &UIPluginManager::recentlyClosedAppsChanged,
           m_home, &HomeService::recentlyClosedAppsChanged);

    // Bridges become intent-capable from here on. PluginLoader attaches each
    // ui_qml app's bridge as it loads, before its QML runs.
    m_uiPluginManager->setIntentAdapter(m_intentAdapter);

    m_intentPresenter = new UIPluginPresenter(m_uiPluginManager, m_frame, this);
    m_intentPresenter->setDialogProbe([this]() { return m_overlayActive; });
    m_intentBroker->setPresenter(m_intentPresenter);
    wireIntents();
    if (m_intentsHost) wireIntentsModule();

    // Forward manager signals into our own signals of the same name. QML
    // binds to these; by funneling through the facade we keep a stable
    // surface regardless of which manager emitted them.
    reemit(m_uiPluginManager, &UIPluginManager::packageInstallFailedNotice,
           this,              &MainUIBackend::installFailureNoticeRequested);
    reemit(m_uiPluginManager, &UIPluginManager::pluginLoadFailedNotice,
           this,              &MainUIBackend::loadFailureNoticeRequested);
    reemit(m_uiPluginManager, &UIPluginManager::missingDepsPopupRequested,
           this,              &MainUIBackend::missingDepsPopupRequested);
    reemit(m_uiPluginManager, &UIPluginManager::unloadCascadeConfirmationRequested,
           this,              &MainUIBackend::unloadCascadeConfirmationRequested);

    // Forward PackageCoordinator dialog signals. One uninstallPlanRequested
    // serves one package or several — see buildPlanPayload.
    reemit(m_packageCoordinator, &PackageCoordinator::uninstallPlanRequested,
           this,             &MainUIBackend::uninstallPlanRequested);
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
            m_frame, [frame = m_frame](const QString& name) { frame->open(name); },
            Qt::QueuedConnection);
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

    // Pure re-emits so QML binding to backend.*
    reemit(m_packageCoordinator, &PackageCoordinator::installTrustUpdated,
           this,             &MainUIBackend::installTrustUpdated);
    reemit(m_packageCoordinator, &PackageCoordinator::installRefused,
           this,             &MainUIBackend::installFailureNoticeRequested);
    connect(m_packageCoordinator, &PackageCoordinator::builtInCopySetAside,
            this,             &MainUIBackend::noticeBuiltInCopy);
    connect(m_coreModuleManager,  &CoreModuleManager::builtInCopySetAside,
            this,             &MainUIBackend::noticeBuiltInCopy);
    reemit(m_packageCoordinator, &PackageCoordinator::onboardingRequiredChanged,
           this,             &MainUIBackend::onboardingRequiredChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::storageStateChanged,
           this,             &MainUIBackend::storageStateChanged);
    reemit(m_packageCoordinator, &PackageCoordinator::appsLoadingChanged,
           this,             &MainUIBackend::appsLoadingChanged);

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

// The services first: their hosts read the managers, which emit as they go.
MainUIBackend::~MainUIBackend()
{
    delete m_home;
    delete m_settings;
    delete m_frame;
}

// The frame's service, told what happens to each app's view. The shell has a
// view before its row arrives, and keeps it until its row has gone.
void MainUIBackend::wireFrame()
{
    const QString kind = LogosBasecampBuildInfo::isDevPortableBuild() ? QStringLiteral("devPortable")
                       : LogosBasecampBuildInfo::isPortableBuild()  ? QStringLiteral("portable")
                                                                    : QStringLiteral("dev");
    const QVariantMap build{{QStringLiteral("version"), LogosBasecampBuildInfo::version()},
                            {QStringLiteral("kind"), kind},
                            {QStringLiteral("standalone"), m_hostProfile.devHost},
                            {QStringLiteral("mocked"), isMockBackend()}};
    m_frame = new FrameService(m_hostProfile.availableSections(), build,
                               std::make_unique<BackendFrameHost>(this, m_uiPluginManager), this);
    // The open apps, for a shell that reopens them at start: not in standalone
    // mode, nor beside another instance (LOGOS_NEW_INSTANCE=1), whose they are.
    if (!m_hostProfile.devHost && qEnvironmentVariableIntValue("LOGOS_NEW_INSTANCE") != 1)
        m_frame->keepOpenApps(std::make_unique<OpenAppsStore>(
            LogosBasecampPaths::baseDirectory() + QStringLiteral("/open-apps.ini")));

    // Received by the frame, so nothing reaches it once it has gone.
    connect(m_uiPluginManager, &UIPluginManager::pluginWindowRequested, m_frame,
            [this](QWidget* widget, const QString& name) {
                // A new view of an open app: its old row goes before its old view.
                m_frame->appGoing(name);
                emit pluginWindowRequested(widget, name);
                m_frame->appOpened(name);
            });
    connect(m_uiPluginManager, &UIPluginManager::pluginWindowRemoveRequested, m_frame,
            [this](QWidget* widget, const QString& name) {
                m_frame->appClosed(name);
                emit pluginWindowRemoveRequested(widget);
            });
    connect(m_uiPluginManager, &UIPluginManager::appBackendStopped, m_frame,
            [frame = m_frame](const QString& name, QWidget*) { frame->appStopped(name); });
    onAppNotComing(m_uiPluginManager, m_frame, frameStillLoading(m_frame),
                   [frame = m_frame](const QString& name) { frame->appFailed(name); });
    connect(m_uiPluginManager, &UIPluginManager::presentAppRequested,
            m_frame, &FrameService::present);
    connect(m_uiPluginManager, &UIPluginManager::startupAppsOpened,
            m_frame, &FrameService::startWith);

    reemit(m_uiPluginManager, &UIPluginManager::launcherAppsChanged,
           m_frame,           &FrameService::launcherAppsChanged);
    reemit(m_uiPluginManager, &UIPluginManager::loadingModulesChanged,
           m_frame,           &FrameService::loadingAppsChanged);
}

QAbstractItemModel* MainUIBackend::appsModel() const
{
    return m_appsModel;
}

void MainUIBackend::beginShutdown()
{
    if (m_frame) m_frame->stopKeepingOpenApps();   // the apps closing now stay open ones
    if (m_intentsHost) m_intentsHost->shutdown();   // modules stopping now stay stopped
    if (m_uiPluginManager) {
        m_uiPluginManager->shutdown();
    }
}

QObject* MainUIBackend::settings() const { return m_settings; }
QObject* MainUIBackend::home() const { return m_home; }
QObject* MainUIBackend::frame() const { return m_frame; }

// --- Manager delegations ---------------------------------------------------
//
// Each slot is a one-liner routing to the right manager.

// UIPluginManager — UI plugin widget lifecycle + local unload cascade.
void MainUIBackend::loadUiModule(const QString& n)            { m_uiPluginManager->loadUiModule(n); }
void MainUIBackend::unloadUiModule(const QString& n)          { m_uiPluginManager->unloadUiModule(n); }
void MainUIBackend::restartUiModule(const QString& n)         { m_uiPluginManager->restartUiModule(n); }
void MainUIBackend::confirmUnloadCascade(const QString& n)    { m_uiPluginManager->confirmUnloadCascade(n); }
void MainUIBackend::setOverlayActive(bool active)             { m_overlayActive = active; }

// PackageCoordinator — package_manager IPC and package-lifecycle cascade.
void MainUIBackend::wireIntents()
{
    // Registry rebuilds follow the UI-plugin metadata cache, which
    // PackageCoordinator already keeps fresh on every install/uninstall via its
    // event subscriptions (100 ms debounce) and on refresh(). Label and icon
    // are injected as callables so the chooser can never disagree with the
    // sidebar about what an app is called or what it looks like.
    connect(m_uiPluginManager, &UIPluginManager::uiPluginMetadataChanged,
            this, &MainUIBackend::rebuildIntentRegistry);

    // Activation queue drains. appReady is the success edge; every way an app
    // won't come is a failure edge. Without one, a request sits for the full
    // activation deadline: behind a missing-deps dialog, or for an app whose
    // load another replaced while both waited for the installed packages.
    connect(m_uiPluginManager, &UIPluginManager::appReady,
            m_intentBroker, &IntentBroker::onAppReady);
    onAppNotComing(m_uiPluginManager, this, frameStillLoading(m_frame),
                   [this](const QString& name) { m_intentBroker->onAppUnavailable(name); });
    connect(m_uiPluginManager, &UIPluginManager::appBackendStopped,
            this, [this](const QString& name, QWidget*) {
                m_intentBroker->onAppUnavailable(name);
                m_confirmations->requesterGone(name);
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
                requestIntentChooser(dispatchId, intent, requesterName, providers);
            return receivers;
        },
        [this](const QString& dispatchId) {
            withdrawIntentChooser(dispatchId);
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
    // QML-facing signal: zero means nothing in NavigationIntents.qml is
    // listening, and the broker must turn that into a timeout rather than
    // waiting forever on a handler that does not exist.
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
                answerShellIntent(requestId, ok, data, error,
                                  [this, requestId, ok, data, heard = std::move(heard)](bool taken) {
                                      m_confirmations->answered(requestId, ok && taken, data);
                                      if (heard) heard(taken);
                                  });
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
    // With intents_module, links go through it alone, as the link requester.
    if (m_intentsHost) {
        m_linkRequests->setSubmitter([this](const QString& requestId, const QString& intent,
                                            const QVariantMap& params) {
            QPointer<LinkRequestCoordinator> links(m_linkRequests);
            // A refusal comes back as a `failed` result, like any other.
            m_intentsHost->shellRequest(intent, params, /*asLink=*/true,
                [this, links, requestId, intent](const QVariantMap& envelope) {
                    // Nothing installed publishes it to the web; a package not installed yet may.
                    if (envelope.value(QStringLiteral("error")).toString() == QStringLiteral("not_declared")
                        && m_intentRegistry) {
                        const QStringList candidates = m_intentRegistry->installableFor(
                            LinkRequestCoordinator::requesterName(), intent);
                        if (!candidates.isEmpty()) m_intentInstaller->offerInstall(intent, candidates);
                    }
                    if (links) links->resultArrived(requestId, envelope);
                });
            return true;
        });
    }

    wireLinkInstall();

    rebuildIntentRegistry();
    m_intentRegistryBootstrapped = true;
}

// ── Links that add a repository and install apps ────────────────────────────
//
// #626. The flow is LinkInstallFlow's; this is
// what it may ask of Basecamp, every member a call that already exists.
void MainUIBackend::wireLinkInstall()
{
    if (!m_hostProfile.packageCatalog || !m_packageCoordinator) return;   // nothing to install from

    m_linkNetwork = new QNetworkAccessManager(this);
    LinkInstallFlow::Host host;
    host.fetch = [this](const QUrl& url, qint64 maxBytes, LinkFetch::Done done) {
        LinkFetch::get(m_linkNetwork, url, maxBytes, 20 * 1000, std::move(done));
    };
    host.whenReady = [this](std::function<void()> then) {
        m_packageCoordinator->whenCatalogLoaded(std::move(then));
    };
    host.repositories = [this]() { return m_packageCoordinator->repositories(); };
    host.installedVersion = [this](const QString& name) {
        return m_packageCoordinator->installedVersionOf(name);
    };
    host.installedIcon = [this](const QString& name) {
        return m_uiPluginManager ? m_uiPluginManager->pluginIconUrl(name) : QString();
    };
    host.judge = [this](const QVariantMap& plans, std::function<void(const QVariantMap&)> done) {
        m_packageCoordinator->judgeLinkApps(plans, std::move(done));
    };
    // One repository change, answered by its repositoryOperationCompleted.
    const auto change = [this](const QString& operation, const QString& url,
                               std::function<void()> ask,
                               std::function<void(bool, const QString&)> done) {
        auto connection = std::make_shared<QMetaObject::Connection>();
        auto answered = std::make_shared<bool>(false);
        auto finish = [connection, answered, done](bool ok, const QString& error) {
            if (*answered) return;
            *answered = true;
            QObject::disconnect(*connection);
            done(ok, error);
        };
        *connection = connect(m_packageCoordinator, &PackageCoordinator::repositoryOperationCompleted, this,
            [operation, url, finish](const QString& op, const QString& changed, bool ok, const QString& error) {
                if (op != operation
                    || LinkInstallFlow::normalizedRepositoryUrl(changed) != url) return;
                finish(ok, error);
            });
        QTimer::singleShot(60 * 1000, this, [finish]() { finish(false, tr("It took too long.")); });
        ask();
    };
    host.addRepository = [this, change](const QString& url, std::function<void(bool, const QString&)> done) {
        change(QStringLiteral("add"), url, [this, url]() { m_packageCoordinator->addRepository(url); },
               std::move(done));
    };
    host.enableRepository = [this, change](const QString& url, std::function<void(bool, const QString&)> done) {
        change(QStringLiteral("setEnabled"), url,
               [this, url]() { m_packageCoordinator->setRepositoryEnabled(url, true); }, std::move(done));
    };
    // Basecamp's own catalog, polled: it is rebuilt on the downloader's
    // catalogChanged after the add, and asked again once if that is slow.
    host.awaitCatalog = [this](const QString& url, const QStringList& names,
                               std::function<void(const QStringList&)> done) {
        auto ticks = std::make_shared<int>(0);
        auto timer = new QTimer(this);
        timer->setInterval(500);
        connect(timer, &QTimer::timeout, this, [this, timer, ticks, url, names, done]() {
            QStringList listed;
            for (const QString& n : names)
                if (m_packageCoordinator->catalogLists(url, n)) listed.append(n);
            ++*ticks;
            if (*ticks == 20 && listed.size() < names.size()) m_packageCoordinator->refreshCatalogs();
            if (listed.size() == names.size() || *ticks >= 120) {
                timer->stop();
                timer->deleteLater();
                done(listed);
            }
        });
        timer->start();
    };
    host.approve = [this](const QString& url, const QStringList& names) {
        m_packageCoordinator->approveFromLink(url, names);
    };
    host.handOff = [this](const QString& url, const QStringList& names,
                          std::function<void(bool, const QString&, const QVariantList&)> done) {
        if (!m_intentsHost) {
            done(false, tr("intents_module isn't running"), {});
            return;
        }
        // A list, not a QStringList: the payload rules take only the former.
        QVariantList list;
        for (const QString& n : names) list.append(n);
        const QVariantMap params{{QStringLiteral("name"), names.first()},
                                 {QStringLiteral("repositoryUrl"), url},
                                 {QStringLiteral("names"), list}};
        // App Manager answers when the batch is over, with {results} (its
        // metadata.json declares it); a refusal at once, without.
        m_intentsHost->shellRequest(QStringLiteral("apps.install"), params, /*asLink=*/false,
            [done](const QVariantMap& envelope) {
                const bool ok = envelope.value(QStringLiteral("ok")).toBool();
                done(ok, ok ? QString() : envelope.value(QStringLiteral("error")).toString(),
                     envelope.value(QStringLiteral("data")).toMap().value(QStringLiteral("results")).toList());
            });
    };
    host.showApps = [this]() { setCurrentActiveSectionIndex(ShellSection::AppManager); };
    host.openApp = [this](const QString& name) { m_packageCoordinator->openApp(name, {}, true); };

    m_linkInstall = new LinkInstallFlow(std::move(host), this);
    reemit(m_linkInstall, &LinkInstallFlow::stateChanged, this, &MainUIBackend::linkInstallChanged);
    // What Basecamp sees of the installs, for the dialog's progress.
    connect(m_packageCoordinator, &PackageCoordinator::packageDownloadProgress,
            m_linkInstall, &LinkInstallFlow::packageProgress);
    connect(m_packageCoordinator, &PackageCoordinator::installedPackagesRead,
            m_linkInstall, [this]() { m_linkInstall->installedChanged(); });
    if (m_uiPluginManager)
        connect(m_uiPluginManager, &UIPluginManager::uiModulesChanged,
                m_linkInstall, &LinkInstallFlow::installedChanged);
    // Installs that ended with the dialog hidden: a toast says how.
    reemit(m_linkInstall, &LinkInstallFlow::notice, this, &MainUIBackend::linkInstallNotice);
    m_linkRequests->setAddAndInstallHandler([this](const QString& repository, const QStringList& apps) {
        return m_linkInstall->start(repository, apps) ? QString() : m_linkInstall->refusal();
    });
}

QVariantMap MainUIBackend::linkInstall() const
{
    return m_linkInstall ? m_linkInstall->state() : QVariantMap{{QStringLiteral("phase"), QStringLiteral("idle")}};
}

bool MainUIBackend::confirmLinkInstall(const QStringList& names)
{
    return m_linkInstall && m_linkInstall->confirm(names);
}

void MainUIBackend::dismissLinkInstall()
{
    if (m_linkInstall) m_linkInstall->cancel();
}

bool MainUIBackend::openLinkInstallApp(const QString& name)
{
    return m_linkInstall && m_linkInstall->openApp(name);
}

void MainUIBackend::showApplicationsFromLink()
{
    if (m_linkInstall) m_linkInstall->showApplications();
}

void MainUIBackend::retryLinkInstall()
{
    if (m_linkInstall) m_linkInstall->retry();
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
    // NavigationIntents' connections, and these dialogs live in the separate
    // OverlayDialogs widget.
    // Also serviced in C++ rather than the QML relay: it takes a
    // parameter, has to decide whether the named app is installed, and
    // must answer on a timing floor. A `case` in NavigationIntents' switch
    // could do none of that.
    if (intent == kAppLaunchIntent)
        return beginAppLaunch(dispatchId, params);

    // One approved change at a time, whichever app asks (ConfirmationQueue).
    if (kPackageConfirmIntents.contains(intent)) {
        if (!m_packageCoordinator) return 0;
        m_confirmations->submit({dispatchId, intent, params, requesterName});
        return 1;
    }
    const int receivers =
        this->receivers(SIGNAL(shellIntentRequested(QString, QString, QVariantMap, QString)));
    if (receivers > 0)
        emit shellIntentRequested(dispatchId, intent, params, requesterName);
    return receivers;
}

void MainUIBackend::wireIntentsModule()
{
    if (!m_intentsHost->isClaimed()) return;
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

    // Pulled from the event loop, never from inside the event's callback.
    if (LogosAPIClient* client = m_logosAPI->getClient(QStringLiteral("intents_module"))) {
        client->onEventWhenAvailable(
            QStringLiteral("intents_module"), QStringLiteral("work_available"),
            [host = QPointer<IntentsModuleHost>(m_intentsHost)](const QString&, const QVariantList&) {
                if (host) QMetaObject::invokeMethod(host, &IntentsModuleHost::pullWork, Qt::QueuedConnection);
            });
    }
    // What was asked before anyone listened.
    QMetaObject::invokeMethod(m_intentsHost, &IntentsModuleHost::pullWork, Qt::QueuedConnection);

    connect(m_intentsHost, &IntentsModuleHost::chooserRequested, this,
            [this](const QString& id, const QString& intent, const QString& requester,
                   const QVariantList& providers) {
                requestIntentChooser(id, intent, requester, providers);
            });
    connect(m_intentsHost, &IntentsModuleHost::chooserDismissed,
            this, &MainUIBackend::withdrawIntentChooser);
    connect(m_intentsHost, &IntentsModuleHost::shellDeliveryEnded, this,
            [this](const QString& id) {
                if (m_packageCoordinator) m_packageCoordinator->shellIntentEnded(id);
                m_confirmations->withdrawn(id);
            });
    // Someone else may hold it now: it does not keep running.
    connect(m_intentsHost, &IntentsModuleHost::presenterRoleLost, this, [this]() {
        qWarning() << "intents_module could not be claimed again; unloading it";
        m_coreModuleManager->unloadModule(QStringLiteral("intents_module"));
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
    onAppNotComing(m_uiPluginManager, this, frameStillLoading(m_frame),
                   [this](const QString& name) { m_intentsHost->appLoadFailed(name); });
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
    if (!m_intentsHost->takeReload(
            m_coreModuleManager->loadedModules().contains(QStringLiteral("intents_module"))))
        return;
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
        for (const QJsonValue& v : QJsonDocument::fromJson(m_core->modulesInfoJson().toUtf8()).array()) {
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

    // A remembered choice goes once its provider is installed and no longer
    // declares the intent (#612); one whose provider is missing stays.
    m_intentChoices->dropUndeclared([this](const QString& provider) { return providesNow(provider); });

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
    if (m_intentRegistryBootstrapped && m_linkRequests)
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

    if (m_intentsHost && m_intentsHost->ownsShellDelivery(requestId))
        return m_intentsHost->respondShell(requestId, ok, flat, error, std::move(heard));
    const bool taken = m_intentBroker && m_shellEndpoint
        && m_intentBroker->submitResponse(m_shellEndpoint.get(), requestId, ok, flat, error);
    if (heard) heard(taken);
    return taken;
}

void MainUIBackend::resolveIntentChooser(const QString& dispatchId,
                                         const QString& providerName,
                                         const QString& remember)
{
    const ChooserAsk ask = m_chooserAsks.take(dispatchId);
    // Kept only for the apps the person was shown: either one changing while
    // the chooser was open (an install finishing, a name taken back) keeps
    // nothing. The request goes to the provider either way.
    if (!ask.intent.isEmpty() && canRememberIntentChoice(ask.requester)
        && (remember == QLatin1String("app") || remember == QLatin1String("any"))
        && !m_intentChoices->remember(ask.intent,
                                      remember == QLatin1String("any") ? IntentChoices::kAnyApp
                                                                       : ask.requester,
                                      providerName,
                                      IntentChoices::stillWhoTheyWere(ask.parties, intentPartyIdentity())))
        qWarning().noquote() << "Intents: not remembering" << providerName << "for" << ask.intent
                             << "from" << ask.requester
                             << "- who one of them is isn't known, or changed while the chooser was open";
    routeIntentChoice(dispatchId, providerName);
}

bool MainUIBackend::routeIntentChoice(const QString& dispatchId, const QString& providerName)
{
    if (m_intentsHost && m_intentsHost->ownsChoice(dispatchId))
        return m_intentsHost->choose(dispatchId, providerName);
    return m_intentBroker && m_intentBroker->resolveChooser(dispatchId, providerName);
}

void MainUIBackend::cancelIntentChooser(const QString& dispatchId)
{
    m_chooserAsks.remove(dispatchId);
    if (m_intentsHost && m_intentsHost->ownsChoice(dispatchId))
        m_intentsHost->cancelChoice(dispatchId);
    else if (m_intentBroker)
        m_intentBroker->cancelChooser(dispatchId);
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

void MainUIBackend::showPackageDetails(const QString& packageName, const QString& repositoryUrl)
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
    QVariantMap params{{QStringLiteral("name"), packageName}};
    // Two repositories can list it: the one its tile came from.
    if (!repositoryUrl.isEmpty()) params.insert(QStringLiteral("repositoryUrl"), repositoryUrl);
    QPointer<MainUIBackend> self(this);
    askInstallerApp(QStringLiteral("packages.show"), params,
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
        if (self) self->m_frame->goTo(ShellSection::AppManager);
    });
}

void MainUIBackend::requestPackageInstall(const QString& packageName, const QString& repositoryUrl)
{
    if (packageName.isEmpty()) return;
    QVariantMap params{{QStringLiteral("name"), packageName}};
    if (!repositoryUrl.isEmpty()) params.insert(QStringLiteral("repositoryUrl"), repositoryUrl);
    QPointer<MainUIBackend> self(this);
    askInstallerApp(QStringLiteral("packages.install"), params, [self]() {
        if (self) self->m_frame->goTo(ShellSection::PackageManager);
    });
}

void MainUIBackend::searchApps(const QString& query)
{
    m_frame->goTo(ShellSection::AppManager);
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
        intent, params, /*asLink=*/false,
        [fallBack](const QVariantMap& result) {
            const QString error = result.value(QStringLiteral("error")).toString();
            if (error == QLatin1String("unavailable") || error == QLatin1String("failed")) fallBack();
        });
}

void MainUIBackend::intentChooserClosed(const QString& dispatchId)
{
    m_chooserQueue->closed(dispatchId);
}

// ── Remembered choices (#612) ───────────────────────────────────────────────

void MainUIBackend::requestIntentChooser(const QString& id, const QString& intent,
                                         const QString& requester, const QVariantList& providers)
{
    QStringList offered;
    for (const QVariant& provider : providers)
        offered.append(provider.toMap().value(QStringLiteral("moduleName")).toString());
    const QString remembered = canRememberIntentChoice(requester)
        ? m_intentChoices->providerFor(intent, requester, offered, intentPartyIdentity()) : QString();
    if (remembered.isEmpty()) {
        m_chooserAsks.insert(id, {intent, requester});
        m_chooserQueue->request({id, intent, requester, providers});
        return;
    }
    // Answered as the person said to, and said so every time: switching apps
    // without a click is dramatic even when approved before. A provider with
    // no screen (a core module) is named too: nothing else would show that the
    // request went to it. Only once it did: a requester that gave up meanwhile
    // sent nothing anywhere.
    const bool shown = remembered == kShellName
        || (m_uiPluginManager && m_uiPluginManager->uiPluginMetadataSnapshot().contains(remembered));
    const QString providerLabel = displayNameFor(remembered);
    const QString requesterLabel = displayNameFor(requester);
    // Not from inside the broker's present() call.
    QMetaObject::invokeMethod(this, [this, id, remembered, intent, providerLabel, requesterLabel, shown]() {
        if (routeIntentChoice(id, remembered))
            emit intentSwitched(providerLabel, intent, requesterLabel, shown);
    }, Qt::QueuedConnection);
}

void MainUIBackend::withdrawIntentChooser(const QString& id)
{
    m_chooserAsks.remove(id);
    m_chooserQueue->withdraw(id);
}

// What `provider` declares in what is installed now: an app's own
// metadata.json (the QML path) with its backend's (intents_module's), or a
// core module's. nullopt when it isn't installed, or a file can't be read:
// caught mid-update, which must not cost it its remembered choices.
std::optional<QStringList> MainUIBackend::providesNow(const QString& provider) const
{
    if (provider == kShellName || !m_uiPluginManager) return std::nullopt;
    QStringList dirs;
    const QMap<QString, QVariantMap> plugins = m_uiPluginManager->uiPluginMetadataSnapshot();
    if (plugins.contains(provider)) {
        const QString installDir = plugins.value(provider).value(QStringLiteral("installDir")).toString();
        dirs.append(installDir);
        const QString backend = m_uiPluginManager->backendOfApp(provider);
        if (!backend.isEmpty()) dirs.append(QDir(installDir).filePath(backend));
    } else if (m_core) {
        for (const QJsonValue& v : QJsonDocument::fromJson(m_core->modulesInfoJson().toUtf8()).array()) {
            const QJsonObject module = v.toObject();
            if (module.value(QStringLiteral("name")).toString() != provider) continue;
            const QFileInfo path(module.value(QStringLiteral("path")).toString());
            dirs.append(path.isDir() ? path.absoluteFilePath() : path.absolutePath());
            break;
        }
    }
    if (dirs.isEmpty()) return std::nullopt;
    QStringList declared;
    for (const QString& dir : dirs) {
        const std::optional<QStringList> provides = IntentRegistry::providesIn(dir);
        if (!provides) return std::nullopt;
        declared += *provides;
    }
    return declared;
}

// Who an app or module is beyond its name, for a remembered choice: its
// publisher, or its exact build (PackageCoordinator::installedIdentity()).
// Basecamp itself is the shell's name, which no package may take.
std::function<QString(const QString&)> MainUIBackend::intentPartyIdentity() const
{
    return [this](const QString& name) -> QString {
        if (name == kShellName) return QStringLiteral("basecamp");
        return m_packageCoordinator ? m_packageCoordinator->installedIdentity(name) : QString();
    };
}

bool MainUIBackend::canRememberIntentChoice(const QString& requesterName) const
{
    // A link's request is a web page's doing, and an app nobody can tell from
    // another package under its name can't be held to "this app".
    return !requesterName.isEmpty()
        && !(m_intentRegistry && m_intentRegistry->isLinkRequester(requesterName))
        && !intentPartyIdentity()(requesterName).isEmpty();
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
    if (appName.isEmpty() || !m_appsModel || !m_packageCoordinator)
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
                                  const QVariantMap& params)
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
    // A name nothing knows fails to load and says so, and the frame gives the
    // front back (FrameService::appFailed), so trying first and asking
    // questions after is both simpler and strictly harder to break.
    const bool known = m_uiPluginManager
                    && m_uiPluginManager->uiPluginMetadataSnapshot().contains(appName);

    const int appSection = m_uiPluginManager ? m_uiPluginManager->sectionOfApp(appName) : -1;
    if (appSection >= 0) {
        m_frame->goTo(appSection);
    } else if (!appName.isEmpty() && m_intentPresenter) {
        m_intentPresenter->ensureAppLoaded(appName);
        m_intentPresenter->presentApp(appName);

        if (!known)
            offerInstallForUnknownApp(appName);
    }

    constexpr int kLaunchAnswerFloorMs = 400;
    QTimer::singleShot(kLaunchAnswerFloorMs, this, [this, dispatchId]() {
        respondToShellIntent(dispatchId, true, QVariant(), QString());
    });

    return 1;
}

void MainUIBackend::showPackageDetailsFallback(const QString&)
{
    // No Package Manager to ask: intents_module, the only way it answers, is
    // not running. Its section still does something rather than nothing.
    m_frame->goTo(ShellSection::PackageManager);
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
void MainUIBackend::confirmUninstallCascade(const QString& n, const QStringList& optionalNames, const QVariantMap& optionalVersionPins, bool trustPublishers) { m_packageCoordinator->confirmUninstallCascade(n, optionalNames, optionalVersionPins, trustPublishers); }
void MainUIBackend::confirmUninstallMultiCascade(const QStringList& names) { m_packageCoordinator->confirmUninstallMultiCascade(names); }
void MainUIBackend::cancelMultiUninstall(const QStringList& names)         { m_packageCoordinator->cancelMultiUninstall(names); }
void MainUIBackend::refreshOptionalPreview(const QString& n, const QVariantMap& selection,
                                            const QVariantMap& optionalPins)
{ m_packageCoordinator->refreshOptionalPreview(n, selection, optionalPins); }
void MainUIBackend::confirmInstallGate(const QString& n, const QStringList& optionalNames, const QVariantMap& optionalVersionPins, bool trustPublishers) { m_packageCoordinator->confirmInstallGate(n, optionalNames, optionalVersionPins, trustPublishers); }
void MainUIBackend::cancelInstallGate(const QString& n)       { m_packageCoordinator->cancelInstallGate(n); }
void MainUIBackend::openApp(const QString& name, const QString& repositoryUrl, bool allowFastLaunch)
{ m_packageCoordinator->openApp(name, repositoryUrl, allowFastLaunch); }

// cancelPendingAction is the one slot that doesn't route to a single manager:
// a pending action lives on either UIPluginManager (local unload cascade) or
// PackageCoordinator (uninstall/upgrade cascade) but not both. Fan out to both —
// the un-involved manager no-ops on name-mismatch. This preserves the QML
// contract (single `backend.cancelPendingAction(name)` call for either dialog).
void MainUIBackend::cancelPendingAction(const QString& n) {
    m_uiPluginManager->cancelUnloadCascade(n);
    m_packageCoordinator->cancelPendingAction(n);
}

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

void MainUIBackend::requestCatalog()                                       { m_packageCoordinator->requestCatalog(); }
void MainUIBackend::chooseOnboardingSource(const QString& source)          { m_packageCoordinator->chooseOnboardingSource(source); }
void MainUIBackend::completeOnboarding()                                    { m_packageCoordinator->completeOnboarding(); }
void MainUIBackend::retryStorage()                                         { m_packageCoordinator->retryStorage(); }

// Read the environment rather than a compile-time flag.
bool         MainUIBackend::isMockBackend() const
{
    return qEnvironmentVariableIsSet("LOGOS_MOCK_FIXTURE");
}


void MainUIBackend::setLinkRaiseHandler(std::function<void()> raise)
{
    if (m_linkRequests)
        m_linkRequests->setRaiseHandler(std::move(raise));
}

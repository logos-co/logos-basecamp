#pragma once

#include <functional>
#include <memory>
#include <optional>

#include <QAbstractItemModel>
#include "ICoreRuntime.h"
#include "utils/HostProfile.h"

#include <QObject>
#include <QHash>
#include <QSet>
#include <QVariantList>
#include <QVariantMap>
#include <QStringList>
#include "logos_api.h"

class AppsModel;
class CoreModuleManager;
class PackageCoordinator;
class QWidget;
class UIPluginManager;
class IntentRegistry;
class IntentBroker;
class LinkRequestCoordinator;
class LinkInstallFlow;
class LinkInstallHost;
class IntentBridgeAdapter;
class UIPluginPresenter;
class IntentsModuleHost;
class IntentChooserQueue;
class ConfirmationQueue;
class ShellIntentEndpoint;
class ShellIntentChooser;
class IntentChoices;
class ShellIntentInstaller;
class SettingsService;
class HomeService;
class FrameService;



// MainUIBackend — thin QML-facing facade.
//
// Owns three managers as Qt children:
//   * CoreModuleManager — wraps the logos_core_* C API and the stats timer.
//   * UIPluginManager   — UI-plugin widget lifecycle, app launcher, local
//                         unload-cascade confirmation.
//   * PackageCoordinator    — every `package_manager` LogosAPI module interaction
//                         (install/uninstall/upgrade flows, install-confirm
//                         dialog, uninstall-cascade dialog, package-state
//                         caches).
//
// Construction order: CoreModuleManager → UIPluginManager → PackageCoordinator.
// CoreModuleManager must exist first because UIPluginManager's ctor takes it.
// UIPluginManager must exist before PackageCoordinator because PackageCoordinator's
// ctor takes it (for cascade cooperation — checking loaded state, tearing
// down UI widgets). PackageCoordinator is then injected into UIPluginManager via
// setPackageCoordinator so UIPluginManager can query installType / missing-deps
// for its uiModules() / launcherApps() builders. Qt deletes children in the
// order they were made, so the destructor deletes the services first: their
// hosts read the managers, and they still emit as they go.
//
// Everything the QML layer calls (`backend.requestCatalog()`, etc.) is a
// one-line delegation into one of the three managers. Signals from the
// managers that QML cares about (`uninstallPlanRequested`, …) are re-emitted
// here via signal-to-signal connects. Settings' part lives on `settings`
// (SettingsService), Home's on `home` (HomeService), the frame's — the open
// apps, the one in front, the section shown — on `frame` (FrameService).
class MainUIBackend : public QObject {
    Q_OBJECT

    // AppsModel — catalog rows + installed state. QML views bind directly.
    // Lifetime is tied to MainUIBackend; the pointer is stable across the
    // app's life. QAbstractItemModel*, so the shell needn't name AppsModel.
    Q_PROPERTY(QAbstractItemModel* appsModel READ appsModel CONSTANT)

    // Settings' part of Basecamp's API (SettingsService).
    Q_PROPERTY(QObject* settings READ settings CONSTANT)
    // Home's part (HomeService): the Welcome page's, or any shell's home screen.
    Q_PROPERTY(QObject* home READ home CONSTANT)
    // The frame's part (FrameService): what a shell's frame draws.
    Q_PROPERTY(QObject* frame READ frame CONSTANT)
    // A link's "add this repository and install these apps", for its dialog
    // (LinkInstallFlow::state()): phase, repository, apps, progress, ...
    Q_PROPERTY(QVariantMap linkInstall READ linkInstall NOTIFY linkInstallChanged)

    Q_PROPERTY(bool onboardingRequired READ onboardingRequired NOTIFY onboardingRequiredChanged)
    Q_PROPERTY(bool online READ online NOTIFY onlineChanged)
    Q_PROPERTY(QString storageState READ storageState NOTIFY storageStateChanged)
    Q_PROPERTY(QString storageError READ storageError NOTIFY storageStateChanged)

    // True until the first catalog fetch has finished.
    Q_PROPERTY(bool appsLoading READ appsLoading NOTIFY appsLoadingChanged)

public:
    // `intentsHost`: intents_module's presenter, already claimed; this takes it.
    explicit MainUIBackend(LogosAPI* logosAPI = nullptr,
                           ICoreRuntime* core = nullptr,
                           const LogosBasecamp::HostProfile& hostProfile = {},
                           IntentsModuleHost* intentsHost = nullptr,
                           QObject* parent = nullptr);

    // Tears down the UI-plugin layer while the shell that hosts those widgets
    // is still alive. Window calls this as step 1 of its ordered teardown; see
    // ~Window. Idempotent, and safe to skip — ~UIPluginManager still covers it.
    void beginShutdown();
    ~MainUIBackend() override;

    // Serving fixture data (LOGOS_MOCK_FIXTURE): the sidebar says so (the
    // frame's `build.mocked`), so nobody mistakes it for a working build.
    bool isMockBackend() const;

    bool onboardingRequired() const;
    bool online() const;
    QString storageState() const;
    QString storageError() const;
    bool appsLoading() const;

    // Accessors for C++ coordination code (WorkspaceArea etc.) that needs
    // a handle to the managers directly. QML goes through the delegating
    // slots/signals.
    CoreModuleManager* coreModuleManager() const { return m_coreModuleManager; }
    UIPluginManager*   uiPluginManager()   const { return m_uiPluginManager; }
    PackageCoordinator*    packageCoordinator()    const { return m_packageCoordinator; }
    // Base-typed on purpose — see the Q_PROPERTY comments above. Internal
    // code uses the concrete members directly and does not go through these.
    //
    // Defined out of line: AppsModel is only forward-declared here, so the
    // derived-to-base conversion needs the definition, and pulling AppsModel.h
    // into this header would push it into every TU that includes it.
    QAbstractItemModel* appsModel() const;
    QObject* settings() const;
    QObject* home() const;
    QObject* frame() const;

public slots:
    // UI Module operations — delegated to UIPluginManager. The UI suites,
    // Basecamp's and logos-blockchain-ui's, load and unload apps with these.
    void loadUiModule(const QString& moduleName);
    void unloadUiModule(const QString& moduleName);
    void restartUiModule(const QString& moduleName);

    // Friendly module label, resolved from the catalog with fallback to `name`.
    Q_INVOKABLE QString displayNameFor(const QString& moduleName) const;

    // ── Intents ─────────────────────────────────────────────────────────
    //
    // Delegating one-liners, like the rest of this facade. The broker is
    // deliberately NOT exposed to the QML context: that would let any view
    // reach policy directly and break the single-surface contract.
    // Returns whether a broker took it: the QML broker answers at once,
    // intents_module only later (answerShellIntent()).
    Q_INVOKABLE bool respondToShellIntent(const QString& requestId, bool ok,
                                          const QVariant& data = QVariant(),
                                          const QString& error = QString());
    // `remember`: "app" keeps the choice for this intent from this app, "any"
    // from any app; anything else is this time only.
    Q_INVOKABLE void resolveIntentChooser(const QString& dispatchId,
                                          const QString& providerName,
                                          const QString& remember = QString());
    Q_INVOKABLE void cancelIntentChooser(const QString& dispatchId);
    // The chooser dialog has closed, after its exit transition: the next one may come up.
    Q_INVOKABLE void intentChooserClosed(const QString& dispatchId);

    // Catalog packages that could service `intent` but are not installed. The
    // chooser lists these alongside the real providers so the mixed case stops
    // looking identical to "this is the only app that can do this" — which it
    // did, because nothing else in the UI surfaces what a package provides.
    Q_INVOKABLE QVariantList installableProvidersFor(const QString& intent) const;

    // Raise the install offer for one of them. The dialog answers the request
    // `cancelled` first: an uninstalled package cannot be dispatched to, and
    // holding the request open across a download would put the install's
    // duration into its lifetime.
    Q_INVOKABLE void offerInstallFor(const QString& intent,
                                     const QString& moduleName);

    // Install suggestion. The request that prompted it is already finished, so
    // there is no dispatch id and nothing to answer — just an ordinary install.
    Q_INVOKABLE void beginIntentInstall(const QString& providerName);

    // "Who is this?" from the chooser — the Package Manager's details of a
    // package (packages.show) rather than a summary in a dialog.
    Q_INVOKABLE void showPackageDetails(const QString& packageName, const QString& repositoryUrl = {});

    // "Install this app" from outside the apps — the welcome page's app
    // tiles, intent install offers and deep links (openApp()). Hands off to
    // App Manager (apps.install), which shows the app and asks for Basecamp's
    // gate, from `repositoryUrl` when it was picked from one. Without
    // intents_module, its section.
    Q_INVOKABLE void requestAppInstall(const QString& appName, const QString& repositoryUrl = {});
    // "Install this package", for one that isn't an app: the welcome page's
    // Packages row. Package Manager (packages.install) shows it, and the
    // person's Install there asks for the gate, as before App Manager left
    // Basecamp. Without intents_module, its section.
    Q_INVOKABLE void requestPackageInstall(const QString& packageName, const QString& repositoryUrl = {});
    // The welcome page's "show all" for apps: App Manager, searching for
    // `query`. Without intents_module, its section alone.
    Q_INVOKABLE void searchApps(const QString& query);

    // Cascade confirmation flow. Local unload cascade lives on
    // UIPluginManager; uninstall/upgrade cascade lives on PackageCoordinator.
    // cancelPendingAction fans out to both so the un-involved one no-ops.
    Q_INVOKABLE void confirmUnloadCascade(const QString& moduleName);
    Q_INVOKABLE void confirmUninstallCascade(const QString& moduleName, const QStringList& optionalNames = {}, const QVariantMap& optionalVersionPins = {}, bool trustPublishers = false);
    Q_INVOKABLE void confirmUninstallMultiCascade(const QStringList& moduleNames);
    Q_INVOKABLE void cancelMultiUninstall(const QStringList& moduleNames);
    Q_INVOKABLE void cancelPendingAction(const QString& moduleName);

    // Install gate (package_manager_ui-initiated) — delegated to
    // PackageCoordinator, which forwards the decision to the module's
    // confirmInstall / cancelInstall gate. The app's only install
    // confirmation; basecamp initiates no installs of its own.
    Q_INVOKABLE void refreshOptionalPreview(const QString& name, const QVariantMap& selection,
                                           const QVariantMap& optionalPins);
    Q_INVOKABLE void confirmInstallGate(const QString& name, const QStringList& optionalNames = {}, const QVariantMap& optionalVersionPins = {}, bool trustPublishers = false);
    Q_INVOKABLE void cancelInstallGate(const QString& name);

    // Launches an installed app, or asks App Manager for it — delegated to
    // PackageCoordinator.
    Q_INVOKABLE void openApp(const QString& name,
                             const QString& repositoryUrl,
                             bool allowFastLaunch = true);

    // Pushed from OverlayDialogs.qml's anyDialogOpen binding. Read by the
    // intent presenter, which declines to auto-return while a dialog owns the
    // screen. Not a Q_PROPERTY: nothing binds to it, and a property would
    // invite QML to start driving navigation policy.
    Q_INVOKABLE void setOverlayActive(bool active);

    // Views that read the catalog call this when they show: it is fetched the
    // first time something needs it, not at launch.
    Q_INVOKABLE void requestCatalog();
    // The link dialog's answers (LinkInstallFlow). confirmLinkInstall()
    // returns false when it was refused: a name the dialog didn't offer, too
    // many, not judged yet, or nothing to do. dismissLinkInstall() is Cancel
    // before the click, Hide while installing, Done on the results.
    // openLinkInstallApp() opens only an app the dialog shows as installed.
    QVariantMap linkInstall() const;
    Q_INVOKABLE bool confirmLinkInstall(const QStringList& names);
    Q_INVOKABLE void dismissLinkInstall();
    Q_INVOKABLE void retryLinkInstall();
    Q_INVOKABLE bool openLinkInstallApp(const QString& name);
    Q_INVOKABLE void showApplicationsFromLink();
    Q_INVOKABLE void chooseOnboardingSource(const QString& source);
    Q_INVOKABLE void completeOnboarding();
    Q_INVOKABLE void retryStorage();

signals:
    // ── Intents ─────────────────────────────────────────────────────────
    // An app asked for a capability the shell provides. Answer with
    // respondToShellIntent(requestId, …). Exactly one handler should connect;
    // the receiver count is what tells the broker anyone is listening at all.
    void shellIntentRequested(const QString& requestId, const QString& intent,
                              const QVariantMap& params, const QString& requesterName);

    // Two or more apps provide the requested capability. `providers` is a sorted
    // list of {moduleName, displayName, iconSource} that the requester never
    // sees and cannot influence.
    void intentChooserRequested(const QString& dispatchId, const QString& intent,
                                const QString& requesterName,
                                const QVariantList& providers);
    void intentChooserDismissed(const QString& dispatchId);
    // A remembered choice routed a request without the chooser: the toast.
    // `providerShown`: the provider is an app, brought up to answer; false for
    // one with no screen (a core module).
    void intentSwitched(const QString& providerLabel, const QString& intent,
                        const QString& requesterLabel, bool providerShown);

    // Nothing installed provides the requested capability, but the catalog
    // knows packages that would. `candidates` is sorted. The REQUESTER is never
    // told any of this — see ShellIntentInstaller for why.
    // `candidates` is the sorted module names; `details` is the same list with
    // displayName and repositoryUrl attached, so the dialog can show where each
    // package would come from without looking anything up itself.
    void intentInstallOffered(const QString& intent,
                              const QStringList& candidates,
                              const QVariantList& details);

    // `packageName` falls back to the file name if the manifest was unreadable.
    void installFailureNoticeRequested(const QString& packageName,
                                       const QString& errorMessage);

    // A UI app failed to load. Re-emit of UIPluginManager::pluginLoadFailedNotice
    // for the QML overlay (wireIntents() still forwards it to the IntentBroker).
    void loadFailureNoticeRequested(const QString& name, const QString& errorMessage);

    // Something found while Basecamp started -- a module refused, or the
    // installed modules left out -- shown once the window is up.
    void startupNoticeRequested(const QString& title, const QString& name,
                                const QString& message);

    // Trust at install: what the install or upgrade dialog for `name` shows
    // about who signed its plan. See PackageCoordinator.
    void installTrustUpdated(const QString& name, const QVariantMap& trust);

    // Dependency-aware UX. missingDepsPopup + unloadCascade come from
    // UIPluginManager; installGate + uninstallPlan come from
    // PackageCoordinator.
    void missingDepsPopupRequested(const QString& name,
                                   const QVariantList& blockers,
                                   const QString& summary);
    void unloadCascadeConfirmationRequested(const QString& name, const QStringList& loadedDependents);
    // The one uninstall confirmation, for one package or several — a pure
    // re-emit of PackageCoordinator::uninstallPlanRequested, whose comment
    // documents the payload.
    void uninstallPlanRequested(const QVariantMap& plan);

    // Distinct signal for upgrade/downgrade/reinstall — see
    // PackageCoordinator::upgradeCascadeConfirmationRequested for why we
    // can't reuse the uninstall variant (the dialog needs the target
    // version + UpgradeMode to label itself correctly).
    void upgradeCascadeConfirmationRequested(const QString& name,
                                             const QString& releaseTag,
                                             int mode,
                                             const QStringList& installedDependents,
                                             const QStringList& loadedDependents,
                                             const QVariantList& depChanges,
                                             const QString& requesterName,
                                             bool requesterBundled,
                                             const QString& requestId);

    // Install gate (package_manager_ui-initiated) — pure re-emit
    // of PackageCoordinator::installGateConfirmationRequested. releaseTag is the
    // target version; depChanges is the resolved transitive set the single
    // basecamp dialog lists.
    void optionalGatePreviewUpdated(const QString& name, const QVariantList& changes, bool pending);
    void installGateConfirmationRequested(const QString& name,
                                          const QString& releaseTag,
                                          const QVariantList& depChanges,
                                          const QString& requesterName,
                                          bool requesterBundled,
                                          bool depChangesResolved,
                                          const QString& requestId);
    // Its request ended unanswered: the dialog showing it closes, answering nothing.
    void confirmationWithdrawn(const QString& requestId);

    // An app's view, for the shell to place (ShellHostAdapter): before its
    // row in the frame, and after the row has gone.
    void pluginWindowRequested(QWidget* widget, const QString& name);
    void pluginWindowRemoveRequested(QWidget* widget);

    // A `basecamp://` link could not be opened. Developer-facing text only —
    // never anything the URL supplied, since a browser is a requester with no
    // identity the shell can vouch for and rendering its string would be the
    // spoofing surface the chooser is careful to avoid.
    void linkFailed(const QString& reason);
    void linkInstallChanged();
    // The installs a link started ended while its dialog was hidden
    // (LinkInstallFlow::ended), and a link that wasn't opened ("address",
    // "busy"): for a toast, which has the words.
    void linkInstallEnded(const QVariantMap& outcome);
    void linkInstallRefused(const QString& reason);

public:
    // Handed down from main() through Window — see Window::setLinkRaiseHandler.
    void setLinkRaiseHandler(std::function<void()> raise);

signals:

    void onboardingRequiredChanged();
    void onlineChanged();
    void storageStateChanged();
    void appsLoadingChanged();

private:
    // Wires the intent signal graph and registers the shell's own provided
    // capabilities. Called once, after UIPluginManager exists.
    void wireIntents();
    void wireIntentsModule();
    void pushInstalledToIntentsModule();
    // intents_module stopped: load it again, and claim the new one.
    void keepIntentsModuleRunning();
    // One of the shell's own intents, from either broker: how many handlers
    // took it (0 = nobody is listening).
    int deliverShellIntent(const QString& dispatchId, const QString& intent,
                           const QVariantMap& params, const QString& requesterName);
    void rebuildIntentRegistry();
    void rebuildInstallableProviders();
    QString repositoryUrlFor(const QString& packageName) const;
    QVariantMap installCandidateDetails(const QString& name) const;

public:
    // What the chooser shows when a user expands a provider row. Resolved
    // ENTIRELY shell-side from the package record, so a provider cannot dress
    // itself up — and deliberately NOT the requester's params, which would put
    // attacker-chosen text in the one dialog whose premise is that the shell
    // drew it.
    Q_INVOKABLE QVariantMap providerDetailsFor(const QString& packageName) const;

private:
    // As respondToShellIntent(); `heard` learns whether the answer reached the
    // requester: false when it was gone, or its request had ended.
    bool answerShellIntent(const QString& requestId, bool ok, const QVariant& data, const QString& error,
                           std::function<void(bool heard)> heard);
    // apps.install / apps.search / packages.install / packages.show to the
    // installer apps (App Manager, Package Manager), which answer only through
    // intents_module; `params` name the package, or the query. `orElse` when
    // nothing can take it.
    void askInstallerApp(const QString& intent, const QVariantMap& params,
                         std::function<void()> orElse);
    void showPackageDetailsFallback(const QString& packageName);
    int beginAppLaunch(const QString& dispatchId, const QVariantMap& params);

    // A link named an app that is not installed. Raises the SHELL's install
    // offer if the catalog knows the name, and does nothing at all if it does
    // not — so a hostile URL cannot make the shell draw a prompt quoting a
    // string it chose.
    void offerInstallForUnknownApp(const QString& appName);

    // Tells the user about a copy of one of Basecamp's own apps found where
    // they install (utils/BuiltInApps.h): each move, and each copy left in
    // place once (m_builtInCopiesLeft).
    void noticeBuiltInCopy(const QString& name, const QString& from, const QString& to, bool stopped);

private:
    void wireFrame();

    const LogosBasecamp::HostProfile m_hostProfile;
    QSet<QString> m_builtInCopiesLeft;

    bool m_overlayActive = false;

    // Intents. Construction order in the ctor is what decides destruction
    // order — see the comment there.
    IntentRegistry*      m_intentRegistry  = nullptr;
    LinkRequestCoordinator* m_linkRequests = nullptr;
    LinkInstallHost* m_linkHost = nullptr;
    LinkInstallFlow* m_linkInstall = nullptr;
    void wireLinkInstall();
    // False until wireIntents() has done its bootstrap rebuild, so the
    // cold-start link gate opens on a registry that has actually seen disk.
    bool m_intentRegistryBootstrapped = false;
    IntentBroker*        m_intentBroker    = nullptr;
    IntentBridgeAdapter* m_intentAdapter   = nullptr;
    UIPluginPresenter*   m_intentPresenter = nullptr;
    // Null when intents_module failed to load. Built next to the adapter for the
    // same reason: bridges tell it when they go.
    IntentsModuleHost*   m_intentsHost     = nullptr;
    IntentChooserQueue*  m_chooserQueue    = nullptr;
    // Remembered chooser answers (#612).
    std::unique_ptr<IntentChoices> m_intentChoices;
    // `parties`: who the requester and each offered provider were when the
    // chooser came up, which is what the person answers.
    struct ChooserAsk { QString intent; QString requester; QHash<QString, QString> parties; };
    QHash<QString, ChooserAsk> m_chooserAsks;   // on screen or queued, by dispatch
    void requestIntentChooser(const QString& id, const QString& intent,
                              const QString& requester, const QVariantList& providers);
    void withdrawIntentChooser(const QString& id);
    // Whether the request went to `provider`: false once it stopped waiting.
    bool routeIntentChoice(const QString& id, const QString& provider);
    std::function<QString(const QString&)> intentPartyIdentity() const;
    std::optional<QStringList> providesNow(const QString& provider) const;
    // Whether a choice for this requester may be remembered: never for a
    // link, whose request a web page causes, nor for a requester Basecamp
    // can't yet tell apart from another package under its name. Each
    // provider the chooser shows says the same of itself (`canRemember`).
    bool canRememberIntentChoice(const QString& requesterName) const;
    static inline const QString kShellName = QStringLiteral("main_ui");
    ConfirmationQueue*   m_confirmations   = nullptr;
    std::unique_ptr<ShellIntentEndpoint> m_shellEndpoint;
    std::unique_ptr<ShellIntentChooser>  m_intentChooser;
    std::unique_ptr<ShellIntentInstaller> m_intentInstaller;

    // providerName -> dispatchId, for installs started to satisfy an intent.
    // Keyed by package because that is what the install-completion signals
    // carry; a package installed for any other reason simply is not in here.

    // LogosAPI — shared with all three managers.
    LogosAPI* m_logosAPI;
    ICoreRuntime* m_core; // not owned; owned by main()
    bool m_ownsLogosAPI;

    // Owned children (parent=this). Order matters: coreModuleManager first,
    // uiPluginManager second, packageCoordinator third. See class comment for
    // lifetime reasoning.
    AppsModel*         m_appsModel;
    CoreModuleManager* m_coreModuleManager;
    UIPluginManager*   m_uiPluginManager;
    PackageCoordinator*    m_packageCoordinator;
    SettingsService* m_settings = nullptr;
    HomeService* m_home = nullptr;
    FrameService* m_frame = nullptr;
};

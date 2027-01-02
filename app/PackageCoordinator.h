#pragma once

#include "InstallEnums.h"
#include "lcn/PendingCheck.h"
#include "ResolverRequest.h"
#include "UninstallPlan.h"
#include "utils/FreshReads.h"
#include "utils/HostProfile.h"
#include "utils/PlanBasis.h"

#include <QDateTime>
#include <QHash>
#include <QList>
#include <QMap>
#include <QObject>
#include <QSet>
#include <QStringList>
#include <QTimer>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

namespace logos::trust {
struct Package;
class PublisherKeyring;
}

class AppsModel;
class CoreModuleManager;
class UIPluginManager;

// PackageCoordinator — coordinates installed package inventory, catalog listing,
// SLH-DSA-SHA2-192s publisher trust (`trust.cbor` + `O-BC1` live reload),
// install/upgrade/uninstall consent gates (`IntentConsentPresenter`), and
// `[BC-C5]` uninstall teardown via `LcnCoreRuntime` (or fixture JSON in mock mode).
class PackageCoordinator : public QObject {
    Q_OBJECT

public:
    explicit PackageCoordinator(CoreModuleManager* coreModuleManager,
                                UIPluginManager* uiPluginManager,
                                AppsModel* appsModel,
                                const LogosBasecamp::HostProfile& hostProfile = {},
                                QObject* parent = nullptr);
    ~PackageCoordinator() override;

    QString installType(const QString& name) const;
    QString installedRootHash(const QString& name) const;
    QStringList missingDepsOf(const QString& name) const;
    QVariantList blockingDepsOf(const QString& name) const;
    QStringList dependentsOf(const QString& name) const;
    QStringList neededBy(const QString& name) const;   // the installed packages that need this one
    QStringList modulesOf(const QString& package) const;   // that it brought, in any installed version
    QString displayNameFor(const QString& name) const;

    QVariantList repositories() const { return m_repositories; }
    bool repositoriesLoading() const { return m_repositoriesLoadingCount > 0; }
    QString downloadSource() const { return m_downloadSource; }
    bool onboardingRequired() const { return m_onboardingRequired; }
    QString storageState() const { return m_storageState; }
    QString storageError() const { return m_storageError; }
    QVariantMap repositorySource(const QString& repositoryUrl) const;

    // The packages that can be installed are being read.
    bool appsLoading() const { return m_appsLoading; }
    bool dependencyDataReady() const { return m_dependencyDataReady; }
    // Whether this node's Package Manager was asked for the installed packages and has never answered. "Nothing is
    // installed" is not known then.
    bool installedUnknown() const { return m_installedUnknown; }

    // An installed app whose install stopped in between: its view was never made in the Runtime, so it cannot be opened, and it is shown
    // nowhere as an app (G1507). By the last reading of both lists; where one could not be read there is none.
    struct Unfinished { QString version, viewModule; };   // no version: it is not one
    Unfinished unfinished(const QString& package) const { return m_unfinished.value(package); }

    using IntentResponder = std::function<void(const QString& requestId, bool ok, const QString& error,
                                               const QVariant& data, std::function<void(bool heard)> heard)>;
    void setIntentResponder(IntentResponder responder) { m_intentResponder = std::move(responder); }
    // Off by default, and under Logos Core until its work (b) keeps an app's data across an upgrade
    // (the owner's "7 yes"): a confirm_upgrade is refused with logos::lcn::noVersionChangeYet. Only
    // the legacy runtime turns it on (Fable's F2).
    void setVersionChangesOffered(bool offered) { m_versionChangesOffered = offered; }
    void setChangeInFlight(std::function<bool()> inFlight) { m_changeInFlight = std::move(inFlight); }
    // Fable's F5: asked right before an approved uninstall is carried out, with the request it
    // answers; `go(false)` (the request is no longer pending, or that cannot be told) stops it and
    // nothing is changed. Unset: it goes on.
    // Fable's F7: the signer the Package Manager's inspection verified for a confirmation, by its
    // request; empty when none was inspected. The sheet's trust section shows it against the keyring,
    // in place of the installed record's (a package not installed yet has none). Never a parameter,
    // so no requester can put one there.
    void setInspectedSigner(std::function<QByteArray(const QString& requestId)> signer) {
        m_inspectedSigner = std::move(signer);
    }
    using BeforeChange =
        std::function<void(const QString& requestId, std::function<void(logos::lcn::PendingCheck)> go)>;
    void setBeforeChange(BeforeChange before) { m_beforeChange = std::move(before); }

    void beginPackageConfirmation(const QString& dispatchId,
                                  const QString& intent,
                                  const QVariantMap& params,
                                  const QString& requesterName);

public slots:
    // A person's yes, with the id of the request that its sheet was made for: with another one than what is pending, nothing is carried
    // out and the person is told so.
    Q_INVOKABLE void confirmInstallGate(const QString& requestId,
                                        const QString& name,
                                        const QStringList& optionalNames = {},
                                        const QVariantMap& optionalVersionPins = {},
                                        bool trustPublishers = false);
    Q_INVOKABLE void cancelInstallGate(const QString& name);
    Q_INVOKABLE void refreshOptionalPreview(const QString& name,
                                            const QVariantMap& optionalSelection,
                                            const QVariantMap& optionalVersionPins);

    Q_INVOKABLE void openApp(const QString& name,
                             const QString& repositoryUrl,
                             bool allowFastLaunch = true);

    Q_INVOKABLE void confirmUninstallCascade(const QString& requestId,
                                             const QString& moduleName,
                                             const QStringList& optionalNames = {},
                                             const QVariantMap& optionalVersionPins = {},
                                             bool trustPublishers = false);

    Q_INVOKABLE void refreshTrustedPublishers();
    Q_INVOKABLE void removeTrustedPublisher(const QString& keyName);
    Q_INVOKABLE QStringList installedFromPublisher(const QString& did) const;

    Q_INVOKABLE void confirmUninstallMultiCascade(const QString& requestId, const QStringList& moduleNames);
    Q_INVOKABLE void cancelMultiUninstall(const QStringList& moduleNames);
    Q_INVOKABLE void cancelPendingAction(const QString& moduleName);
    // The confirmation of `requestId` cannot be shown to anybody: `error` goes to the app that asked.
    void refuseConfirmation(const QString& requestId, const QString& error);

    // Each reads its list from logosd on a thread beside the window, one reading at a time: the Package Manager may take up to
    // half a minute not to answer. What is asked while one is out that may be from before the change is read again after it.
    Q_INVOKABLE void refresh();
    // The same, then `then`, whether or not there was an answer. The list is one that was asked for after this call.
    void whenInstalledRead(std::function<void()> then);
    Q_INVOKABLE void requestCatalog();
    void whenCatalogLoaded(std::function<void()> then);
    bool catalogFetched() const { return m_catalogFetched; }

    QVariantList trustedPublishers() const;
    QVariantMap installedTrust(const QString& name) const;
    bool requesterIsBundled(const QString& requesterName) const;
    void shellIntentEnded(const QString& dispatchId);

    Q_INVOKABLE void refreshRepositories();
    Q_INVOKABLE void refreshCatalogs();
    Q_INVOKABLE void removeRepository(const QString& url);
    Q_INVOKABLE void setRepositoryEnabled(const QString& url, bool enabled);
    Q_INVOKABLE void refreshDownloadSource();
    Q_INVOKABLE void setDownloadSource(const QString& source);

    Q_INVOKABLE void chooseOnboardingSource(const QString& source);
    Q_INVOKABLE void completeOnboarding();
    Q_INVOKABLE void retryStorage();

signals:
    void uiModulesChanged();
    void launcherAppsChanged();
    void coreModulesChanged();
    void uiPluginsFetched(const QVariantList& uiPlugins);

    void launchAppRequested(const QString& name);
    // Something the person must be told about a change they approved (Fable's F5).
    void changeNotice(const QString& title, const QString& name, const QString& message);
    void installRequested(const QString& name, const QString& repositoryUrl);
    void installedPackagesRead(const QVariantList& packages);
    // `requestId` in the plan is the one whose end closes the sheet (confirmationWithdrawn). With `notPossible` the sheet says why in place of
    // the question, and can only be closed: for whoever asked that is a no like each other.
    void uninstallPlanRequested(const QVariantMap& plan);
    void dependencyDataReadyChanged();
    void installedUnknownChanged();

    void upgradeCascadeConfirmationRequested(const QString& name,
                                             const QString& releaseTag,
                                             int mode,
                                             const QStringList& installedDependents,
                                             const QStringList& loadedDependents,
                                             const QVariantList& depChanges,
                                             const QString& requesterName,
                                             bool requesterBundled,
                                             const QString& requestId);

    // `source`: where the package comes from, when the request named a source (StoreOrder's
    // sourceLabel); `namesRequester`: the sheet names who asked even where it would not otherwise
    // (an install the approval itself makes, Fable's (b) condition 3).
    void installGateConfirmationRequested(const QString& name,
                                          const QString& releaseTag,
                                          const QVariantList& depChanges,
                                          const QString& requesterName,
                                          bool requesterBundled,
                                          bool depChangesResolved,
                                          const QString& requestId,
                                          const QString& source = {},
                                          bool namesRequester = false);
    void optionalGatePreviewUpdated(const QString& name, const QVariantList& changes, bool pending);
    void confirmationWithdrawn(const QString& requestId);

    void repositoriesChanged();
    void repositoriesLoadingChanged();
    void downloadSourceChanged();
    void onboardingRequiredChanged();
    void storageStateChanged();
    void appsLoadingChanged();
    void repositoryOperationCompleted(const QString& operation,
                                      const QString& url,
                                      bool success,
                                      const QString& error);

    void installTrustUpdated(const QString& name, const QVariantMap& trust);
    void trustedPublishersChanged();
    void trustedPublisherChangeFailed(const QString& keyName, const QString& message);
    void installRefused(const QString& name, const QString& reason);
    void builtInCopySetAside(const QString& name, const QString& from, const QString& to, bool stopped);

private:
    enum class PendingOp { None, UninstallCascade, MultiUninstallCascade };
    struct PendingAction {
        PendingOp op = PendingOp::None;
        QString name;
        QStringList names;
        QString intentRequestId;
        bool isUpgrade = false;
        bool askerIsOwn = false;   // it came with Basecamp
    };

    void finishIntent(const QString& requestId, bool ok, const QString& error = QString(),
                      const QVariant& data = QVariant(), std::function<void(bool heard)> heard = {});
    void loadFromMockFixture();
    void readInstalled();
    // What is installed there is not installed here: it is unknown again until this node has said it.
    void forgetInstalled();
    // `why`: why there was no answer. `modulesRead`: the Runtime's list is one of now too.
    void takeInstalled(QVariantList installed, const QString& why, bool modulesRead);
    static void tellInstalledRead(const QList<std::function<void()>>& waiting);
    void catalogRead(const QString& why);
    void setAppsLoading(bool loading);
    void scanLocalUiPlugins(QVariantList& uiPluginsOut) const;
    // `read`: the packages are an answer of now, not what was known before.
    void applyInstalledInventory(const QVariantList& installedPackages,
                                 const QVariantList& uiPlugins, bool read = true);
    void applyCatalogRows(const QVariantList& catalog);
    // The version of an installed package, for its uninstall; empty when it is not known. Not what m_installedVersionByName is: that has the
    // apps that the shell shows, and openApp and the apps model take a name in it for one of them. A package without a view, or an app whose
    // install stopped in between, has its version only in the Package Manager's record (G1507). Of two versions the first record counts,
    // which is the highest ([SPEC PM] list_installed_packages); the Runtime's list does not say which one an instance came from.
    QString installedVersion(const QString& name) const;
    // Why an uninstall of it cannot end well, by what is known now; empty: it can. The Package Manager refuses the removal of a package that
    // another installed one needs ([SPEC PM] remove_package, `package-in-use`), and by then its instances would be gone (G1507). It asks for
    // the very version; here another version that is needed counts too. `together`: these go with it, and do not count.
    QString whyNotRemoved(const QString& name, const QStringList& together = {}) const;
    // What whoever asked hears of a package that was not removed. By which others it is needed only Basecamp's own managers hear; the person
    // gets a notice (HC-8).
    QString sayNotRemoved(bool askerIsOwn, const QString& name, const QString& why);
    // Unloads the package's app and modules, then uninstalls it in logosd's order
    // (LcnCoreRuntime::uninstallPackageOffThread, away from the GUI thread). `done(false, error)` when
    // a step failed; on this object's thread, once it is over.
    void cascadeUnloadForPackage(const QString& moduleName, std::function<void(bool ok, const QString& error)> done);
    void removeNow(const QString& moduleName, std::function<void(bool ok, const QString& error)> done);   // the same, by the lists just read
    // Packages come and go by other ways than this window too, so a change goes by lists that are read for it. Where they cannot be read
    // (`read` is false) nothing begins: the Package Manager, which removes the package at the end, does not answer then either.
    void whenReadForAChange(std::function<void(bool read)> then);
    // Each of `names` in turn, one that needs another of them before that one, then `finish` with the ones that failed.
    void uninstallEach(QStringList names, bool askerIsOwn, QStringList failed, std::function<void(const QStringList& failed)> finish);
    QSet<QString> loadedNames() const;
    QStringList dependentsOfBatch(const QStringList& names) const;
    uninstallplan::Input planInput(const QStringList& targets) const;
    QVariantMap buildPlanPayload(const QStringList& batch,
                                 const QStringList& installedDependents,
                                 const QString& kind,
                                 bool multi,
                                 const QString& requestId,
                                 const QString& requesterName) const;
    QVariantMap installedRecord(const QString& name) const;
    void configureTrust();

    const LogosBasecamp::HostProfile m_hostProfile;
    CoreModuleManager* m_coreModuleManager = nullptr;
    UIPluginManager* m_uiPluginManager = nullptr;
    AppsModel* m_appsModel = nullptr;
    IntentResponder m_intentResponder;
    bool m_versionChangesOffered = false;   // fails closed (Fable's F2)
    std::function<bool()> m_changeInFlight;
    BeforeChange m_beforeChange;
    std::function<QByteArray(const QString&)> m_inspectedSigner;
    // Runs `change` once m_beforeChange lets it; else tells the person and answers the request.
    void whenStillAsked(const QString& requestId, const QString& name, std::function<void()> change);
    // The person said yes to a request that has ended: nothing was done, and they read it.
    void tellRequestEnded(const QString& name, bool install);

    QString m_pendingInstallRequestId;
    QString m_pendingInstallName;
    PendingAction m_pendingAction;

    QMap<QString, QString> m_installTypeByModule;
    QMap<QString, QString> m_displayNameByModule;
    QMap<QString, QStringList> m_missingDepsByModule;
    QMap<QString, QVariantList> m_blockingDepsByModule;
    QMap<QString, QStringList> m_dependentsByModule;
    QMap<QString, QStringList> m_dependenciesByModule;
    QVariantList m_installedPackagesCache;
    QHash<QString, Unfinished> m_unfinished;
    QHash<QString, QString> m_installedVersionByName;
    QHash<QString, QString> m_installedHashByName;
    QStringList m_lastRequestedTargets;

    QVariantList m_repositories;
    int m_repositoriesLoadingCount = 0;
    QString m_downloadSource = QStringLiteral("any");
    bool m_onboardingRequired = false;
    QString m_storageState = QStringLiteral("idle");
    QString m_storageError;
    bool m_appsLoading = false;
    bool m_dependencyDataReady = false;
    bool m_lastReadingFailed = false;   // what is known then is from before
    bool m_installedUnknown = false;
    bool m_readingInstalled = false;
    bool m_installedAsked = false;   // since the reading that is out began
    int m_nodesLeft = 0;             // a reading that began before the last one is of the node that was left
    QTimer m_askAgain;   // after a reading that failed, until one succeeds
    QList<std::function<void()>> m_waitingForInstalled;
    bool m_catalogFetched = false;
    bool m_readingCatalog = false;
    bool m_catalogAgain = false;
    bool m_tellCatalogRead = false;   // a refresh was asked for: its end is told
    QList<std::function<void()>> m_waitingForCatalog;

    logos::trust::PublisherKeyring* m_publisherKeyring = nullptr;
};

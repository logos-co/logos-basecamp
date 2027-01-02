#include "PackageCoordinator.h"

#include "AppsModel.h"
#include "CoreModuleManager.h"
#include "OnboardingState.h"
#include "RepositorySource.h"
#include "UIPluginManager.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/StoreOrder.h"
#include "lcn/UninstallOrder.h"
#include "lcn/ViewPackageVerifier.h"
#include "utils/BasecampAppMeta.h"
#include "utils/InstallTrust.h"
#include "utils/LogosBasecampPaths.h"
#include "utils/ManifestFile.h"
#include "utils/PublisherKeyring.h"

#include <logos/installer/qt/IntentConsentPresenter.h>

#include <QCoreApplication>
#include <QDebug>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QTimer>

#include <algorithm>
#include <memory>
#include <utility>

namespace {

QString couldNotBeRead() { return QStringLiteral("The installed packages could not be read. Try again in a moment."); }

// What a record of the Package Manager's, or a dependency in one, is about: `package` or `version`.
QString identityOf(const QVariant& record, const char* part) {
    return record.toMap().value(QStringLiteral("identity")).toMap().value(QLatin1String(part)).toString();
}

// [IMPL] The pause before the installed packages are asked for again.
constexpr int kAskAgainMs = 2000;

QVariantMap readMockFixtureCalls()
{
    const QByteArray path = qgetenv("LOGOS_MOCK_FIXTURE");
    if (path.isEmpty()) return {};
    QFile f(QString::fromUtf8(path));
    if (!f.open(QIODevice::ReadOnly)) return {};
    const QJsonDocument doc = QJsonDocument::fromJson(f.readAll());
    if (!doc.isObject()) return {};
    return doc.object().value(QStringLiteral("calls")).toObject().toVariantMap();
}

}  // namespace

PackageCoordinator::PackageCoordinator(CoreModuleManager* coreModuleManager,
                                       UIPluginManager* uiPluginManager,
                                       AppsModel* appsModel,
                                       const LogosBasecamp::HostProfile& hostProfile,
                                       QObject* parent)
    : QObject(parent)
    , m_hostProfile(hostProfile)
    , m_coreModuleManager(coreModuleManager)
    , m_uiPluginManager(uiPluginManager)
    , m_appsModel(appsModel)
{
    configureTrust();
    m_askAgain.setSingleShot(true);
    m_askAgain.setInterval(kAskAgainMs);
    connect(&m_askAgain, &QTimer::timeout, this, &PackageCoordinator::readInstalled);
    if (m_coreModuleManager)
        connect(m_coreModuleManager, &CoreModuleManager::nodeLeft, this, &PackageCoordinator::forgetInstalled);
}

PackageCoordinator::~PackageCoordinator() = default;

void PackageCoordinator::configureTrust()
{
    m_publisherKeyring = new logos::trust::PublisherKeyring(this);

    auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
    const QString trustDir = (lcn && !lcn->activeSessionDir().isEmpty())
        ? lcn->activeSessionDir()
        : LogosBasecampPaths::baseDirectory();
    m_publisherKeyring->setTrustFilePath(QDir(trustDir).filePath(QStringLiteral("trust.cbor")));
    m_publisherKeyring->setLiveReloadCallback(
        [this](const std::vector<std::uint8_t>& trustCbor, QString* errorOut) -> logos::trust::LiveReloadStatus {
            auto* live = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
            if (!live || !live->isConnected() || !live->ctlClient()) {
                return logos::trust::LiveReloadStatus::DaemonUnavailable;
            }
            std::string err;
            const auto res = live->ctlClient()->reloadPackageTrust(trustCbor, &err);
            if (res.has_value()) {
                return logos::trust::LiveReloadStatus::AppliedOnline;
            }
            if (errorOut) *errorOut = QString::fromStdString(err);
            if (!live->ctlClient()->ping(1000)) {
                return logos::trust::LiveReloadStatus::DaemonUnavailable;
            }
            return logos::trust::LiveReloadStatus::Rejected;
        });

    connect(m_publisherKeyring, &logos::trust::PublisherKeyring::changed,
            this, &PackageCoordinator::trustedPublishersChanged);
    connect(m_publisherKeyring, &logos::trust::PublisherKeyring::changeFailed,
            this, &PackageCoordinator::trustedPublisherChangeFailed);

    m_publisherKeyring->refresh();
}

QString PackageCoordinator::installType(const QString& name) const
{
    return m_installTypeByModule.value(name);
}

QString PackageCoordinator::installedRootHash(const QString& name) const
{
    return m_installedHashByName.value(name);
}

QStringList PackageCoordinator::missingDepsOf(const QString& name) const
{
    return m_missingDepsByModule.value(name);
}

QVariantList PackageCoordinator::blockingDepsOf(const QString& name) const
{
    return m_blockingDepsByModule.value(name);
}

QStringList PackageCoordinator::dependentsOf(const QString& name) const
{
    return m_dependentsByModule.value(name);
}

QString PackageCoordinator::displayNameFor(const QString& name) const
{
    const QString dn = m_displayNameByModule.value(name);
    return dn.isEmpty() ? name : dn;
}

QVariantMap PackageCoordinator::repositorySource(const QString& repositoryUrl) const
{
    for (const QVariant& v : m_repositories) {
        const QVariantMap r = v.toMap();
        if (r.value(QStringLiteral("url")).toString() == repositoryUrl) {
            const RepositorySource src = repositorySourceFor(r);
            return QVariantMap{{QStringLiteral("label"), src.label}, {QStringLiteral("link"), src.link}};
        }
    }
    const RepositorySource src = repositorySourceFor(QVariantMap{{QStringLiteral("url"), repositoryUrl}});
    return QVariantMap{{QStringLiteral("label"), src.label}, {QStringLiteral("link"), src.link}};
}

void PackageCoordinator::finishIntent(const QString& requestId, bool ok, const QString& error,
                                      const QVariant& data, std::function<void(bool heard)> heard)
{
    if (requestId.isEmpty() || !m_intentResponder) {
        if (heard) heard(false);
        return;
    }
    m_intentResponder(requestId, ok, error, data, std::move(heard));
}

void PackageCoordinator::beginPackageConfirmation(const QString& dispatchId,
                                                  const QString& intent,
                                                  const QVariantMap& params,
                                                  const QString& requesterName)
{
    const QString name = params.value(QStringLiteral("name")).toString();
    const bool bundled = requesterIsBundled(requesterName);

    if (intent == QLatin1String("basecamp.confirm_install")) {
        if (!m_pendingInstallRequestId.isEmpty()) {
            finishIntent(dispatchId, false, QStringLiteral("busy"));
            return;
        }
        m_pendingInstallRequestId = dispatchId;
        m_pendingInstallName = name;

        const QString releaseTag = params.value(QStringLiteral("version")).toString();
        const QVariantList depChanges = params.value(QStringLiteral("depChanges")).toList();
        const bool resolved = !depChanges.isEmpty()
            || !params.value(QStringLiteral("repositoryUrl")).toString().isEmpty();

        // Surface authenticated trust verdict via IntentConsentPresenter ([BC-C5], BCP l.386): what
        // the Package Manager inspected for this request when it did (Fable's F7), else the
        // installed record's.
        QVariantMap trust = installedTrust(name);
        if (const QByteArray signer = m_inspectedSigner ? m_inspectedSigner(dispatchId) : QByteArray();
            !signer.isEmpty()) {
            trust = logos::trust::inspectedSignerVerdict(
                name, releaseTag, signer, m_publisherKeyring ? m_publisherKeyring->document() : logos::trust::TrustDocument{});
            trust.insert(QStringLiteral("inspected"), true);   // the key of what is to be installed, not of what is there
        }
        emit installTrustUpdated(name, trust);
        emit installGateConfirmationRequested(name, releaseTag, depChanges,
                                              requesterName, bundled, resolved, dispatchId,
                                              params.value(QStringLiteral("sourceLabel")).toString(),
                                              params.value(QStringLiteral("namesRequester")).toBool());
        return;
    }

    if (intent == QLatin1String("basecamp.confirm_upgrade")) {
        if (const auto refusal = logos::lcn::confirmationRefusal(intent, name, m_versionChangesOffered)) {
            finishIntent(dispatchId, false, *refusal);
            return;
        }
        if (m_pendingAction.op != PendingOp::None) {
            finishIntent(dispatchId, false, QStringLiteral("busy"));
            return;
        }
        m_pendingAction = {PendingOp::UninstallCascade, name, {}, dispatchId, /*isUpgrade=*/true};
        const QString releaseTag = params.value(QStringLiteral("version")).toString();
        const int mode = params.value(QStringLiteral("mode"), 0).toInt();
        const QStringList installedDeps = dependentsOf(name);
        const QStringList loadedDeps = m_uiPluginManager
            ? m_uiPluginManager->intersectWithLoaded(installedDeps)
            : QStringList{};
        const QVariantList depChanges = params.value(QStringLiteral("depChanges")).toList();
        emit upgradeCascadeConfirmationRequested(name, releaseTag, mode, installedDeps,
                                                 loadedDeps, depChanges, requesterName,
                                                 bundled, dispatchId);
        return;
    }

    if (intent == QLatin1String("basecamp.confirm_uninstall")) {
        if (m_pendingAction.op != PendingOp::None) {
            finishIntent(dispatchId, false, QStringLiteral("busy"));
            return;
        }
        QStringList names = params.value(QStringLiteral("names")).toStringList();
        if (names.isEmpty() && !name.isEmpty()) names << name;
        if (names.isEmpty()) {
            finishIntent(dispatchId, false, QStringLiteral("bad_request"));
            return;
        }
        const bool multi = names.size() > 1;
        m_pendingAction = {multi ? PendingOp::MultiUninstallCascade : PendingOp::UninstallCascade,
                           names.first(), names, dispatchId, /*isUpgrade=*/false, bundled};
        m_lastRequestedTargets = names;
        const auto notPossible = [this, names] {
            QStringList why;
            if (m_dependencyDataReady && m_coreModuleManager && m_coreModuleManager->lcnRuntime())   // else it is found out after a yes
                for (const QString& n : names)
                    if (const QString w = whyNotRemoved(n, names); !w.isEmpty()) why << w;
            return why.join(QLatin1Char('\n'));
        };
        const auto show = [this, names, multi, dispatchId, requesterName, notPossible] {
            if (m_pendingAction.intentRequestId != dispatchId) return;   // it ended meanwhile
            QVariantMap plan = buildPlanPayload(names, dependentsOfBatch(names), multi ? QStringLiteral("packages") : QStringLiteral("app"),
                                                multi, dispatchId, requesterName);
            plan.insert(QStringLiteral("notPossible"), notPossible());
            emit uninstallPlanRequested(plan);
        };
        // Packages come and go by other ways than this window too: a reason is one only by lists that were read for it.
        if (notPossible().isEmpty()) show();
        else whenInstalledRead(show);
        return;
    }

    finishIntent(dispatchId, false, QStringLiteral("unsupported"));
}

void PackageCoordinator::confirmInstallGate(const QString& requestId,
                                            const QString& name,
                                            const QStringList& optionalNames,
                                            const QVariantMap& optionalVersionPins,
                                            bool trustPublishers)
{
    if (requestId.isEmpty() || m_pendingInstallRequestId != requestId) {
        tellRequestEnded(name, /*install=*/true);
        return;
    }
    m_pendingInstallRequestId.clear();
    m_pendingInstallName.clear();

    QVariantMap answer;
    answer.insert(QStringLiteral("approved"), true);
    answer.insert(QStringLiteral("optionalNames"), optionalNames);
    answer.insert(QStringLiteral("optionalVersionPins"), optionalVersionPins);
    answer.insert(QStringLiteral("trustPublishers"), trustPublishers);
    finishIntent(requestId, true, QString(), answer);
}

void PackageCoordinator::cancelInstallGate(const QString& name)
{
    if (m_pendingInstallName != name || m_pendingInstallRequestId.isEmpty()) return;
    const QString requestId = m_pendingInstallRequestId;
    m_pendingInstallRequestId.clear();
    m_pendingInstallName.clear();
    finishIntent(requestId, false, QStringLiteral("cancelled"));
}

void PackageCoordinator::refreshOptionalPreview(const QString& name,
                                                const QVariantMap&,
                                                const QVariantMap&)
{
    emit optionalGatePreviewUpdated(name, QVariantList{}, false);
}

void PackageCoordinator::openApp(const QString& name,
                                 const QString& repositoryUrl,
                                 bool allowFastLaunch)
{
    if (allowFastLaunch && m_installedVersionByName.contains(name)
        && missingDepsOf(name).isEmpty()) {
        emit launchAppRequested(name);
        return;
    }
    emit installRequested(name, repositoryUrl);
}

void PackageCoordinator::tellRequestEnded(const QString& name, bool install)
{
    const auto n = logos::lcn::withdrawnBeforeChange(name, install);
    emit changeNotice(n.title, name, n.message);
}

void PackageCoordinator::whenStillAsked(const QString& requestId, const QString& name, std::function<void()> change)
{
    if (!m_beforeChange || requestId.isEmpty()) {
        change();
        return;
    }
    QPointer<PackageCoordinator> self(this);
    m_beforeChange(requestId, [self, requestId, name, change](logos::lcn::PendingCheck check) {
        if (!self) return;
        switch (logos::lcn::routePending(check)) {
        case logos::lcn::PendingRoute::Run:
            change();
            return;
        case logos::lcn::PendingRoute::Ended: {
            qWarning().noquote() << "Uninstall of" << name << "not carried out: the request is no longer pending";
            self->tellRequestEnded(name, /*install=*/false);
            self->finishIntent(requestId, false, QStringLiteral("cancelled"));
            return;
        }
        case logos::lcn::PendingRoute::AnswerFailed: {
            // A1 on 8d64782: the list could not be read, so the request may still be pending.
            qWarning().noquote() << "Uninstall of" << name << "not carried out: the pending list could not be read";
            const auto n = logos::lcn::uncheckedBeforeChange(name, false);
            emit self->changeNotice(n.title, name, n.message);
            self->finishIntent(requestId, false, QStringLiteral("failed"));
            return;
        }
        }
    });
}

void PackageCoordinator::confirmUninstallCascade(const QString& requestId,
                                                 const QString& moduleName,
                                                 const QStringList& optionalNames,
                                                 const QVariantMap& optionalVersionPins,
                                                 bool trustPublishers)
{
    if (m_pendingAction.op != PendingOp::UninstallCascade || requestId.isEmpty() || m_pendingAction.intentRequestId != requestId) {
        tellRequestEnded(moduleName, /*install=*/false);
        return;
    }
    const PendingAction action = m_pendingAction;
    m_pendingAction = {};

    QPointer<PackageCoordinator> self(this);
    auto answer = [self, action, moduleName, optionalNames, optionalVersionPins,
                   trustPublishers](bool ok, const QString& err) {
        if (!self) return;
        // An uninstall that didn't finish is not approved as done: the requester hears why.
        if (!ok) {
            self->finishIntent(action.intentRequestId, false,
                               QStringLiteral("%1 was not uninstalled: %2").arg(moduleName, self->sayNotRemoved(action.askerIsOwn, moduleName, err)));
            return;
        }
        QVariantMap approved;
        approved.insert(QStringLiteral("approved"), true);
        approved.insert(QStringLiteral("optionalNames"), optionalNames);
        approved.insert(QStringLiteral("optionalVersionPins"), optionalVersionPins);
        approved.insert(QStringLiteral("trustPublishers"), trustPublishers);
        self->finishIntent(action.intentRequestId, true, QString(), approved,
                           [self, moduleName, asked = !action.intentRequestId.isEmpty()](bool taken) {
                               // Fable's F5: made, and nobody heard it: the person is told.
                               if (!self || !asked) return;
                               if (const auto n = logos::lcn::madeButNotHeard(moduleName, false, true, taken))
                                   emit self->changeNotice(n->title, moduleName, n->message);
                           });
    };
    whenStillAsked(action.intentRequestId, moduleName, [self, moduleName, answer]() {
        if (self) self->cascadeUnloadForPackage(moduleName, answer);
    });
}

void PackageCoordinator::confirmUninstallMultiCascade(const QString& requestId, const QStringList& moduleNames)
{
    const QString names = moduleNames.join(QStringLiteral(", "));
    if (m_pendingAction.op != PendingOp::MultiUninstallCascade || requestId.isEmpty() || m_pendingAction.intentRequestId != requestId) {
        tellRequestEnded(names, /*install=*/false);
        return;
    }
    const PendingAction action = m_pendingAction;
    m_pendingAction = {};

    QPointer<PackageCoordinator> self(this);
    auto answer = [self, action, names](const QStringList& failed) {
        if (!self) return;
        if (!failed.isEmpty()) {
            self->finishIntent(action.intentRequestId, false,
                               QStringLiteral("Not uninstalled: %1").arg(failed.join(QStringLiteral(", "))));
            return;
        }
        self->finishIntent(action.intentRequestId, true, QString(), QVariantMap{{QStringLiteral("approved"), true}},
                           [self, names, asked = !action.intentRequestId.isEmpty()](bool taken) {
                               if (!self || !asked) return;
                               if (const auto n = logos::lcn::madeButNotHeard(names, false, true, taken))
                                   emit self->changeNotice(n->title, names, n->message);
                           });
    };
    whenStillAsked(action.intentRequestId, names, [self, moduleNames, own = action.askerIsOwn, answer]() {
        if (self) self->uninstallEach(moduleNames, own, {}, answer);
    });
}

void PackageCoordinator::uninstallEach(QStringList names, bool askerIsOwn, QStringList failed,
                                       std::function<void(const QStringList&)> finish)
{
    if (names.isEmpty()) {
        finish(failed);
        return;
    }
    whenReadForAChange([this, names, askerIsOwn, failed, finish](bool read) mutable {
        if (!read) {   // the next ones could not be read either: said once, for all that are left
            const QString left = names.join(QStringLiteral(", "));
            failed << QStringLiteral("%1 (%2)").arg(left, sayNotRemoved(askerIsOwn, left, couldNotBeRead()));
            finish(failed);
            return;
        }
        const auto free = std::find_if(names.cbegin(), names.cend(), [this](const QString& name) { return whyNotRemoved(name).isEmpty(); });
        const QString n = names.takeAt(free == names.cend() ? 0 : free - names.cbegin());
        QPointer<PackageCoordinator> self(this);
        removeNow(n, [self, n, names, askerIsOwn, failed, finish](bool ok, const QString& err) mutable {
            if (!self) return;
            if (!ok) failed << QStringLiteral("%1 (%2)").arg(n, self->sayNotRemoved(askerIsOwn, n, err));
            self->uninstallEach(names, askerIsOwn, failed, finish);
        });
    });
}

void PackageCoordinator::cancelMultiUninstall(const QStringList&)
{
    if (m_pendingAction.op != PendingOp::MultiUninstallCascade) return;
    const PendingAction action = m_pendingAction;
    m_pendingAction = {};
    finishIntent(action.intentRequestId, false, QStringLiteral("cancelled"));
}

void PackageCoordinator::cancelPendingAction(const QString& moduleName)
{
    if (m_pendingAction.op == PendingOp::UninstallCascade && m_pendingAction.name == moduleName) {
        const PendingAction action = m_pendingAction;
        m_pendingAction = {};
        finishIntent(action.intentRequestId, false, QStringLiteral("cancelled"));
    }
}

void PackageCoordinator::refuseConfirmation(const QString& requestId, const QString& error)
{
    if (requestId.isEmpty()) return;
    if (m_pendingInstallRequestId == requestId) {
        m_pendingInstallRequestId.clear();
        m_pendingInstallName.clear();
    } else if (m_pendingAction.intentRequestId == requestId) {
        m_pendingAction = {};
    } else {
        return;
    }
    finishIntent(requestId, false, error);
}

void PackageCoordinator::whenReadForAChange(std::function<void(bool)> then)
{
    if (!m_coreModuleManager || !m_coreModuleManager->lcnRuntime()) then(true);
    else whenInstalledRead([this, then = std::move(then)] { then(!m_lastReadingFailed); });
}

void PackageCoordinator::cascadeUnloadForPackage(const QString& moduleName,
                                                 std::function<void(bool, const QString&)> done)
{
    whenReadForAChange([this, moduleName, done = std::move(done)](bool read) {
        if (read) removeNow(moduleName, done);
        else done(false, couldNotBeRead() + QStringLiteral(" Nothing was removed."));
    });
}

void PackageCoordinator::removeNow(const QString& moduleName, std::function<void(bool, const QString&)> done)
{
    // Asked before the app is closed (G1507): another package can have come that needs it.
    if (m_coreModuleManager && m_coreModuleManager->lcnRuntime()) {
        if (const QString why = whyNotRemoved(moduleName); !why.isEmpty()) {
            done(false, why + QStringLiteral(" Nothing was removed."));
            return;
        }
    }
    if (m_uiPluginManager)
        m_uiPluginManager->teardownUiPluginWidget(moduleName);

    if (m_coreModuleManager) {
        // The package's instances are the Runtime's (an app's backend is its pair's), never names
        // made from the package's. The steps that wait run away from the GUI thread, as the
        // install's do (Fable's smaller point on 70b4d0a).
        if (auto* lcn = m_coreModuleManager->lcnRuntime()) {
            lcn->uninstallPackageOffThread(moduleName, installedVersion(moduleName), this, std::move(done));
            return;
        }
        m_coreModuleManager->unloadModuleWithDependents(moduleName);
    }
    done(true, QString());
}

void PackageCoordinator::refreshTrustedPublishers()
{
    if (m_publisherKeyring) m_publisherKeyring->refresh();
}

void PackageCoordinator::removeTrustedPublisher(const QString& keyName)
{
    if (m_publisherKeyring) m_publisherKeyring->removePublisher(keyName);
}

QStringList PackageCoordinator::installedFromPublisher(const QString& did) const
{
    QStringList out;
    for (const QVariant& v : m_installedPackagesCache) {
        const QVariantMap pkg = v.toMap();
        const QString signer = pkg.value(QStringLiteral("signerKeyId"),
                                         pkg.value(QStringLiteral("signerDid"))).toString();
        if (!did.isEmpty() && signer == did)
            out.append(pkg.value(QStringLiteral("name")).toString());
    }
    return out;
}

QVariantList PackageCoordinator::trustedPublishers() const
{
    return m_publisherKeyring ? m_publisherKeyring->publishers() : QVariantList{};
}

QVariantMap PackageCoordinator::installedTrust(const QString& name) const
{
    const QVariantMap rec = installedRecord(name);
    if (rec.isEmpty() || !m_publisherKeyring) return {};
    logos::trust::Package pkg;
    pkg.name = name.toStdString();
    pkg.version = rec.value(QStringLiteral("version")).toString().toStdString();
    const QByteArray kidUtf8 = rec.value(QStringLiteral("signerKeyId"),
                                         rec.value(QStringLiteral("signerDid"))).toString().toUtf8();
    pkg.signer_kid.assign(reinterpret_cast<const std::uint8_t*>(kidUtf8.constData()),
                          reinterpret_cast<const std::uint8_t*>(kidUtf8.constData()) + kidUtf8.size());
    pkg.signer_public_key = logos::trust::decodePublicKey(
        rec.value(QStringLiteral("signerPublicKey")).toString());
    pkg.status = rec.value(QStringLiteral("signatureValid"), true).toBool()
        ? logos::trust::Status::Trusted
        : logos::trust::Status::Invalid;
    const auto sum = logos::trust::summarize({pkg}, m_publisherKeyring->document(), name.toStdString());
    return logos::trust::summaryToVariantMap(sum)
        .value(QStringLiteral("byName")).toMap().value(name).toMap();
}

bool PackageCoordinator::requesterIsBundled(const QString& requesterName) const
{
    return m_installTypeByModule.value(requesterName) == QLatin1String("embedded")
        || requesterName == QLatin1String("main_ui");
}

void PackageCoordinator::shellIntentEnded(const QString& dispatchId)
{
    if (m_pendingInstallRequestId == dispatchId) {
        m_pendingInstallRequestId.clear();
        m_pendingInstallName.clear();
        emit confirmationWithdrawn(dispatchId);
    }
    if (m_pendingAction.intentRequestId == dispatchId) {
        m_pendingAction = {};
        emit confirmationWithdrawn(dispatchId);
    }
}

void PackageCoordinator::refresh() { whenInstalledRead({}); }

void PackageCoordinator::whenInstalledRead(std::function<void()> then)
{
    if (then) m_waitingForInstalled.append(std::move(then));
    if (qEnvironmentVariableIsSet("LOGOS_MOCK_FIXTURE")) {
        loadFromMockFixture();
        tellInstalledRead(std::exchange(m_waitingForInstalled, {}));
        return;
    }
    m_installedAsked = true;
    readInstalled();
}

void PackageCoordinator::forgetInstalled()
{
    ++m_nodesLeft;
    if (std::exchange(m_dependencyDataReady, false)) emit dependencyDataReadyChanged();
    applyInstalledInventory({}, {}, /*read=*/false);
    refresh();
}

void PackageCoordinator::tellInstalledRead(const QList<std::function<void()>>& waiting)
{
    for (const auto& then : waiting) then();
}

void PackageCoordinator::readInstalled()
{
    if (m_readingInstalled) return;
    m_installedAsked = false;
    m_askAgain.stop();
    const auto waiting = std::exchange(m_waitingForInstalled, {});
    auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
    if (!lcn) {
        takeInstalled({}, {}, false);
        tellInstalledRead(waiting);
        return;
    }
    m_readingInstalled = true;
    if (!m_dependencyDataReady && !std::exchange(m_installedUnknown, true)) emit installedUnknownChanged();
    auto packages = std::make_shared<QVariantList>();
    auto modulesRead = std::make_shared<bool>(false);
    logos::lcn::runOffThread(
        this,
        [lcn, packages, modulesRead](QString* why) {
            *packages = lcn->listInstalledPackages(why);
            *modulesRead = lcn->readModules();   // takeInstalled() goes by both lists
            return why->isEmpty();
        },
        [this, packages, modulesRead, waiting, node = m_nodesLeft](bool, const QString& why) {
            m_readingInstalled = false;
            if (node != m_nodesLeft) {   // who waits, waits for what this node says
                m_waitingForInstalled = waiting + m_waitingForInstalled;
                readInstalled();
                return;
            }
            takeInstalled(*packages, why, *modulesRead);
            tellInstalledRead(waiting);
            if (m_installedAsked) readInstalled();
        });
}

void PackageCoordinator::setAppsLoading(bool loading)
{
    if (std::exchange(m_appsLoading, loading) != loading) emit appsLoadingChanged();
}

void PackageCoordinator::requestCatalog()
{
    if (m_catalogFetched || m_readingCatalog) return;
    if (qEnvironmentVariableIsSet("LOGOS_MOCK_FIXTURE")) {
        const QVariantMap calls = readMockFixtureCalls();
        applyCatalogRows(calls.value(QStringLiteral("package_downloader.getCatalog")).toList());
        m_repositories = calls.value(QStringLiteral("package_downloader.getRepositories")).toList();
        emit repositoriesChanged();
        catalogRead({});
        return;
    }
    auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr;
    if (!lcn) {
        catalogRead({});
        return;
    }
    m_readingCatalog = true;
    setAppsLoading(true);
    auto rows = std::make_shared<QVariantList>();
    logos::lcn::runOffThread(
        this,
        [lcn, rows](QString* why) {
            *rows = lcn->listAvailablePackages(why);
            return why->isEmpty();
        },
        [this, rows](bool ok, const QString& why) {
            m_readingCatalog = false;
            if (ok) applyCatalogRows(*rows);
            else qWarning().noquote() << "PackageCoordinator: the list of packages was not read:" << why;
            if (std::exchange(m_catalogAgain, false)) requestCatalog();
            else catalogRead(why);
        });
}

void PackageCoordinator::catalogRead(const QString& why)
{
    // What was not read is asked for again by whoever needs it next. Those who wait get their answer now all the same.
    m_catalogFetched = why.isEmpty();
    setAppsLoading(false);
    for (const auto& fn : std::exchange(m_waitingForCatalog, {})) {
        if (fn) fn();
    }
    if (std::exchange(m_tellCatalogRead, false))
        emit repositoryOperationCompleted(QStringLiteral("refresh"), QString(), why.isEmpty(), logos::lcn::withWayOut(why));
}

void PackageCoordinator::whenCatalogLoaded(std::function<void()> then)
{
    if (!then) return;
    if (m_catalogFetched) {
        then();
        return;
    }
    m_waitingForCatalog.append(std::move(then));
    requestCatalog();
}

void PackageCoordinator::loadFromMockFixture()
{
    const QVariantMap calls = readMockFixtureCalls();
    const QVariantList uiPlugins = calls.value(QStringLiteral("package_manager.getInstalledUiPlugins")).toList();
    const QVariantList installed = calls.value(QStringLiteral("package_manager.getInstalledPackages")).toList();
    applyInstalledInventory(installed, uiPlugins);

    const QVariantList repos = calls.value(QStringLiteral("package_downloader.getRepositories")).toList();
    if (!repos.isEmpty()) {
        m_repositories = repos;
        emit repositoriesChanged();
    }
    const QVariantList catalog = calls.value(QStringLiteral("package_downloader.getCatalog")).toList();
    if (!catalog.isEmpty()) {
        applyCatalogRows(catalog);
        m_catalogFetched = true;
    }
}

void PackageCoordinator::takeInstalled(QVariantList installed, const QString& why, bool modulesRead)
{
    QVariantList uiPlugins;
    bool read = true;
    m_unfinished.clear();

    if (auto* lcn = m_coreModuleManager ? m_coreModuleManager->lcnRuntime() : nullptr) {
        // No answer is not "nothing is installed": what was known stays. A node without a Package Manager has no packages, once it has
        // answered: before that its settings may not even have been read.
        read = why.isEmpty() || (lcn->hasAnswered() && !lcn->hasPackageManager());
        m_lastReadingFailed = !read;
        if (!read) {
            qWarning().noquote() << "PackageCoordinator: the installed packages could not be read, and are asked for again:" << why;
            installed = m_installedPackagesCache;
        }

        // [B1A-R10, b1-shell-module-plan.md §5.1] Join Package Manager `list_installed_packages`
        // with Runtime Control `list_modules` so Q5/B2 packages declaring a verified
        // `<view_module>/view.cbor` resource folder appear as UI apps in `uiPlugins` (visible in
        // Basecamp's sidebar and reachable via `basecamp://app/<pkg>`).
        QSet<QString> rcModules;
        const auto records = lcn->lastRows();
        for (const auto& rec : *records) {
            if (!rec.module.isEmpty()) rcModules.insert(rec.module);
        }

        QSet<QString> seenUi;
        for (const QVariant& v : installed) {
            const QVariantMap pkg = v.toMap();
            if (pkg.value(QStringLiteral("type")).toString() == QLatin1String("ui_qml")
                || !pkg.value(QStringLiteral("view")).toString().isEmpty()) {
                const QString n = pkg.value(QStringLiteral("name")).toString();
                if (!n.isEmpty()) seenUi.insert(n);
                uiPlugins.append(pkg);
                continue;
            }

            // Extract package identity & declared modules from PM `installed_package_record`.
            const QVariantMap identity = pkg.value(QStringLiteral("identity")).toMap();
            const QString pkgName = identity.value(QStringLiteral("package")).toString();
            const QString pkgVersion = identity.value(QStringLiteral("version")).toString();
            if (pkgName.isEmpty() || seenUi.contains(pkgName)) continue;

            QStringList pkgModules;
            for (const QVariant& mv : pkg.value(QStringLiteral("modules")).toList()) {
                const QString mn = mv.typeId() == QMetaType::QString
                    ? mv.toString()
                    : mv.toMap().value(QStringLiteral("module")).toString();
                if (!mn.isEmpty()) pkgModules << mn;
            }
            if (pkgModules.isEmpty()) continue;

            // Locate `<view_module>/view.cbor` among installed artifacts and validate via
            // `lcn_view_kit_core` (`O_NOFOLLOW` + `validateViewResourceFolder` + `QmlChecker`).
            std::optional<logos::lcn::ValidatedQ5ViewMeta> verifiedView;
            QString viewNotMade;
            for (const QVariant& av : pkg.value(QStringLiteral("artifacts")).toList()) {
                const QVariantMap art = av.toMap();
                const QString localPath = art.value(QStringLiteral("local_path")).toString();
                if (localPath.isEmpty()) continue;
                const QFileInfo fi(localPath);
                if (fi.fileName() != QLatin1String("view.cbor")) continue;
                const QDir viewDir = fi.dir();
                const QString viewMod = viewDir.dirName();
                if (!pkgModules.contains(viewMod)) continue;
                // Join with Runtime Control `list_modules` when live records are available:
                // only expose a Q5 view whose module has an instance in the Runtime.
                const bool isMade = rcModules.isEmpty() || rcModules.contains(viewMod);
                if (!isMade && !(read && modulesRead)) continue;   // it may have been made since

                std::string viewErr;
                auto meta = logos::lcn::ViewPackageVerifier::inspectVerifiedViewFolder(
                    viewMod.toStdString(), viewDir.absolutePath().toStdString(), &viewErr);
                if (!meta) {
                    qWarning().noquote() << "PackageCoordinator: skipping unverified Q5 view"
                                         << pkgName << viewMod << ":" << QString::fromStdString(viewErr);
                    continue;
                }
                if (!isMade) {
                    viewNotMade = viewMod;
                    continue;
                }
                verifiedView = std::move(*meta);
                break;
            }
            if (!verifiedView) {
                // Of two versions the first record is the highest, as everywhere here.
                if (!viewNotMade.isEmpty() && !m_unfinished.contains(pkgName)) m_unfinished.insert(pkgName, {pkgVersion, viewNotMade});
                continue;
            }

            // Pair with the package's backend module if declared (preferring `*_backend`).
            const QString viewModName = QString::fromStdString(verifiedView->viewModule);
            QString backendModName;
            for (const QString& m : pkgModules) {
                if (m == viewModName) continue;
                if (backendModName.isEmpty() || m.endsWith(QLatin1String("_backend"))) {
                    backendModName = m;
                }
            }

            QVariantMap info;
            info.insert(QStringLiteral("name"), pkgName);
            // `view.cbor` `title` is publisher/app-supplied text (`presentation-profile.md §4`),
            // tagged separately from the authenticated package identity (`name`).
            const QString appTitle = QString::fromStdString(verifiedView->title);
            info.insert(QStringLiteral("displayName"), appTitle.isEmpty() ? pkgName : appTitle);
            info.insert(QStringLiteral("displayNameUntrusted"), true);
            info.insert(QStringLiteral("version"), pkgVersion);
            info.insert(QStringLiteral("type"), QStringLiteral("ui_qml"));
            info.insert(QStringLiteral("view"), QString::fromStdString(verifiedView->entry));
            info.insert(QStringLiteral("viewModule"), viewModName);
            if (!backendModName.isEmpty()) {
                info.insert(QStringLiteral("backend"), backendModName);
            }
            info.insert(QStringLiteral("installDir"), QString::fromStdString(verifiedView->resourceDir));
            if (!verifiedView->icon.empty()) {
                info.insert(QStringLiteral("icon"), QString::fromStdString(verifiedView->icon));
            }
            info.insert(QStringLiteral("installType"), QStringLiteral("user"));
            info.insert(QStringLiteral("isInstalled"), true);
            info.insert(QStringLiteral("isQ5View"), true);

            seenUi.insert(pkgName);
            m_unfinished.remove(pkgName);
            uiPlugins.append(info);
        }

        // [B2 Wave 3, B2-C4, B1B-R3] Discover verified built-in Q5 views staged under
        // `<prefix>/Resources/share/logos-basecamp/builtins` (macOS `.app`) or
        // `<prefix>/share/logos-basecamp/builtins` (Linux / dev builds), joined with Runtime Control
        // `list_modules`, replacing legacy Stage 2 `mkEmbeddedUiApp` staging in B1.
        const QDir appBinDir(QCoreApplication::applicationDirPath());
        QDir builtinsDir(appBinDir.filePath(QStringLiteral("../Resources/share/logos-basecamp/builtins")));
        if (!builtinsDir.exists()) {
            builtinsDir = QDir(appBinDir.filePath(QStringLiteral("../share/logos-basecamp/builtins")));
        }
        if (builtinsDir.exists()) {
            for (const QFileInfo& appEntry : builtinsDir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
                const QString appId = appEntry.fileName();
                if (appId.isEmpty() || seenUi.contains(appId)) continue;
                const QDir appDir(appEntry.absoluteFilePath());
                const QFileInfo metaFi(appDir.filePath(QStringLiteral("builtin.json")));
                if (!metaFi.isFile()) continue;
                QFile mf(metaFi.absoluteFilePath());
                if (!mf.open(QIODevice::ReadOnly)) continue;
                const QJsonObject obj = QJsonDocument::fromJson(mf.readAll()).object();
                const QString viewMod = obj.value(QStringLiteral("view")).toString();
                const QString backendMod = obj.value(QStringLiteral("backend")).toString();
                if (viewMod.isEmpty()) continue;
                if (!rcModules.isEmpty() && !rcModules.contains(viewMod)) continue;

                const QDir viewDir(appDir.filePath(viewMod));
                std::string viewErr;
                auto meta = logos::lcn::ViewPackageVerifier::inspectVerifiedViewFolder(
                    viewMod.toStdString(), viewDir.absolutePath().toStdString(), &viewErr);
                if (!meta) {
                    qWarning().noquote() << "PackageCoordinator: skipping unverified built-in Q5 view"
                                         << appId << viewMod << ":" << QString::fromStdString(viewErr);
                    continue;
                }

                QVariantMap info;
                info.insert(QStringLiteral("name"), appId);
                const QString appTitle = QString::fromStdString(meta->title);
                info.insert(QStringLiteral("displayName"), appTitle.isEmpty() ? appId : appTitle);
                info.insert(QStringLiteral("displayNameUntrusted"), true);
                info.insert(QStringLiteral("type"), QStringLiteral("ui_qml"));
                info.insert(QStringLiteral("view"), QString::fromStdString(meta->entry));
                info.insert(QStringLiteral("viewModule"), viewMod);
                if (!backendMod.isEmpty()) {
                    info.insert(QStringLiteral("backend"), backendMod);
                }
                info.insert(QStringLiteral("installDir"), QString::fromStdString(meta->resourceDir));
                if (!meta->icon.empty()) {
                    info.insert(QStringLiteral("icon"), QString::fromStdString(meta->icon));
                }
                info.insert(QStringLiteral("installType"), QStringLiteral("embedded"));
                info.insert(QStringLiteral("isInstalled"), true);
                info.insert(QStringLiteral("isQ5View"), true);

                seenUi.insert(appId);
                uiPlugins.append(info);
            }
        }
    }

    scanLocalUiPlugins(uiPlugins);
    applyInstalledInventory(installed, uiPlugins, read);
    if (!read) m_askAgain.start();
}

void PackageCoordinator::scanLocalUiPlugins(QVariantList& uiPluginsOut) const
{
    QSet<QString> seen;
    for (const QVariant& v : uiPluginsOut)
        seen.insert(v.toMap().value(QStringLiteral("name")).toString());

    QStringList roots;
    roots << LogosBasecampPaths::embeddedPluginsDirectory();
    if (m_hostProfile.useUserModules)
        roots << LogosBasecampPaths::pluginsDirectory();
    for (const QString& r : m_hostProfile.uiPluginRoots)
        roots << r;

    for (int rootIdx = 0; rootIdx < roots.size(); ++rootIdx) {
        const QDir dir(roots.at(rootIdx));
        if (!dir.exists()) continue;
        const QString installTypeStr = (rootIdx == 0)
            ? QStringLiteral("embedded")
            : QStringLiteral("user");
        for (const QFileInfo& entry : dir.entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot)) {
            const QString appDir = entry.absoluteFilePath();
            const QString metaCbor = QDir(appDir).filePath(QStringLiteral("ui/basecamp-app.cbor"));
            const QString manifestJson = QDir(appDir).filePath(QStringLiteral("manifest.json"));
            QVariantMap info;

            if (QFileInfo::exists(metaCbor)) {
                QString err;
                if (auto meta = logos::lcn::BasecampAppMeta::parseFile(metaCbor, &err)) {
                    const QString name = entry.fileName();
                    if (seen.contains(name)) continue;
                    info = meta->toVariantMap();
                    info.insert(QStringLiteral("name"), name);
                    info.insert(QStringLiteral("type"), QStringLiteral("ui_qml"));
                    info.insert(QStringLiteral("view"), meta->mainQml);
                    info.insert(QStringLiteral("backend"), meta->backendModule);
                    info.insert(QStringLiteral("installDir"), appDir);
                    info.insert(QStringLiteral("installType"), installTypeStr);
                    info.insert(QStringLiteral("isInstalled"), true);
                    seen.insert(name);
                    uiPluginsOut.append(info);
                    continue;
                }
            }

            if (QFileInfo::exists(manifestJson)) {
                QByteArray bytes;
                if (logos::manifest::read(appDir, &bytes) == logos::manifest::Read::Ok) {
                    const QJsonObject obj = QJsonDocument::fromJson(bytes).object();
                    const QString name = obj.value(QStringLiteral("name")).toString(entry.fileName());
                    const QString view = obj.value(QStringLiteral("view")).toString();
                    if (name.isEmpty() || view.isEmpty() || seen.contains(name)) continue;
                    info = obj.toVariantMap();
                    info.remove(QStringLiteral("isQ5View"));   // says "from the package's record"; the app's own file cannot say that
                    info.insert(QStringLiteral("name"), name);
                    info.insert(QStringLiteral("type"), QStringLiteral("ui_qml"));
                    info.insert(QStringLiteral("installDir"), appDir);
                    info.insert(QStringLiteral("installType"), installTypeStr);
                    info.insert(QStringLiteral("isInstalled"), true);
                    seen.insert(name);
                    uiPluginsOut.append(info);
                }
            }
        }
    }
}

void PackageCoordinator::applyInstalledInventory(const QVariantList& installedPackages,
                                                 const QVariantList& uiPlugins, bool read)
{
    // Before the signals: a link and an opening app go by it.
    const bool unknown = !read && !m_dependencyDataReady;
    const bool changed = std::exchange(m_installedUnknown, unknown) != unknown;
    m_installedPackagesCache = installedPackages;
    m_installTypeByModule.clear();
    m_displayNameByModule.clear();
    m_installedVersionByName.clear();
    m_installedHashByName.clear();
    m_dependenciesByModule.clear();
    m_dependentsByModule.clear();

    auto ingest = [this](const QVariantMap& pkg) {
        const QString name = pkg.value(QStringLiteral("name")).toString();
        if (name.isEmpty()) return;
        const QString itype = pkg.value(QStringLiteral("installType")).toString();
        if (!itype.isEmpty()) m_installTypeByModule[name] = itype;
        const QString dn = pkg.value(QStringLiteral("displayName")).toString();
        if (!dn.isEmpty()) m_displayNameByModule[name] = dn;
        const QString ver = pkg.value(QStringLiteral("version")).toString();
        if (!ver.isEmpty()) m_installedVersionByName[name] = ver;
        const QString hash = pkg.value(QStringLiteral("hashes")).toMap().value(QStringLiteral("root")).toString();
        if (!hash.isEmpty()) m_installedHashByName[name] = hash;

        QStringList deps;
        for (const QVariant& d : pkg.value(QStringLiteral("dependencies")).toList()) {
            const QString depName = (d.typeId() == QMetaType::QString)
                ? d.toString()
                : d.toMap().value(QStringLiteral("name")).toString();
            if (!depName.isEmpty()) {
                deps.append(depName);
                auto& rev = m_dependentsByModule[depName];
                if (!rev.contains(name)) rev.append(name);
            }
        }
        m_dependenciesByModule[name] = deps;
    };

    for (const QVariant& v : installedPackages) ingest(v.toMap());
    for (const QVariant& v : uiPlugins) ingest(v.toMap());

    if (m_appsModel) {
        m_appsModel->mergeLocalOnlyInstalled(installedPackages);
        m_appsModel->replaceInstalledSet(m_installedVersionByName, m_installedHashByName);
    }

    emit uiPluginsFetched(uiPlugins);
    if (read) emit installedPackagesRead(installedPackages);

    if (read && !m_dependencyDataReady) {
        m_dependencyDataReady = true;
        emit dependencyDataReadyChanged();
    }
    if (changed) emit installedUnknownChanged();

    emit uiModulesChanged();
    emit coreModulesChanged();
    emit launcherAppsChanged();
}

void PackageCoordinator::applyCatalogRows(const QVariantList& catalog)
{
    if (m_appsModel) {
        m_appsModel->replaceCatalog(catalog);
        m_appsModel->replaceInstalledSet(m_installedVersionByName, m_installedHashByName);
    }
}

QSet<QString> PackageCoordinator::loadedNames() const
{
    QSet<QString> out;
    if (m_coreModuleManager) {
        for (const QString& m : m_coreModuleManager->loadedModules())
            out.insert(m);
    }
    if (m_uiPluginManager) {
        for (const QString& n : m_uiPluginManager->uiPluginMetadataSnapshot().keys()) {
            if (m_uiPluginManager->isUiAppLoaded(n)) out.insert(n);
        }
    }
    return out;
}

QStringList PackageCoordinator::dependentsOfBatch(const QStringList& names) const
{
    const QSet<QString> batch(names.cbegin(), names.cend());
    QSet<QString> out;
    for (const QString& n : names) {
        for (const QString& dep : m_dependentsByModule.value(n)) {
            if (!batch.contains(dep)) out.insert(dep);
        }
    }
    return out.values();
}

uninstallplan::Input PackageCoordinator::planInput(const QStringList& targets) const
{
    uninstallplan::Input input;
    input.targets = targets;
    for (auto it = m_dependenciesByModule.cbegin(); it != m_dependenciesByModule.cend(); ++it)
        input.dependencies.insert(it.key(), it.value());
    for (auto it = m_dependentsByModule.cbegin(); it != m_dependentsByModule.cend(); ++it)
        input.dependents.insert(it.key(), it.value());
    for (auto it = m_installTypeByModule.cbegin(); it != m_installTypeByModule.cend(); ++it) {
        input.installed.append(it.key());
        if (it.value() == QLatin1String("embedded"))
            input.embedded.insert(it.key());
    }
    return input;
}

QVariantMap PackageCoordinator::buildPlanPayload(const QStringList& batch,
                                                 const QStringList& installedDependents,
                                                 const QString& kind,
                                                 bool multi,
                                                 const QString& requestId,
                                                 const QString& requesterName) const
{
    const QSet<QString> loaded = loadedNames();
    const QSet<QString> targets(m_lastRequestedTargets.cbegin(), m_lastRequestedTargets.cend());

    QVariantList removable;
    for (const QString& n : batch) {
        removable.append(QVariantMap{
            {QStringLiteral("name"), n},
            {QStringLiteral("displayName"), displayNameFor(n)},
            {QStringLiteral("version"), installedVersion(n)},
            {QStringLiteral("isTarget"), targets.isEmpty() || targets.contains(n)},
            {QStringLiteral("isLoaded"), loaded.contains(n)},
        });
    }

    QVariantList deps;
    for (const QString& d : installedDependents) {
        deps.append(QVariantMap{
            {QStringLiteral("name"), d},
            {QStringLiteral("displayName"), displayNameFor(d)},
            {QStringLiteral("isLoaded"), loaded.contains(d)},
        });
    }

    return QVariantMap{
        {QStringLiteral("kind"), kind},
        {QStringLiteral("multi"), multi},
        {QStringLiteral("batch"), batch},
        {QStringLiteral("removable"), removable},
        {QStringLiteral("kept"), QVariantList{}},
        {QStringLiteral("dependents"), deps},
        {QStringLiteral("requestId"), requestId},
        {QStringLiteral("requesterName"), requesterName},
        {QStringLiteral("requesterBundled"), requesterIsBundled(requesterName)},
    };
}

QString PackageCoordinator::installedVersion(const QString& name) const
{
    const QString known = m_installedVersionByName.value(name);
    if (!known.isEmpty()) return known;
    for (const QVariant& v : m_installedPackagesCache)
        if (identityOf(v, "package") == name) return identityOf(v, "version");
    return {};
}

QString PackageCoordinator::whyNotRemoved(const QString& name, const QStringList& together) const
{
    // No package, whatever its own file says.
    if (m_installTypeByModule.value(name) == QLatin1String("embedded"))
        return QStringLiteral("%1 comes with Logos Basecamp and is not uninstalled.").arg(name);
    if (installedVersion(name).isEmpty()) return QStringLiteral("%1 is not among the installed packages.").arg(name);
    QStringList needing = neededBy(name);
    needing.removeIf([&together](const QString& n) { return together.contains(n); });
    return needing.isEmpty() ? QString() : QStringLiteral("%1 is needed by %2.").arg(name, needing.join(QStringLiteral(", ")));
}

QStringList PackageCoordinator::neededBy(const QString& name) const
{
    // In any version: the instances go by the names of their modules, and one can run a version that stays and is needed.
    QStringList needing;
    for (const QVariant& v : m_installedPackagesCache)
        for (const QVariant& needed : v.toMap().value(QStringLiteral("resolved_dependencies")).toList())
            if (identityOf(needed, "package") == name) needing << identityOf(v, "package");
    needing.removeDuplicates();
    return needing;
}

QStringList PackageCoordinator::modulesOf(const QString& package) const
{
    QStringList modules;
    for (const QVariant& v : m_installedPackagesCache) {
        if (identityOf(v, "package") != package) continue;
        for (const QVariant& m : v.toMap().value(QStringLiteral("modules")).toList()) modules << m.toMap().value(QStringLiteral("module")).toString();
    }
    modules.removeDuplicates();
    return modules;
}

QString PackageCoordinator::sayNotRemoved(bool askerIsOwn, const QString& name, const QString& why)
{
    const QString said = why.isEmpty() ? QStringLiteral("a step failed") : why;
    const bool isUnread = said.startsWith(couldNotBeRead());   // what was known before says nothing then
    if (!isUnread && neededBy(name).isEmpty() && !said.contains(QLatin1String("package-in-use"))) return said;   // the Package Manager's word for the same
    emit changeNotice(QStringLiteral("Not uninstalled"), name, said);
    return askerIsOwn || isUnread ? said : QStringLiteral("another app needs it");
}

QVariantMap PackageCoordinator::installedRecord(const QString& name) const
{
    for (const QVariant& v : m_installedPackagesCache) {
        const QVariantMap m = v.toMap();
        if (m.value(QStringLiteral("name")).toString() == name) return m;
    }
    return {};
}

void PackageCoordinator::refreshRepositories()
{
    if (qEnvironmentVariableIsSet("LOGOS_MOCK_FIXTURE")) {
        const QVariantMap calls = readMockFixtureCalls();
        m_repositories = calls.value(QStringLiteral("package_downloader.getRepositories")).toList();
    }
    emit repositoriesChanged();
}

void PackageCoordinator::refreshCatalogs()
{
    m_catalogFetched = false;
    m_tellCatalogRead = true;
    if (m_readingCatalog) m_catalogAgain = true;   // the one that is out may be from before the change
    else requestCatalog();
}

void PackageCoordinator::removeRepository(const QString& url)
{
    for (int i = 0; i < m_repositories.size(); ++i) {
        if (m_repositories.at(i).toMap().value(QStringLiteral("url")).toString() == url) {
            m_repositories.removeAt(i);
            break;
        }
    }
    emit repositoriesChanged();
    emit repositoryOperationCompleted(QStringLiteral("remove"), url, true, QString());
}

void PackageCoordinator::setRepositoryEnabled(const QString& url, bool enabled)
{
    for (int i = 0; i < m_repositories.size(); ++i) {
        QVariantMap r = m_repositories.at(i).toMap();
        if (r.value(QStringLiteral("url")).toString() == url) {
            r.insert(QStringLiteral("enabled"), enabled);
            m_repositories[i] = r;
            break;
        }
    }
    emit repositoriesChanged();
    emit repositoryOperationCompleted(QStringLiteral("toggle"), url, true, QString());
}

void PackageCoordinator::refreshDownloadSource()
{
    emit downloadSourceChanged();
}

void PackageCoordinator::setDownloadSource(const QString& source)
{
    if (m_downloadSource != source) {
        m_downloadSource = source;
        emit downloadSourceChanged();
    }
}

void PackageCoordinator::chooseOnboardingSource(const QString& source)
{
    setDownloadSource(source);
    completeOnboarding();
}

void PackageCoordinator::completeOnboarding()
{
    if (m_onboardingRequired) {
        m_onboardingRequired = false;
        emit onboardingRequiredChanged();
    }
}

void PackageCoordinator::retryStorage()
{
    m_storageError.clear();
    m_storageState = QStringLiteral("idle");
    emit storageStateChanged();
}

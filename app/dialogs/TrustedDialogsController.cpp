#include "TrustedDialogsController.h"
#include "SheetGate.h"
#include "TrustedCatalogueDialog.h"
#include "TrustedInstallDialog.h"
#include "TrustedIntentChooserDialog.h"
#include "TrustedNoticeDialog.h"
#include "TrustedUninstallDialog.h"
#include "lcn/HiddenWindow.h"

#include "../MainUIBackend.h"
#include "../lcn/OfflineCatalogue.h"
#include "../utils/CatalogueKey.h"

#include <QDebug>
#include <QDialog>
#include <QVariantList>
#include <QVariantMap>

#include <algorithm>
#include <utility>

namespace logos::dialogs {

namespace {

// On every sheet that installs or updates an app: what this build cannot hold an app back from.
void sayWhatCannotBeLimited(InstallDialogSpec& spec) {
#if defined(Q_OS_WIN)
    spec.unsandboxedBackendNotice = true;   // [O11, G1318] No OS sandbox placement yet: this covers the app's screen too.
#elif defined(Q_OS_MAC)
    spec.sharedWindowWhere = QStringLiteral("On macOS");
#elif defined(LOGOS_LINUX_FORM_B)
    spec.sharedWindowWhere = QStringLiteral("On this build");
#endif
}

}  // namespace

// Ends the sheet, one that waits too, which close() does not. The person's own no goes by reject(), which says `cancelled`.
static void withoutAnswer(QDialog* sheet) { sheet->done(QDialog::Rejected); }

// For a confirmation that an app asked for. The person's own has no request, and waits for as long as it takes.
std::function<void()> TrustedDialogsController::refusalOf(QDialog* sheet, const QString& requestId) {
    if (requestId.isEmpty()) return {};
    return [this, sheet, requestId]() {
        withoutAnswer(sheet);
        m_backend->refuseConfirmation(requestId, QLatin1String(logos::lcn::kWindowClosed));
    };
}

TrustedDialogsController::TrustedDialogsController(MainUIBackend* backend,
                                                   SheetGate& gate,
                                                   QWidget* parentWindow,
                                                   const lcn_trusted_qt_host_v1_t* hostTable,
                                                   QObject* parent)
    : QObject(parent),
      m_backend(backend),
      m_gate(gate),
      m_parentWindow(parentWindow),
      m_hostTable(hostTable) {
    if (!m_backend) return;

    // 1. Install gate (replaces QML `installGateDialog`).
    connect(m_backend, &MainUIBackend::installGateConfirmationRequested, this,
            [this](const QString& name, const QString& releaseTag, const QVariantList& depChanges,
                   const QString& requesterName, bool requesterBundled, bool /*depChangesResolved*/,
                   const QString& requestId, const QString& source, bool /*namesRequester*/) {
                InstallDialogSpec spec;
                spec.isUpgrade = false;
                spec.packageName = name;
                spec.version = releaseTag;
                spec.depChanges = depChanges;
                spec.requesterName = requesterName;
                spec.requesterBundled = requesterBundled;
                spec.requestId = requestId;
                spec.finishesSetup = m_backend->finishesSetup(requestId);
                if (spec.finishesSetup) spec.requesterName.clear();   // whoever asked, it was for the launch
                spec.sourceLabel = source;
                // The key that signed what is about to be installed: the sheet asks for trust in the one who has it.
                const QVariantMap trust = std::exchange(m_installTrust, {});
                if (trust.value(QStringLiteral("name")).toString() == name && trust.value(QStringLiteral("inspected")).toBool()) {
                    spec.verifiedSignerFingerprint = trust.value(QStringLiteral("signerFingerprint")).toString();
                    spec.verifiedPublisher = logos::catalogue::publisherOf(trust.value(QStringLiteral("signerPublicKey")).toString());
                }
                qInfo().noquote() << "basecamp: the sheet to install" << name << "names the key"
                                  << (spec.verifiedSignerFingerprint.isEmpty() ? QStringLiteral("(none)") : spec.verifiedSignerFingerprint);
                sayWhatCannotBeLimited(spec);
                spec.kept = m_backend->keptOf(requestId);

                auto* dlg = new TrustedInstallDialog(spec, m_parentWindow, m_hostTable);
                if (!dlg->isTrusted()) {
                    delete dlg;
                    m_backend->cancelInstallGate(name);
                    return;
                }
                m_activeInstall = dlg;
                connect(dlg, &TrustedInstallDialog::confirmed, this,
                        [this, dlg, requestId](const QString& pkg, bool trustPub) {
                            m_backend->chooseKept(requestId, dlg->chosenState());
                            m_backend->confirmInstallGate(requestId, pkg, {}, {}, trustPub);
                        });
                connect(dlg, &TrustedInstallDialog::cancelled, this,
                        [this](const QString& pkg) { m_backend->cancelInstallGate(pkg); });
                trackAndOpen(dlg, refusalOf(dlg, requestId));
            });

    // 2. Upgrade / downgrade / reinstall cascade (replaces QML `upgradeCascadeDialog`).
    connect(m_backend, &MainUIBackend::upgradeCascadeConfirmationRequested, this,
            [this](const QString& name, const QString& releaseTag, int mode,
                   const QStringList& /*installedDependents*/, const QStringList& loadedDependents,
                   const QVariantList& depChanges, const QString& requesterName,
                   bool requesterBundled, const QString& requestId) {
                InstallDialogSpec spec;
                spec.isUpgrade = true;
                spec.upgradeModeKind = mode;
                spec.packageName = name;
                spec.version = releaseTag;
                spec.loadedDependents = loadedDependents;
                spec.depChanges = depChanges;
                spec.requesterName = requesterName;
                spec.requesterBundled = requesterBundled;
                spec.requestId = requestId;
                sayWhatCannotBeLimited(spec);

                auto* dlg = new TrustedInstallDialog(spec, m_parentWindow, m_hostTable);
                if (!dlg->isTrusted()) {
                    delete dlg;
                    m_backend->cancelPendingAction(name);
                    return;
                }
                m_activeInstall = dlg;
                connect(dlg, &TrustedInstallDialog::confirmed, this,
                        [this, requestId](const QString& pkg, bool trustPub) {
                            m_backend->confirmUninstallCascade(requestId, pkg, {}, {}, trustPub);
                        });
                connect(dlg, &TrustedInstallDialog::cancelled, this,
                        [this](const QString& pkg) { m_backend->cancelPendingAction(pkg); });
                trackAndOpen(dlg, refusalOf(dlg, requestId));
            });

    connect(m_backend, &MainUIBackend::installTrustUpdated, this,
            [this](const QString& name, const QVariantMap& trust) {
                m_installTrust = trust;
                if (m_activeInstall && m_activeInstall->packageName() == name) {
                    m_activeInstall->updateTrustSummary(trust);
                }
            });

    // Closed for its app, not by the person: that is no answer. `finished` stays connected, for trackAndOpen().
    connect(m_backend, &MainUIBackend::confirmationWithdrawn, this, [this](const QString& requestId) {
        if (requestId.isEmpty()) return;
        const auto open = m_openDialogs;   // each one that is open: an unload's sheet may have come after it
        for (QDialog* dlg : open) {
            if (auto* install = qobject_cast<TrustedInstallDialog*>(dlg); install && install->requestId() == requestId) {
                withoutAnswer(install);
            } else if (auto* uninstall = qobject_cast<TrustedUninstallDialog*>(dlg); uninstall && uninstall->requestId() == requestId) {
                withoutAnswer(uninstall);
            }
        }
    });

    // 3. Uninstall plan & unload cascade (replaces QML `uninstallDialog` & `unloadCascadeDialog`).
    connect(m_backend, &MainUIBackend::uninstallPlanRequested, this, [this](const QVariantMap& plan) {
        UninstallDialogSpec spec;
        spec.isUnloadCascade = false;
        spec.isMulti = plan.value(QStringLiteral("multi")).toBool();
        spec.targets = plan.value(QStringLiteral("batch")).toStringList();
        if (spec.targets.isEmpty()) {
            const QString single = plan.value(QStringLiteral("targetName")).toString();
            if (!single.isEmpty()) spec.targets.append(single);
        }
        spec.requestId = plan.value(QStringLiteral("requestId")).toString();
        spec.stoppedModules = plan.value(QStringLiteral("stops")).toStringList();
        // The Runtime gives a removed instance's data to no other one by itself (RUNTIME, retirement). Where logosd can, the install sheet
        // offers it [G1508]. Whether an app has kept any is not known here.
        const bool several = spec.targets.size() > 1;
        spec.notPossible = plan.value(QStringLiteral("notPossible")).toString();
        if (!spec.notPossible.isEmpty())
            spec.stoppedModules.clear();
        else if (m_backend->givesKeptStatesBack())
            spec.retainedDataNotice = several
                ? QStringLiteral("What these apps have stored stays on this computer. If you install one of them again, Logos Basecamp offers it back.")
                : QStringLiteral("What this app has stored stays on this computer. If you install it again, Logos Basecamp offers it back.");
        else
            spec.retainedDataNotice = several
                ? QStringLiteral("What these apps have kept stays on this computer, but new installs do not get it.")
                : QStringLiteral("What this app has kept stays on this computer, but a new install does not get it.");

        auto* dlg = new TrustedUninstallDialog(spec, m_parentWindow, m_hostTable);
        if (!dlg->isTrusted()) {
            delete dlg;
            if (spec.isMulti) m_backend->cancelMultiUninstall(spec.targets);
            else if (!spec.targets.isEmpty()) m_backend->cancelPendingAction(spec.targets.first());
            return;
        }
        connect(dlg, &TrustedUninstallDialog::confirmed, this, [this](const UninstallDialogSpec& s) {
            if (s.isMulti) m_backend->confirmUninstallMultiCascade(s.requestId, s.targets);
            else if (!s.targets.isEmpty()) m_backend->confirmUninstallCascade(s.requestId, s.targets.first());
        });
        connect(dlg, &TrustedUninstallDialog::cancelled, this, [this](const UninstallDialogSpec& s) {
            if (s.isMulti) m_backend->cancelMultiUninstall(s.targets);
            else if (!s.targets.isEmpty()) m_backend->cancelPendingAction(s.targets.first());
        });
        trackAndOpen(dlg, refusalOf(dlg, spec.requestId));
    });

    connect(m_backend, &MainUIBackend::unloadCascadeConfirmationRequested, this,
            [this](const QString& name, const QStringList& loadedDependents) {
                UninstallDialogSpec spec;
                spec.isUnloadCascade = true;
                spec.targets = {name};
                spec.stoppedModules = loadedDependents;

                auto* dlg = new TrustedUninstallDialog(spec, m_parentWindow, m_hostTable);
                if (!dlg->isTrusted()) {
                    delete dlg;
                    m_backend->cancelPendingAction(name);
                    return;
                }
                connect(dlg, &TrustedUninstallDialog::confirmed, this,
                        [this, name](const UninstallDialogSpec&) { m_backend->confirmUnloadCascade(name); });
                connect(dlg, &TrustedUninstallDialog::cancelled, this,
                        [this, name](const UninstallDialogSpec&) { m_backend->cancelPendingAction(name); });
                trackAndOpen(dlg);
            });

    // 4. Intent chooser & install offer (replaces QML `intentChooserDialog` & `intentInstallDialog`).
    connect(m_backend, &MainUIBackend::intentChooserRequested, this,
            [this](const QString& dispatchId, const QString& intent, const QString& requesterName,
                   const QVariantList& providers) {
                IntentChooserSpec spec;
                spec.dispatchId = dispatchId;
                spec.intentName = intent;
                spec.requesterName = requesterName;
                spec.fromExternalLink = (requesterName == QLatin1String("link") ||
                                         requesterName.startsWith(QLatin1String("basecamp://")));
                for (const QVariant& v : providers) {
                    const QVariantMap m = v.toMap();
                    IntentProviderChoice c;
                    c.moduleName = m.value(QStringLiteral("moduleName")).toString();
                    if (c.moduleName.isEmpty()) c.moduleName = v.toString();
                    c.appTitle = m.value(QStringLiteral("displayName")).toString();
                    if (c.appTitle.isEmpty()) c.appTitle = m_backend->displayNameFor(c.moduleName);
                    spec.choices.append(c);
                }
                auto* dlg = new TrustedIntentChooserDialog(spec, m_parentWindow, m_hostTable);
                if (!dlg->isTrusted()) {
                    delete dlg;
                    m_backend->cancelIntentChooser(dispatchId);
                    return;
                }
                m_activeIntentChooser = dlg;
                connect(dlg, &TrustedIntentChooserDialog::providerChosen, this,
                        [this](const QString& did, const QString& prov) {
                            m_backend->resolveIntentChooser(did, prov);
                        });
                connect(dlg, &TrustedIntentChooserDialog::installRequested, this,
                        [this](const QString& intentName, const QString& prov) {
                            m_backend->offerInstallFor(intentName, prov);
                        });
                connect(dlg, &TrustedIntentChooserDialog::cancelled, this,
                        [this](const QString& did) { m_backend->cancelIntentChooser(did); });
                connect(dlg, &QDialog::finished, this, [this, dispatchId]() { m_backend->intentChooserClosed(dispatchId); });
                trackAndOpen(dlg, [this, dlg, dispatchId]() {
                    withoutAnswer(dlg);
                    m_backend->refuseIntentChooser(dispatchId, QLatin1String(logos::lcn::kWindowClosed));
                });
            });

    connect(m_backend, &MainUIBackend::intentChooserDismissed, this, [this](const QString& dispatchId) {
        if (m_activeIntentChooser && m_activeIntentChooser->dispatchId() == dispatchId) {
            withoutAnswer(m_activeIntentChooser);
        }
    });

    connect(m_backend, &MainUIBackend::intentInstallOffered, this,
            [this](const QString& intent, const QStringList& candidates, const QVariantList& /*details*/) {
                IntentChooserSpec spec;
                spec.intentName = intent;
                spec.installOfferMode = true;
                for (const QString& cand : candidates) {
                    IntentProviderChoice c;
                    c.moduleName = cand;
                    c.appTitle = m_backend->displayNameFor(cand);
                    c.installRequired = true;
                    spec.choices.append(c);
                }
                auto* dlg = new TrustedIntentChooserDialog(spec, m_parentWindow, m_hostTable);
                if (!dlg->isTrusted()) {
                    delete dlg;
                    return;
                }
                connect(dlg, &TrustedIntentChooserDialog::installRequested, this,
                        [this](const QString&, const QString& prov) {
                            m_backend->beginIntentInstall(prov);
                        });
                trackAndOpen(dlg);
            });

    // The publisher of an offline catalogue [G1479]. Only the button in the settings leads to it.
    connect(m_backend, &MainUIBackend::offlineCatalogueOffered, this, [this](const logos::lcn::CatalogueOffer& offer) {
        CatalogueDialogSpec spec;
        spec.publisher = logos::catalogue::publisherOf(offer.key.publicKey, offer.key);
        spec.keyName = offer.key.kid;
        spec.fingerprint = offer.fingerprint;
        spec.forTests = offer.key.forTests;
        for (const auto& app : offer.apps) spec.apps.append(CatalogueDialogSpec::App{app.package, app.version, app.before});
        spec.leaving = offer.leaving;

        auto* dlg = new TrustedCatalogueDialog(spec, m_parentWindow, m_hostTable);
        if (!dlg->isTrusted()) {
            delete dlg;
            m_backend->answerOfflineCatalogue(false);
            return;
        }
        connect(dlg, &TrustedCatalogueDialog::confirmed, this, [this]() { m_backend->answerOfflineCatalogue(true); });
        connect(dlg, &TrustedCatalogueDialog::cancelled, this, [this]() { m_backend->answerOfflineCatalogue(false); });
        trackAndOpen(dlg);
    });

    // 5. Informational error / missing-deps notices (replaces QML notice dialogs).
    connect(m_backend, &MainUIBackend::missingDepsPopupRequested, this,
            [this](const QString& name, const QVariantList& blockers, const QString& summary) {
                QStringList items;
                for (const QVariant& b : blockers) {
                    const QVariantMap m = b.toMap();
                    const QString bName = m.value(QStringLiteral("name")).toString();
                    const QString detail = m.value(QStringLiteral("detail")).toString();
                    items.append(detail.isEmpty() ? bName : QStringLiteral("%1 — %2").arg(bName, detail));
                }
                auto* dlg = new TrustedNoticeDialog(
                    QStringLiteral("Logos Basecamp — Missing Dependencies"),
                    QStringLiteral("\"%1\" cannot be loaded (%2).").arg(name, summary),
                    QString(), items, m_parentWindow, m_hostTable);
                openNotice(dlg);
            });

    connect(m_backend, &MainUIBackend::installFailureNoticeRequested, this,
            [this](const QString& name, const QString& errorMessage) {
                auto* dlg = new TrustedNoticeDialog(
                    QStringLiteral("Logos Basecamp — Install Failed"),
                    QStringLiteral("\"%1\" could not be installed.").arg(name),
                    errorMessage, {}, m_parentWindow, m_hostTable);
                openNotice(dlg);
            });

    connect(m_backend, &MainUIBackend::loadFailureNoticeRequested, this,
            [this](const QString& name, const QString& errorMessage) {
                auto* dlg = new TrustedNoticeDialog(
                    QStringLiteral("Logos Basecamp — Couldn't Load App"),
                    QStringLiteral("\"%1\" failed to load.").arg(name),
                    errorMessage, {}, m_parentWindow, m_hostTable);
                openNotice(dlg);
            });

    connect(m_backend, &MainUIBackend::startupNoticeRequested, this,
            [this](const QString& title, const QString& name, const QString& message) {
                auto* dlg = new TrustedNoticeDialog(
                    title.isEmpty() ? QStringLiteral("Logos Basecamp") : title,
                    name, message, {}, m_parentWindow, m_hostTable);
                openNotice(dlg);
            });
}

TrustedDialogsController::~TrustedDialogsController() {
    closeAll();
}

void TrustedDialogsController::closeAll() {
    auto list = std::move(m_openDialogs);
    m_openDialogs.clear();
    m_activeInstall = nullptr;
    m_activeIntentChooser = nullptr;
    for (const QPointer<QDialog>& p : list) {
        if (p) {
            p->disconnect(this);
            p->reject();
            delete p.data();
        }
    }
    if (m_backend) {
        m_backend->setOverlayActive(false);
    }
}

int TrustedDialogsController::openDialogCount() const {
    int count = 0;
    for (const QPointer<QDialog>& p : m_openDialogs) {
        if (p && p->isVisible()) ++count;
    }
    return count;
}

void TrustedDialogsController::trackAndOpen(QDialog* dlg, std::function<void()> refused) {
    if (!dlg) return;
    m_openDialogs.append(dlg);
    if (m_backend) m_backend->setOverlayActive(true);

    connect(dlg, &QDialog::finished, this, [this, dlg](int) {
        m_openDialogs.removeAll(QPointer<QDialog>(dlg));
        if (m_backend && openDialogCount() == 0) {
            m_backend->setOverlayActive(false);
        }
        dlg->deleteLater();
    });

    // Now, or once the person sees the window: SheetGate.h.
    if (refused) m_gate.openForApp(dlg, std::move(refused));
    else m_gate.open(dlg);
}

// A person who comes back after days finds each notice once, and no endless row of them.
void TrustedDialogsController::openNotice(TrustedNoticeDialog* notice) {
    if (!notice->isTrusted()) { delete notice; return; }
    if (!m_gate.isFree()) {
        const bool there = std::any_of(m_openDialogs.cbegin(), m_openDialogs.cend(), [notice](const QPointer<QDialog>& p) {
            const auto* other = qobject_cast<const TrustedNoticeDialog*>(p.data());
            return other && !other->isVisible() && other->text() == notice->text();
        });
        if (there || m_gate.waiting() >= SheetGate::kMostWaiting) {
            qWarning().noquote() << "basecamp: a notice is left out," << (there ? "it waits already:" : "too many wait:") << notice->text();
            delete notice;
            return;
        }
    }
    trackAndOpen(notice);
}

}  // namespace logos::dialogs

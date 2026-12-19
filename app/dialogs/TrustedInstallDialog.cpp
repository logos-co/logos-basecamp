#include "TrustedInstallDialog.h"
#include "TrustedDialogUtil.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

bool TrustedInstallDialog::isOsEnforcedPermission(const QString& perm) {
    QString p = perm.trimmed().toLower();
    if (p.startsWith(QLatin1String("logos-core-nim."))) {
        p = p.mid(15);
    }
    // Strip optional detail suffix (e.g. "fs-read (/path)" or "net-outbound:443").
    const int sep = p.indexOf(QLatin1Char(' '));
    if (sep > 0) p = p.left(sep);
    const int colon = p.indexOf(QLatin1Char(':'));
    if (colon > 0) p = p.left(colon);
    return p == QLatin1String("fs-read") ||
           p == QLatin1String("fs-write") ||
           p == QLatin1String("net-outbound") ||
           p == QLatin1String("net-listen") ||
           p == QLatin1String("process-spawn") ||
           p == QLatin1String("resource-limits") ||
           p == QLatin1String("display");
}

TrustedInstallDialog::TrustedInstallDialog(const InstallDialogSpec& spec,
                                           QWidget* parent,
                                           const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent), m_spec(spec) {
    setObjectName(spec.isUpgrade ? QStringLiteral("trustedUpgradeDialog")
                                 : QStringLiteral("trustedInstallDialog"));

    QString verb = QStringLiteral("Install");
    if (spec.isUpgrade) {
        if (spec.upgradeModeKind == 1) verb = QStringLiteral("Downgrade");
        else if (spec.upgradeModeKind == 2) verb = QStringLiteral("Reinstall");
        else verb = QStringLiteral("Upgrade");
    }
    setWindowTitle(QStringLiteral("Logos Basecamp — %1 Package?").arg(verb));
    setMinimumWidth(480);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    const QString heading = spec.version.isEmpty()
        ? QStringLiteral("%1 package \"%2\"?").arg(verb, spec.packageName)
        : QStringLiteral("%1 package \"%2\" (v%3)?").arg(verb, spec.packageName, spec.version);
    auto* headingLbl = makePlainLabel(heading, this, "trustedInstallHeading");
    QFont hf = headingLbl->font();
    hf.setBold(true);
    hf.setPointSize(hf.pointSize() + 1);
    headingLbl->setFont(hf);
    root->addWidget(headingLbl);

    // Authenticated requester provenance (kept apart from consumer authority, SPEC BCP l.387).
    if (!spec.requesterName.isEmpty()) {
        const QString reqText = spec.requesterBundled
            ? QStringLiteral("Requested by: %1 (ships with Logos)").arg(spec.requesterName)
            : QStringLiteral("Requested by: %1 (third-party app)").arg(spec.requesterName);
        root->addWidget(makePlainLabel(reqText, this, "trustedInstallRequester"));
    }

    if (!spec.sourceLabel.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Source: %1").arg(spec.sourceLabel),
                                       this, "trustedInstallSource"));
    }

    if (!spec.verifiedSignerFingerprint.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("Verified signer key: %1").arg(spec.verifiedSignerFingerprint),
            this, "trustedInstallSigner"));
    }

    if (!spec.manifestCommitmentHex.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("Manifest commitment: %1").arg(spec.manifestCommitmentHex),
            this, "trustedInstallCommitment"));
    }

    m_trustLabel = makePlainLabel(QString(), this, "trustedInstallTrustSummary");
    m_trustLabel->setVisible(false);
    root->addWidget(m_trustLabel);

    // [O11, G1318] Prominent authenticated Windows unsandboxed-backend & shared-window warning,
    // rendered strictly OUTSIDE the untrusted publisher description box (`Qt::PlainText`).
    if (spec.unsandboxedBackendNotice) {
        auto* warnBox = new QFrame(this);
        warnBox->setObjectName(QStringLiteral("trustedInstallWindowsUnsandboxedWarning"));
        warnBox->setFrameShape(QFrame::StyledPanel);
        warnBox->setFrameShadow(QFrame::Sunken);
        auto* warnLayout = new QVBoxLayout(warnBox);
        warnLayout->setContentsMargins(10, 8, 10, 8);
        warnLayout->setSpacing(6);

        auto* warnTitle = makePlainLabel(
            QStringLiteral("Windows security notice — unsandboxed execution"),
            warnBox, "trustedInstallWindowsUnsandboxedTitle");
        QFont wf = warnTitle->font();
        wf.setBold(true);
        warnTitle->setFont(wf);
        warnLayout->addWidget(warnTitle);

        warnLayout->addWidget(makePlainLabel(
            QStringLiteral(
                "On Windows, Logos Core does not yet isolate app backends in an OS sandbox. "
                "Installing this package allows its native code to run with your full Windows "
                "user account permissions (unsandboxed process placement on the plain host), "
                "including access to your files, network, other processes, logosd's files, and "
                "Logos Basecamp's process (including approvals and passwords). UI views admitted "
                "to the \"ui\" group also share Logos Basecamp's window and process. Individual "
                "file, network, and process permission requests are not enforced on Windows."),
            warnBox, "trustedInstallWindowsUnsandboxedBody"));
        root->addWidget(warnBox);
    }

    if (!spec.requestedPermissions.isEmpty()) {
        QStringList enforcedPerms;
        QStringList unenforcedOsPerms;
        for (const QString& p : spec.requestedPermissions) {
            if (spec.unsandboxedBackendNotice && isOsEnforcedPermission(p)) {
                unenforcedOsPerms.append(p);
            } else {
                enforcedPerms.append(p);
            }
        }
        if (!enforcedPerms.isEmpty()) {
            root->addWidget(makePlainLabel(QStringLiteral("Requested permissions:"), this,
                                           "trustedInstallPermissionsHeading"));
            auto* permList = new QListWidget(this);
            permList->setObjectName(QStringLiteral("trustedInstallPermissions"));
            permList->setMaximumHeight(90);
            permList->setSelectionMode(QAbstractItemView::NoSelection);
            for (const QString& p : enforcedPerms) {
                permList->addItem(p);
            }
            root->addWidget(permList);
        }
        if (!unenforcedOsPerms.isEmpty()) {
            root->addWidget(makePlainLabel(
                QStringLiteral("Manifest-declared permissions (NOT enforced on Windows — runs unsandboxed):"),
                this, "trustedInstallUnenforcedPermissionsHeading"));
            auto* osPermList = new QListWidget(this);
            osPermList->setObjectName(QStringLiteral("trustedInstallUnenforcedPermissions"));
            osPermList->setMaximumHeight(90);
            osPermList->setSelectionMode(QAbstractItemView::NoSelection);
            for (const QString& p : unenforcedOsPerms) {
                osPermList->addItem(p);
            }
            root->addWidget(osPermList);
        }
    }

    if (!spec.loadedDependents.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Running dependents to be temporarily stopped:"), this));
        auto* depList = new QListWidget(this);
        depList->setObjectName(QStringLiteral("trustedInstallLoadedDependents"));
        depList->setMaximumHeight(90);
        depList->setSelectionMode(QAbstractItemView::NoSelection);
        for (const QString& d : spec.loadedDependents) {
            depList->addItem(d);
        }
        root->addWidget(depList);
    }

    if (!spec.depChanges.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Resolved dependency changes:"), this));
        auto* changeList = new QListWidget(this);
        changeList->setObjectName(QStringLiteral("trustedInstallDepChanges"));
        changeList->setMaximumHeight(110);
        changeList->setSelectionMode(QAbstractItemView::NoSelection);
        for (const QVariant& item : spec.depChanges) {
            const QVariantMap m = item.toMap();
            const QString line = QStringLiteral("[%1] %2 %3")
                .arg(m.value(QStringLiteral("action")).toString(),
                     m.value(QStringLiteral("name")).toString(),
                     m.value(QStringLiteral("toVersion")).toString());
            changeList->addItem(line.trimmed());
        }
        root->addWidget(changeList);
    }

    // Untrusted publisher description visibly separated from authenticated metadata (SPEC BCP l.386).
    if (!spec.publisherDescription.isEmpty()) {
        root->addWidget(makeUntrustedMessageBox(
            QStringLiteral("Publisher description (unverified text):"),
            spec.publisherDescription,
            this,
            "trustedInstallPublisherDesc"));
    }

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);

    m_cancelBtn = new QPushButton(tr("Cancel"), this);
    m_cancelBtn->setObjectName(QStringLiteral("trustedInstallCancel"));
    connect(m_cancelBtn, &QPushButton::clicked, this, &TrustedInstallDialog::reject);

    m_confirmBtn = new QPushButton(verb, this);
    m_confirmBtn->setObjectName(QStringLiteral("trustedInstallConfirm"));
    m_confirmBtn->setAutoDefault(false);
    m_confirmBtn->setDefault(false);
    connect(m_confirmBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        m_trustRequested = false;
        emit confirmed(m_spec.packageName, false);
        accept();
    });

    m_trustAndConfirmBtn = new QPushButton(QStringLiteral("Trust & %1").arg(verb), this);
    m_trustAndConfirmBtn->setObjectName(QStringLiteral("trustedInstallTrustAndConfirm"));
    m_trustAndConfirmBtn->setAutoDefault(false);
    m_trustAndConfirmBtn->setDefault(false);
    m_trustAndConfirmBtn->setVisible(false);
    connect(m_trustAndConfirmBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        m_trustRequested = true;
        emit confirmed(m_spec.packageName, true);
        accept();
    });

    btnRow->addWidget(m_cancelBtn);
    btnRow->addWidget(m_confirmBtn);
    btnRow->addWidget(m_trustAndConfirmBtn);
    root->addLayout(btnRow);

    m_trusted = configureTrustedDialog(this, hostTable, m_cancelBtn);
    if (!m_trusted) {
        m_confirmBtn->setEnabled(false);
        m_trustAndConfirmBtn->setEnabled(false);
    }
}

void TrustedInstallDialog::updateTrustSummary(const QVariantMap& trust) {
    const bool blocked = trust.value(QStringLiteral("blocked")).toBool();
    const bool pending = trust.value(QStringLiteral("pending")).toBool();
    const bool canTrust = trust.value(QStringLiteral("canTrust")).toBool();
    const bool needsPrompt = trust.value(QStringLiteral("needsPrompt")).toBool();
    const QString summary = trust.value(QStringLiteral("summary")).toString();

    if (!summary.isEmpty()) {
        m_trustLabel->setText(summary);
        m_trustLabel->setVisible(true);
    }
    m_confirmBtn->setEnabled(m_trusted && !blocked && !pending);
    m_trustAndConfirmBtn->setVisible(needsPrompt && canTrust && !blocked && !pending);
    m_trustAndConfirmBtn->setEnabled(m_trusted && !blocked && !pending);
}

void TrustedInstallDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit cancelled(m_spec.packageName);
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

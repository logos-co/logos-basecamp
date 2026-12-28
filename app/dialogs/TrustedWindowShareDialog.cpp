#include "TrustedWindowShareDialog.h"
#include "TrustedDialogUtil.h"

#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

TrustedWindowShareDialog::TrustedWindowShareDialog(const WindowShareDialogSpec& spec,
                                                   QWidget* parent,
                                                   const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent), m_spec(spec) {
    setObjectName(QStringLiteral("trustedWindowShareDialog"));
    setWindowTitle(QStringLiteral("Logos Basecamp — Trust App to Share Window?"));
    setMinimumWidth(500);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    const QString heading = QStringLiteral("Trust \"%1\" to share Basecamp's window?").arg(
        spec.packageName.isEmpty() ? spec.moduleName : spec.packageName);
    auto* headingLbl = makePlainLabel(heading, this, "trustedWindowShareHeading");
    QFont hf = headingLbl->font();
    hf.setBold(true);
    hf.setPointSize(hf.pointSize() + 1);
    headingLbl->setFont(hf);
    root->addWidget(headingLbl);

    // Authenticated package/module/signer identity (never app-supplied text).
    if (!spec.moduleName.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("View module: %1").arg(spec.moduleName),
            this, "trustedWindowShareModule"));
    }
    if (!spec.packageName.isEmpty()) {
        const QString pkgText = spec.packageVersion.isEmpty()
            ? QStringLiteral("Package: %1").arg(spec.packageName)
            : QStringLiteral("Package: %1 (v%2)").arg(spec.packageName, spec.packageVersion);
        root->addWidget(makePlainLabel(pkgText, this, "trustedWindowSharePackage"));
    }
    if (!spec.verifiedSignerFingerprint.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("Verified signer key: %1").arg(spec.verifiedSignerFingerprint),
            this, "trustedWindowShareSigner"));
    }
    root->addWidget(makePlainLabel(
        QStringLiteral("Host group: %1").arg(spec.groupName.isEmpty() ? QStringLiteral("ui") : spec.groupName),
        this, "trustedWindowShareGroup"));

    // Plain-words shared-process security warning (`docs/presentation-profile.md` §5).
    auto* warnBox = new QFrame(this);
    warnBox->setObjectName(QStringLiteral("trustedWindowShareWarningBox"));
    warnBox->setFrameShape(QFrame::StyledPanel);
    warnBox->setFrameShadow(QFrame::Sunken);
    auto* warnLayout = new QVBoxLayout(warnBox);
    warnLayout->setContentsMargins(10, 8, 10, 8);
    warnLayout->setSpacing(6);

    auto* warnTitle = makePlainLabel(
        QStringLiteral("Shared window and process security notice"),
        warnBox, "trustedWindowShareWarningTitle");
    QFont wf = warnTitle->font();
    wf.setBold(true);
    warnTitle->setFont(wf);
    warnLayout->addWidget(warnTitle);

    warnLayout->addWidget(makePlainLabel(
        QStringLiteral(
            "On this platform, views share Logos Basecamp's window and process. "
            "If you trust this app, it can do anything Logos Basecamp can, including "
            "approving grants, installing packages, and reading passwords typed into "
            "Logos Basecamp. Only trust apps from publishers you trust completely."),
        warnBox, "trustedWindowShareWarningBody"));

    if (spec.restartRequired) {
        warnLayout->addWidget(makePlainLabel(
            QStringLiteral(
                "Admitting this app requires restarting Basecamp's window group so the "
                "updated trust takes effect. The window closes and comes back. If it is not "
                "back within a minute, start Logos Basecamp again."),
            warnBox, "trustedWindowShareRestartNotice"));
    }
    root->addWidget(warnBox);

    // Optional untrusted app-supplied title framed explicitly apart from authenticated facts.
    if (!spec.untrustedAppTitle.isEmpty()) {
        root->addWidget(makeUntrustedMessageBox(
            QStringLiteral("App-supplied display title (not verified by Logos Basecamp):"),
            spec.untrustedAppTitle,
            this,
            "trustedWindowShareUntrustedTitle"));
    }

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);

    m_cancelBtn = new QPushButton(QStringLiteral("Cancel"), this);
    m_cancelBtn->setObjectName(QStringLiteral("trustedWindowShareCancelButton"));
    m_approveBtn = new QPushButton(
        spec.restartRequired ? QStringLiteral("Trust && Restart Basecamp")
                             : QStringLiteral("Trust App"),
        this);
    m_approveBtn->setObjectName(QStringLiteral("trustedWindowShareApproveButton"));

    buttons->addWidget(m_cancelBtn);
    buttons->addWidget(m_approveBtn);
    root->addLayout(buttons);

    connect(m_cancelBtn, &QPushButton::clicked, this, &TrustedWindowShareDialog::reject);
    connect(m_approveBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        emit approved(m_spec.moduleName);
        accept();
    });

    m_trusted = configureTrustedDialog(this, hostTable, m_cancelBtn);
}

void TrustedWindowShareDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit cancelled(m_spec.moduleName);
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

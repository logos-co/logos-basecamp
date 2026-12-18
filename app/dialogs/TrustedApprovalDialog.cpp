#include "TrustedApprovalDialog.h"
#include "TrustedDialogUtil.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

TrustedApprovalDialog::TrustedApprovalDialog(const ApprovalDialogSpec& spec,
                                             QWidget* parent,
                                             const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent) {
    setObjectName(QStringLiteral("trustedApprovalDialog"));
    setWindowTitle(QStringLiteral("Logos Basecamp — Approve Permission?"));
    setMinimumWidth(440);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    auto* heading = makePlainLabel(QStringLiteral("Approve access request?"), this, "trustedApprovalHeading");
    QFont hf = heading->font();
    hf.setBold(true);
    heading->setFont(hf);
    root->addWidget(heading);

    root->addWidget(makePlainLabel(
        QStringLiteral("Consumer instance: %1").arg(spec.consumerInstance),
        this, "trustedApprovalConsumer"));
    root->addWidget(makePlainLabel(
        QStringLiteral("Target / permission: %1").arg(spec.targetProvider),
        this, "trustedApprovalTarget"));
    if (!spec.scopeSummary.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("Scope / constraints: %1").arg(spec.scopeSummary),
            this, "trustedApprovalScope"));
    }
    if (!spec.requesterProvenance.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("Requested via: %1").arg(spec.requesterProvenance),
            this, "trustedApprovalRequester"));
    }
    if (!spec.untrustedReason.isEmpty()) {
        root->addWidget(makeUntrustedMessageBox(
            QStringLiteral("Reason supplied by app:"),
            spec.untrustedReason,
            this,
            "trustedApprovalReason"));
    }

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);

    m_denyBtn = new QPushButton(tr("Deny"), this);
    m_denyBtn->setObjectName(QStringLiteral("trustedApprovalDeny"));
    connect(m_denyBtn, &QPushButton::clicked, this, &TrustedApprovalDialog::reject);

    m_approveBtn = new QPushButton(tr("Approve"), this);
    m_approveBtn->setObjectName(QStringLiteral("trustedApprovalApprove"));
    m_approveBtn->setAutoDefault(false);
    m_approveBtn->setDefault(false);
    connect(m_approveBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        emit approved();
        accept();
    });

    btnRow->addWidget(m_denyBtn);
    btnRow->addWidget(m_approveBtn);
    root->addLayout(btnRow);

    m_trusted = configureTrustedDialog(this, hostTable, m_denyBtn);
    if (!m_trusted) {
        m_approveBtn->setEnabled(false);
    }
}

void TrustedApprovalDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit denied();
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

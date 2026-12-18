#include "ConsentPromptDialog.h"
#include "TrustedDialogUtil.h"

#include <QFormLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

namespace {

QString titleForPurpose(ConsentPurpose p) {
    switch (p) {
        case ConsentPurpose::Unlock:
            return QStringLiteral("Enter password");
        case ConsentPurpose::Create:
            return QStringLiteral("Create password");
        case ConsentPurpose::Enter:
            return QStringLiteral("Enter secret");
    }
    return QStringLiteral("Enter secret");
}

QString fieldLabelForPurpose(ConsentPurpose p) {
    switch (p) {
        case ConsentPurpose::Unlock:
            return QStringLiteral("Password:");
        case ConsentPurpose::Create:
            return QStringLiteral("New password:");
        case ConsentPurpose::Enter:
            return QStringLiteral("Secret:");
    }
    return QStringLiteral("Secret:");
}

}  // namespace

ConsentPromptDialog::ConsentPromptDialog(const ConsentPromptViewModel& vm,
                                         QWidget* parent,
                                         const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent),
      m_purpose(vm.purpose),
      m_minBytes(vm.minBytes < 1u ? 1u : vm.minBytes),
      m_maxBytes(vm.maxBytes == 0u || vm.maxBytes > 1024u ? 1024u : vm.maxBytes) {
    if (m_minBytes > m_maxBytes) {
        m_minBytes = m_maxBytes;
    }

    setObjectName(QStringLiteral("consentPromptDialog"));
    const QString heading = titleForPurpose(m_purpose);
    setWindowTitle(QStringLiteral("Logos Basecamp — ") + heading);
    setMinimumWidth(420);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    auto* titleLbl = makePlainLabel(heading, this, "consentPromptHeading");
    QFont tf = titleLbl->font();
    tf.setBold(true);
    tf.setPointSize(tf.pointSize() + 2);
    titleLbl->setFont(tf);
    root->addWidget(titleLbl);

    // Authenticated caller badge — strictly shell-derived, never caller-supplied (§2.1).
    auto* callerLbl = makePlainLabel(
        QStringLiteral("Requested by %1").arg(vm.authenticatedCallerBadge),
        this,
        "consentPromptCallerBadge");
    root->addWidget(callerLbl);

    // Untrusted caller-supplied message — visibly framed & Qt::PlainText (§2.1, BCP l.386).
    root->addWidget(makeUntrustedMessageBox(
        QStringLiteral("Message from app:"),
        vm.untrustedMessage,
        this,
        "consentPromptAppMessage"));

    auto* form = new QFormLayout();
    form->setSpacing(8);

    m_primary = new SecretInputWidget(this);
    m_primary->setObjectName(QStringLiteral("consentPromptPrimaryInput"));
    m_primary->setMaxBytes(m_maxBytes);
    connect(m_primary, &SecretInputWidget::secretChanged, this, &ConsentPromptDialog::recheck);
    connect(m_primary, &SecretInputWidget::returnPressed, this, &ConsentPromptDialog::handlePrimaryReturn);
    connect(m_primary, &SecretInputWidget::byteLimitReached, this, [this]() {
        m_problem->setText(tr("Maximum length is %1 bytes.").arg(m_maxBytes));
        m_problem->setVisible(true);
    });
    form->addRow(makePlainLabel(fieldLabelForPurpose(m_purpose), this, "consentPromptPrimaryLabel"), m_primary);

    if (m_purpose == ConsentPurpose::Create) {
        m_confirm = new SecretInputWidget(this);
        m_confirm->setObjectName(QStringLiteral("consentPromptConfirmInput"));
        m_confirm->setMaxBytes(m_maxBytes);
        connect(m_confirm, &SecretInputWidget::secretChanged, this, &ConsentPromptDialog::recheck);
        connect(m_confirm, &SecretInputWidget::returnPressed, this, &ConsentPromptDialog::handleOkClicked);
        form->addRow(makePlainLabel(QStringLiteral("Confirm password:"), this, "consentPromptConfirmLabel"),
                     m_confirm);
    }

    root->addLayout(form);

    m_problem = makePlainLabel(QString(), this, "consentPromptProblem");
    m_problem->setVisible(false);
    root->addWidget(m_problem);

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);

    m_cancelBtn = new QPushButton(tr("Cancel"), this);
    m_cancelBtn->setObjectName(QStringLiteral("consentPromptCancel"));
    connect(m_cancelBtn, &QPushButton::clicked, this, &ConsentPromptDialog::reject);

    m_okBtn = new QPushButton(tr("OK"), this);
    m_okBtn->setObjectName(QStringLiteral("consentPromptOk"));
    m_okBtn->setAutoDefault(false);
    m_okBtn->setDefault(false);
    connect(m_okBtn, &QPushButton::clicked, this, &ConsentPromptDialog::handleOkClicked);

    btnRow->addWidget(m_cancelBtn);
    btnRow->addWidget(m_okBtn);
    root->addLayout(btnRow);

    // Register with single-image LcnQt::guard_widgets before showing; Cancel is default button.
    m_trusted = configureTrustedDialog(this, hostTable, m_cancelBtn);

    recheck();
    m_primary->setFocus();
}

ConsentPromptDialog::~ConsentPromptDialog() {
    wipeInputs();
}

std::vector<std::uint8_t> ConsentPromptDialog::takeSecret() {
    std::vector<std::uint8_t> secret = m_primary ? m_primary->takeSecret() : std::vector<std::uint8_t>{};
    if (m_confirm) m_confirm->wipe();
    return secret;
}

void ConsentPromptDialog::wipeInputs() noexcept {
    if (m_primary) m_primary->wipe();
    if (m_confirm) m_confirm->wipe();
}

QString ConsentPromptDialog::problemText() const {
    return m_problem ? m_problem->text() : QString();
}

void ConsentPromptDialog::reject() {
    wipeInputs();
    QDialog::reject();
}

void ConsentPromptDialog::recheck() {
    QString why;
    bool valid = true;
    const std::size_t bytes = m_primary ? m_primary->byteLength() : 0u;
    if (bytes > m_maxBytes) {
        why = tr("Value exceeds %1 bytes.").arg(m_maxBytes);
        valid = false;
    } else if (bytes < m_minBytes) {
        if (bytes > 0u) {
            why = tr("Value must be at least %1 bytes.").arg(m_minBytes);
        }
        valid = false;
    } else if (m_confirm && !m_primary->equalsSecret(*m_confirm)) {
        if (!m_confirm->isEmpty()) {
            why = tr("The two entries do not match.");
        }
        valid = false;
    }

    m_problem->setText(why);
    m_problem->setVisible(!why.isEmpty());
    m_okBtn->setEnabled(valid && m_trusted);
}

void ConsentPromptDialog::handlePrimaryReturn() {
    if (m_confirm) {
        m_confirm->setFocus();
        return;
    }
    handleOkClicked();
}

void ConsentPromptDialog::handleOkClicked() {
    recheck();
    if (m_okBtn && m_okBtn->isEnabled()) {
        accept();
    } else if (m_confirm && m_primary && !m_primary->equalsSecret(*m_confirm)) {
        // Normative §1.1: create asks again inline on mismatch without closing.
        m_problem->setText(tr("The two entries do not match."));
        m_problem->setVisible(true);
    }
}

}  // namespace logos::dialogs

#include "TrustedIntentChooserDialog.h"
#include "TrustedDialogUtil.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

TrustedIntentChooserDialog::TrustedIntentChooserDialog(const IntentChooserSpec& spec,
                                                       QWidget* parent,
                                                       const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent), m_spec(spec) {
    setObjectName(spec.installOfferMode ? QStringLiteral("trustedIntentInstallDialog")
                                        : QStringLiteral("trustedIntentChooserDialog"));
    setWindowTitle(spec.installOfferMode
        ? QStringLiteral("Logos Basecamp — Install App for Action?")
        : QStringLiteral("Logos Basecamp — Choose App"));
    setMinimumWidth(440);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    const QString requesterLine = spec.fromExternalLink
        ? QStringLiteral("Requested by: External link (basecamp://)")
        : (spec.requesterName.isEmpty()
               ? QStringLiteral("Requested by: Logos Basecamp")
               : QStringLiteral("Requested by: %1").arg(spec.requesterName));
    root->addWidget(makePlainLabel(requesterLine, this, "trustedIntentRequester"));
    root->addWidget(makePlainLabel(QStringLiteral("Intent: %1").arg(spec.intentName),
                                   this, "trustedIntentName"));

    m_list = new QListWidget(this);
    m_list->setObjectName(QStringLiteral("trustedIntentProviderList"));
    m_list->setMaximumHeight(160);
    for (const IntentProviderChoice& c : spec.choices) {
        QString label = c.moduleName;
        if (!c.appTitle.isEmpty() && c.appTitle != c.moduleName) {
            label += QStringLiteral(" — app title: \"%1\"").arg(c.appTitle);
        }
        if (c.installRequired) {
            label += QStringLiteral(" [install required]");
        }
        auto* item = new QListWidgetItem(label, m_list);
        item->setData(Qt::UserRole, c.moduleName);
        item->setData(Qt::UserRole + 1, c.installRequired);
    }
    if (m_list->count() > 0) {
        m_list->setCurrentRow(0);
    }
    root->addWidget(m_list);

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);

    m_cancelBtn = new QPushButton(tr("Cancel"), this);
    m_cancelBtn->setObjectName(QStringLiteral("trustedIntentCancel"));
    connect(m_cancelBtn, &QPushButton::clicked, this, &TrustedIntentChooserDialog::reject);

    m_chooseBtn = new QPushButton(spec.installOfferMode ? tr("Install") : tr("Choose"), this);
    m_chooseBtn->setObjectName(QStringLiteral("trustedIntentChoose"));
    m_chooseBtn->setAutoDefault(false);
    m_chooseBtn->setDefault(false);
    m_chooseBtn->setEnabled(m_list->count() > 0);
    connect(m_chooseBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        QListWidgetItem* item = m_list->currentItem();
        if (!item) return;
        m_answered = true;
        const QString provider = item->data(Qt::UserRole).toString();
        const bool needsInstall = item->data(Qt::UserRole + 1).toBool();
        if (m_spec.installOfferMode || needsInstall) {
            emit installRequested(m_spec.intentName, provider);
        } else {
            emit providerChosen(m_spec.dispatchId, provider);
        }
        accept();
    });

    btnRow->addWidget(m_cancelBtn);
    btnRow->addWidget(m_chooseBtn);
    root->addLayout(btnRow);

    m_trusted = configureTrustedDialog(this, hostTable, m_cancelBtn);
    if (!m_trusted) {
        m_chooseBtn->setEnabled(false);
    }
}

void TrustedIntentChooserDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit cancelled(m_spec.dispatchId);
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

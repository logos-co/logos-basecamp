#include "TrustedUninstallDialog.h"
#include "TrustedDialogUtil.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

TrustedUninstallDialog::TrustedUninstallDialog(const UninstallDialogSpec& spec,
                                               QWidget* parent,
                                               const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent), m_spec(spec) {
    const bool isPossible = spec.notPossible.isEmpty();
    setObjectName(spec.isUnloadCascade ? QStringLiteral("trustedUnloadCascadeDialog")
                                       : QStringLiteral("trustedUninstallDialog"));
    setWindowTitle(spec.isUnloadCascade
        ? QStringLiteral("Logos Basecamp — Unload Dependent Modules?")
        : isPossible ? QStringLiteral("Logos Basecamp — Uninstall Package?")
                     : QStringLiteral("Logos Basecamp — Uninstall Not Possible"));
    setMinimumWidth(440);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    const QString targetList = spec.targets.join(QStringLiteral(", "));
    const QString heading = spec.isUnloadCascade
        ? QStringLiteral("Unload \"%1\" and stop running dependents?").arg(targetList)
        : isPossible ? QStringLiteral("Uninstall %1?").arg(targetList)
                     : QStringLiteral("Uninstalling %1 is not possible").arg(targetList);
    auto* headingLbl = makePlainLabel(heading, this, "trustedUninstallHeading");
    QFont hf = headingLbl->font();
    hf.setBold(true);
    headingLbl->setFont(hf);
    root->addWidget(headingLbl);
    if (!isPossible) root->addWidget(makePlainLabel(spec.notPossible, this, "trustedUninstallNotPossible"));

    if (!spec.stoppedModules.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Modules that will be stopped:"), this));
        auto* list = new QListWidget(this);
        list->setObjectName(QStringLiteral("trustedUninstallStoppedList"));
        list->setMaximumHeight(110);
        list->setSelectionMode(QAbstractItemView::NoSelection);
        for (const QString& m : spec.stoppedModules) {
            list->addItem(m);
        }
        root->addWidget(list);
    }

    if (!spec.retainedDataNotice.isEmpty()) {
        root->addWidget(makePlainLabel(spec.retainedDataNotice, this, "trustedUninstallRetainedNotice"));
    }

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);

    m_cancelBtn = new QPushButton(isPossible ? tr("Cancel") : tr("Close"), this);
    m_cancelBtn->setObjectName(QStringLiteral("trustedUninstallCancel"));
    connect(m_cancelBtn, &QPushButton::clicked, this, &TrustedUninstallDialog::reject);

    m_confirmBtn = new QPushButton(spec.isUnloadCascade ? tr("Unload All") : tr("Uninstall"), this);
    m_confirmBtn->setObjectName(QStringLiteral("trustedUninstallConfirm"));
    m_confirmBtn->setAutoDefault(false);
    m_confirmBtn->setDefault(false);
    connect(m_confirmBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        emit confirmed(m_spec);
        accept();
    });

    btnRow->addWidget(m_cancelBtn);
    btnRow->addWidget(m_confirmBtn);
    root->addLayout(btnRow);

    m_trusted = configureTrustedDialog(this, hostTable, m_cancelBtn);
    if (!m_trusted || !isPossible) {
        m_confirmBtn->setEnabled(false);
    }
    m_confirmBtn->setVisible(isPossible);
}

void TrustedUninstallDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit cancelled(m_spec);
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

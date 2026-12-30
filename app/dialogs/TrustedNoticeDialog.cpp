#include "TrustedNoticeDialog.h"
#include "TrustedDialogUtil.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

TrustedNoticeDialog::TrustedNoticeDialog(const QString& title,
                                         const QString& heading,
                                         const QString& detailText,
                                         const QStringList& items,
                                         QWidget* parent,
                                         const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent),
      m_text((QStringList{title, heading, detailText} + items).join(QLatin1Char('\n'))) {
    setObjectName(QStringLiteral("trustedNoticeDialog"));
    setWindowTitle(title.isEmpty() ? QStringLiteral("Logos Basecamp") : title);
    setMinimumWidth(420);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    if (!heading.isEmpty()) {
        auto* h = makePlainLabel(heading, this, "trustedNoticeHeading");
        QFont hf = h->font();
        hf.setBold(true);
        h->setFont(hf);
        root->addWidget(h);
    }

    if (!detailText.isEmpty()) {
        root->addWidget(makePlainLabel(detailText, this, "trustedNoticeDetail"));
    }

    if (!items.isEmpty()) {
        auto* list = new QListWidget(this);
        list->setObjectName(QStringLiteral("trustedNoticeItems"));
        list->setMaximumHeight(140);
        list->setSelectionMode(QAbstractItemView::NoSelection);
        for (const QString& it : items) {
            list->addItem(it);
        }
        root->addWidget(list);
    }

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);
    m_okBtn = new QPushButton(tr("OK"), this);
    m_okBtn->setObjectName(QStringLiteral("trustedNoticeOk"));
    connect(m_okBtn, &QPushButton::clicked, this, &QDialog::accept);
    btnRow->addWidget(m_okBtn);
    root->addLayout(btnRow);

    m_trusted = configureTrustedDialog(this, hostTable, m_okBtn);
}

}  // namespace logos::dialogs

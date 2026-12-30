#include "QuitFailedDialog.h"
#include "TrustedDialogUtil.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

QuitFailedDialog::QuitFailedDialog(QWidget* parent, const lcn_trusted_qt_host_v1_t* hostTable) : QDialog(parent) {
    setObjectName(QStringLiteral("quitFailedDialog"));
    setWindowTitle(QStringLiteral("Logos Basecamp — Could Not Quit"));
    setMinimumWidth(420);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    auto* heading = makePlainLabel(QStringLiteral("Basecamp could not quit"), this, "quitFailedHeading");
    QFont font = heading->font();
    font.setBold(true);
    font.setPointSize(font.pointSize() + 1);
    heading->setFont(font);
    root->addWidget(heading);
    root->addWidget(makePlainLabel(QStringLiteral("Logos Core did not end it, so Basecamp goes on. Apps that were open may have been stopped."),
                                   this, "quitFailedBody"));

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_retry = new QPushButton(QStringLiteral("Try again"), this);
    m_retry->setObjectName(QStringLiteral("quitFailedRetryButton"));
    m_keep = new QPushButton(QStringLiteral("Keep open"), this);
    m_keep->setObjectName(QStringLiteral("quitFailedKeepButton"));
    buttons->addWidget(m_retry);
    buttons->addWidget(m_keep);
    root->addLayout(buttons);

    connect(m_keep, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_retry, &QPushButton::clicked, this, &QDialog::accept);

    m_trusted = configureTrustedDialog(this, hostTable, m_keep);
}

}  // namespace logos::dialogs

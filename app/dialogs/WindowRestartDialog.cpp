#include "WindowRestartDialog.h"
#include "TrustedDialogUtil.h"

#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::dialogs {

WindowRestartDialog::WindowRestartDialog(const QString& app, QWidget* parent, const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent) {
    setObjectName(QStringLiteral("windowRestartDialog"));
    setWindowTitle(QStringLiteral("Logos Basecamp — Restart Window?"));
    setMinimumWidth(460);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    auto* heading = makePlainLabel(QStringLiteral("Restart the window to open \"%1\"?").arg(app), this, "windowRestartHeading");
    QFont font = heading->font();
    font.setBold(true);
    font.setPointSize(font.pointSize() + 1);
    heading->setFont(font);
    root->addWidget(heading);

    // The minute is also how long the next window opens the app by itself (ReopenApp.h).
    root->addWidget(makePlainLabel(
        QStringLiteral("Logos Basecamp's window has to restart before this app can open for the first time. That is needed only once for each "
                       "app you install. The window closes with all open apps, then comes back and opens this app. If it is not back within "
                       "a minute, start Logos Basecamp again."),
        this, "windowRestartBody"));

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_notNow = new QPushButton(QStringLiteral("Not now"), this);
    m_notNow->setObjectName(QStringLiteral("windowRestartNotNowButton"));
    m_restart = new QPushButton(QStringLiteral("Restart window"), this);
    m_restart->setObjectName(QStringLiteral("windowRestartButton"));
    buttons->addWidget(m_notNow);
    buttons->addWidget(m_restart);
    root->addLayout(buttons);

    connect(m_notNow, &QPushButton::clicked, this, &WindowRestartDialog::reject);
    connect(m_restart, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        emit restartChosen();
        accept();
    });

    m_trusted = configureTrustedDialog(this, hostTable, m_notNow);
}

void WindowRestartDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit postponed();
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

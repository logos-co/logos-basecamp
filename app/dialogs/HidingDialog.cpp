#include "HidingDialog.h"
#include "TrustedDialogUtil.h"

#include <QDir>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QSettings>
#include <QVBoxLayout>

namespace logos::dialogs {

namespace {

QString stateFile(const QString& userDir) { return QDir(userDir).filePath(QStringLiteral("window.ini")); }

const QString kExplained = QStringLiteral("x/explained");

}  // namespace

HidingDialog::HidingDialog(bool withIcon, QWidget* parent, const lcn_trusted_qt_host_v1_t* hostTable) : QDialog(parent) {
    setObjectName(QStringLiteral("hidingDialog"));
    setWindowTitle(QStringLiteral("Logos Basecamp — Close Window"));
    setMinimumWidth(420);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    auto* heading = makePlainLabel(QStringLiteral("Basecamp keeps running"), this, "hidingHeading");
    QFont font = heading->font();
    font.setBold(true);
    font.setPointSize(font.pointSize() + 1);
    heading->setFont(font);
    root->addWidget(heading);

#if defined(Q_OS_WIN)
    const QString where = QStringLiteral("Its icon stays beside the clock. Windows may keep it behind the arrow there. Click it to get the window back.");
#else
    const QString where = QStringLiteral("Its icon stays in the panel. Click it to get the window back.");
#endif
    root->addWidget(makePlainLabel(withIcon ? where : QStringLiteral("Start Basecamp again to get the window back."), this, "hidingBody"));

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_quit = new QPushButton(QStringLiteral("Quit Basecamp"), this);
    m_quit->setObjectName(QStringLiteral("hidingQuitButton"));
    m_close = new QPushButton(QStringLiteral("Close the window"), this);
    m_close->setObjectName(QStringLiteral("hidingCloseButton"));
    buttons->addWidget(m_quit);
    buttons->addWidget(m_close);
    root->addLayout(buttons);

    connect(m_close, &QPushButton::clicked, this, &QDialog::reject);
    connect(m_quit, &QPushButton::clicked, this, &QDialog::accept);

    m_trusted = configureTrustedDialog(this, hostTable, m_close);
}

bool HidingDialog::wasShown(const QString& userDir) {
    return QSettings(stateFile(userDir), QSettings::IniFormat).value(kExplained).toBool();
}

void HidingDialog::setShown(const QString& userDir) {
    QDir().mkpath(userDir);   // QSettings makes no folder
    QSettings(stateFile(userDir), QSettings::IniFormat).setValue(kExplained, true);
}

}  // namespace logos::dialogs

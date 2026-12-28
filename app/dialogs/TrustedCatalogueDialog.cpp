#include "TrustedCatalogueDialog.h"
#include "TrustedDialogUtil.h"

#include <QEvent>
#include <QFrame>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QVBoxLayout>

#include <algorithm>

namespace logos::dialogs {

namespace {

QLabel* bold(QLabel* label, int larger = 0) {
    QFont font = label->font();
    font.setBold(true);
    font.setPointSize(font.pointSize() + larger);
    label->setFont(font);
    return label;
}

}  // namespace

TrustedCatalogueDialog::TrustedCatalogueDialog(const CatalogueDialogSpec& spec, QWidget* parent, const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent) {
    setObjectName(QStringLiteral("trustedCatalogueDialog"));
    setWindowTitle(QStringLiteral("Logos Basecamp — Add Offline Catalogue?"));
    setMinimumWidth(480);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    root->addWidget(bold(makePlainLabel(QStringLiteral("Trust the publisher of these apps?"), this, "trustedCatalogueHeading"), 1));

    if (spec.forTests) {
        auto* box = new QFrame(this);
        box->setObjectName(QStringLiteral("trustedCatalogueForTestsWarning"));
        box->setFrameShape(QFrame::StyledPanel);
        box->setFrameShadow(QFrame::Sunken);
        auto* layout = new QVBoxLayout(box);
        layout->setContentsMargins(10, 8, 10, 8);
        layout->setSpacing(6);
        layout->addWidget(bold(makePlainLabel(QStringLiteral("For tests only"), box, "trustedCatalogueForTestsTitle")));
        layout->addWidget(makePlainLabel(
            QStringLiteral("This Logos Basecamp is not a release. It accepts a key that everybody has, so anybody can make an app that it "
                           "takes for one of these. Do not add this catalogue where you work."),
            box, "trustedCatalogueForTestsBody"));
        root->addWidget(box);
    }

    root->addWidget(makePlainLabel(QStringLiteral("Publisher: %1 (%2)").arg(spec.publisher, spec.keyName), this, "trustedCataloguePublisher"));
    root->addWidget(makePlainLabel(QStringLiteral("Fingerprint of its key: %1").arg(spec.fingerprint), this, "trustedCatalogueFingerprint"));
    root->addWidget(makePlainLabel(
        QStringLiteral("From now on, Logos Basecamp accepts these apps when they are signed with this key, in this version and in others:"),
        this, "trustedCatalogueMeaning"));

    // Every one of them: the person can scroll, and nothing is summed up.
    auto* apps = new QListWidget(this);
    apps->setObjectName(QStringLiteral("trustedCatalogueApps"));
    apps->setSelectionMode(QAbstractItemView::NoSelection);
    apps->setTextElideMode(Qt::ElideNone);
    for (const auto& app : spec.apps)
        apps->addItem(app.before.isEmpty() ? QStringLiteral("%1 %2").arg(app.name, app.version)
                                           : QStringLiteral("%1 %2 (the list has %3 now)").arg(app.name, app.version, app.before));
    constexpr int kRows = 10;
    const int row = std::max(apps->sizeHintForRow(0), apps->fontMetrics().height());
    apps->setFixedHeight(row * std::clamp(static_cast<int>(spec.apps.size()), 1, kRows) + 2 * apps->frameWidth() + 4);
    root->addWidget(apps);
    if (spec.apps.size() > kRows)
        root->addWidget(makePlainLabel(QStringLiteral("There are %1. Scroll to see all of them.").arg(spec.apps.size()), this, "trustedCatalogueCount"));

    if (!spec.leaving.isEmpty())
        root->addWidget(makePlainLabel(
            QStringLiteral("This list replaces the one that you have. No longer in it: %1. If you installed one of them, it stays. The "
                           "publisher stays trusted for all of them.")
                .arg(spec.leaving.join(QStringLiteral(", "))),
            this, "trustedCatalogueLeaving"));
    root->addWidget(makePlainLabel(QStringLiteral("This installs nothing. Logos Basecamp asks you again for each app that you install."), this,
                                   "trustedCatalogueNothingInstalled"));

    auto* buttons = new QHBoxLayout();
    buttons->addStretch(1);
    m_cancel = new QPushButton(QStringLiteral("Cancel"), this);
    m_cancel->setObjectName(QStringLiteral("trustedCatalogueCancel"));
    m_add = new QPushButton(QStringLiteral("Trust and add"), this);
    m_add->setObjectName(QStringLiteral("trustedCatalogueAdd"));
    m_add->setAutoDefault(false);
    m_add->setDefault(false);
    buttons->addWidget(m_cancel);
    buttons->addWidget(m_add);
    root->addLayout(buttons);

    connect(m_cancel, &QPushButton::clicked, this, &TrustedCatalogueDialog::reject);
    connect(m_add, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        emit confirmed();
        accept();
    });

    m_trusted = configureTrustedDialog(this, hostTable, m_cancel);
    m_cancel->setFocus();   // not the list, which would look as if one app were chosen
    if (!m_trusted) m_add->setEnabled(false);
}

// As TrustedInstallDialog: no line of a wrapped text is hidden, the sheet grows instead.
bool TrustedCatalogueDialog::event(QEvent* event) {
    const auto type = event->type();
    const bool done = QDialog::event(event);
    // Only after these: an answered sheet is deleted in here (QEvent::DeferredDelete), and is gone when this comes back.
    if ((type == QEvent::Show || type == QEvent::Resize || type == QEvent::LayoutRequest) && layout()) {
        const int needed = std::min(layout()->totalHeightForWidth(width()), screen()->availableGeometry().height());
        if (height() < needed) resize(width(), needed);
    }
    return done;
}

void TrustedCatalogueDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit cancelled();
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

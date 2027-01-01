#include "TrustedInstallDialog.h"
#include "TrustedDialogUtil.h"

#include <QCheckBox>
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

// One row is marked at all times, and what is marked is what the Yes means: a click with Ctrl (Cmd) takes the mark away in Qt's own list. One
// below the rows changes nothing.
class OneMarked final : public QListWidget {
public:
    using QListWidget::QListWidget;

protected:
    QItemSelectionModel::SelectionFlags selectionCommand(const QModelIndex& at, const QEvent*) const override {
        return at.isValid() ? QItemSelectionModel::ClearAndSelect : QItemSelectionModel::NoUpdate;
    }
};

}  // namespace

bool TrustedInstallDialog::isOsEnforcedPermission(const QString& perm) {
    QString p = perm.trimmed().toLower();
    if (p.startsWith(QLatin1String("logos-core-nim."))) {
        p = p.mid(15);
    }
    // Strip optional detail suffix (e.g. "fs-read (/path)" or "net-outbound:443").
    const int sep = p.indexOf(QLatin1Char(' '));
    if (sep > 0) p = p.left(sep);
    const int colon = p.indexOf(QLatin1Char(':'));
    if (colon > 0) p = p.left(colon);
    return p == QLatin1String("fs-read") ||
           p == QLatin1String("fs-write") ||
           p == QLatin1String("net-outbound") ||
           p == QLatin1String("net-listen") ||
           p == QLatin1String("process-spawn") ||
           p == QLatin1String("resource-limits") ||
           p == QLatin1String("display");
}

TrustedInstallDialog::TrustedInstallDialog(const InstallDialogSpec& spec,
                                           QWidget* parent,
                                           const lcn_trusted_qt_host_v1_t* hostTable)
    : QDialog(parent), m_spec(spec) {
    setObjectName(spec.isUpgrade ? QStringLiteral("trustedUpgradeDialog")
                                 : QStringLiteral("trustedInstallDialog"));

    QString verb = QStringLiteral("Install");
    if (spec.isUpgrade) {
        if (spec.upgradeModeKind == 1) verb = QStringLiteral("Downgrade");
        else if (spec.upgradeModeKind == 2) verb = QStringLiteral("Reinstall");
        else verb = QStringLiteral("Upgrade");
    } else if (spec.finishesSetup) {
        verb = QStringLiteral("Set Up");
    }
    setWindowTitle(QStringLiteral("Logos Basecamp — %1 Package?").arg(verb));
    setMinimumWidth(480);

    auto* root = new QVBoxLayout(this);
    root->setSpacing(10);
    root->setContentsMargins(16, 16, 16, 16);

    const QString what = spec.finishesSetup ? QStringLiteral("Finish setting up") : verb;
    const QString heading = spec.version.isEmpty()
        ? QStringLiteral("%1 package \"%2\"?").arg(what, spec.packageName)
        : QStringLiteral("%1 package \"%2\" (v%3)?").arg(what, spec.packageName, spec.version);
    auto* headingLbl = makePlainLabel(heading, this, "trustedInstallHeading");
    QFont hf = headingLbl->font();
    hf.setBold(true);
    hf.setPointSize(hf.pointSize() + 1);
    headingLbl->setFont(hf);
    root->addWidget(headingLbl);
    if (spec.finishesSetup)
        root->addWidget(makePlainLabel(QStringLiteral("This app is installed, but its setup stopped before the end. It opens once it is set up."),
                                       this, "trustedInstallStopped"));

    // Authenticated requester provenance (kept apart from consumer authority, SPEC BCP l.387).
    if (!spec.requesterName.isEmpty()) {
        const QString reqText = spec.requesterBundled
            ? QStringLiteral("Requested by: %1 (ships with Logos)").arg(spec.requesterName)
            : QStringLiteral("Requested by: %1 (third-party app)").arg(spec.requesterName);
        root->addWidget(makePlainLabel(reqText, this, "trustedInstallRequester"));
    }

    if (!spec.sourceLabel.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Source: %1").arg(spec.sourceLabel),
                                       this, "trustedInstallSource"));
    }

    if (!spec.verifiedPublisher.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Publisher: %1").arg(spec.verifiedPublisher), this, "trustedInstallPublisher"));
    }
    if (!spec.verifiedSignerFingerprint.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("Verified signer key: %1").arg(spec.verifiedSignerFingerprint),
            this, "trustedInstallSigner"));
    }

    if (!spec.manifestCommitmentHex.isEmpty()) {
        root->addWidget(makePlainLabel(
            QStringLiteral("Manifest commitment: %1").arg(spec.manifestCommitmentHex),
            this, "trustedInstallCommitment"));
    }

    m_trustLabel = makePlainLabel(QString(), this, "trustedInstallTrustSummary");
    m_trustLabel->setVisible(false);
    root->addWidget(m_trustLabel);

    // Prominent authenticated warnings, rendered strictly OUTSIDE the untrusted publisher description box (`Qt::PlainText`).
    const auto warn = [this, root](const char* name, const QString& title, const QString& body) {
        const QByteArray prefix(name);
        auto* box = new QFrame(this);
        box->setObjectName(QString::fromLatin1(prefix + "Warning"));
        box->setFrameShape(QFrame::StyledPanel);
        box->setFrameShadow(QFrame::Sunken);
        auto* layout = new QVBoxLayout(box);
        layout->setContentsMargins(10, 8, 10, 8);
        layout->setSpacing(6);
        auto* titleLbl = makePlainLabel(title, box, QByteArray(prefix + "Title").constData());
        QFont font = titleLbl->font();
        font.setBold(true);
        titleLbl->setFont(font);
        layout->addWidget(titleLbl);
        layout->addWidget(makePlainLabel(body, box, QByteArray(prefix + "Body").constData()));
        root->addWidget(box);
    };
    const QString onlyIf = (spec.finishesSetup ? QStringLiteral("Set it up") : QStringLiteral("Install it")) + QStringLiteral(" only if you trust its publisher completely.");
    if (spec.unsandboxedBackendNotice) {   // [O11, G1318] Windows does not hold an app's program back
        warn("trustedInstallWindowsUnsandboxed", QStringLiteral("Logos Basecamp cannot limit this app on Windows"),
             QStringLiteral(
                 "On Linux and macOS, Logos Basecamp limits what an app's program can reach. On Windows "
                 "it cannot do that yet. If you %1, its program can do everything "
                 "you can do on this computer: read and change your files, use the network, and control "
                 "other programs. That includes Logos Basecamp, its approvals and the passwords you type "
                 "into it. %2").arg(spec.finishesSetup ? QStringLiteral("set this app up") : QStringLiteral("install or update this app"), onlyIf));
    }
    if (!spec.sharedWindowWhere.isEmpty()) {   // [G1476] its screen is a part of the window's program
        warn("trustedInstallSharedWindow", QStringLiteral("This app's screen runs inside Logos Basecamp"),
             QStringLiteral(
                 "%1 an app's screen is part of Logos Basecamp's own program, and Basecamp cannot limit it. "
                 "If you %2, its screen can do everything you can do on this computer: read and "
                 "change your files, use the network and control other programs. That includes Logos Basecamp "
                 "itself: approving requests, installing apps and reading the passwords you type into it. %3")
                 .arg(spec.sharedWindowWhere, spec.finishesSetup ? QStringLiteral("set this app up") : QStringLiteral("install this app"), onlyIf));
    }

    if (!spec.requestedPermissions.isEmpty()) {
        QStringList enforcedPerms;
        QStringList unenforcedOsPerms;
        for (const QString& p : spec.requestedPermissions) {
            if (spec.unsandboxedBackendNotice && isOsEnforcedPermission(p)) {
                unenforcedOsPerms.append(p);
            } else {
                enforcedPerms.append(p);
            }
        }
        if (!enforcedPerms.isEmpty()) {
            root->addWidget(makePlainLabel(QStringLiteral("Requested permissions:"), this,
                                           "trustedInstallPermissionsHeading"));
            auto* permList = new QListWidget(this);
            permList->setObjectName(QStringLiteral("trustedInstallPermissions"));
            permList->setMaximumHeight(90);
            permList->setSelectionMode(QAbstractItemView::NoSelection);
            for (const QString& p : enforcedPerms) {
                permList->addItem(p);
            }
            root->addWidget(permList);
        }
        if (!unenforcedOsPerms.isEmpty()) {
            root->addWidget(makePlainLabel(
                QStringLiteral("The app asks for these permissions. On Windows, Logos Basecamp cannot enforce them:"),
                this, "trustedInstallUnenforcedPermissionsHeading"));
            auto* osPermList = new QListWidget(this);
            osPermList->setObjectName(QStringLiteral("trustedInstallUnenforcedPermissions"));
            osPermList->setMaximumHeight(90);
            osPermList->setSelectionMode(QAbstractItemView::NoSelection);
            for (const QString& p : unenforcedOsPerms) {
                osPermList->addItem(p);
            }
            root->addWidget(osPermList);
        }
    }

    if (!spec.loadedDependents.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Running dependents to be temporarily stopped:"), this));
        auto* depList = new QListWidget(this);
        depList->setObjectName(QStringLiteral("trustedInstallLoadedDependents"));
        depList->setMaximumHeight(90);
        depList->setSelectionMode(QAbstractItemView::NoSelection);
        for (const QString& d : spec.loadedDependents) {
            depList->addItem(d);
        }
        root->addWidget(depList);
    }

    if (!spec.depChanges.isEmpty()) {
        root->addWidget(makePlainLabel(QStringLiteral("Resolved dependency changes:"), this));
        auto* changeList = new QListWidget(this);
        changeList->setObjectName(QStringLiteral("trustedInstallDepChanges"));
        changeList->setMaximumHeight(110);
        changeList->setSelectionMode(QAbstractItemView::NoSelection);
        for (const QVariant& item : spec.depChanges) {
            const QVariantMap m = item.toMap();
            const QString line = QStringLiteral("[%1] %2 %3")
                .arg(m.value(QStringLiteral("action")).toString(),
                     m.value(QStringLiteral("name")).toString(),
                     m.value(QStringLiteral("toVersion")).toString());
            changeList->addItem(line.trimmed());
        }
        root->addWidget(changeList);
    }

    addKept(root);

    // Untrusted publisher description visibly separated from authenticated metadata (SPEC BCP l.386).
    if (!spec.publisherDescription.isEmpty()) {
        root->addWidget(makeUntrustedMessageBox(
            QStringLiteral("Publisher description (unverified text):"),
            spec.publisherDescription,
            this,
            "trustedInstallPublisherDesc"));
    }

    auto* btnRow = new QHBoxLayout();
    btnRow->addStretch(1);

    m_cancelBtn = new QPushButton(tr("Cancel"), this);
    m_cancelBtn->setObjectName(QStringLiteral("trustedInstallCancel"));
    connect(m_cancelBtn, &QPushButton::clicked, this, &TrustedInstallDialog::reject);

    m_confirmBtn = new QPushButton(verb, this);
    m_confirmBtn->setObjectName(QStringLiteral("trustedInstallConfirm"));
    m_confirmBtn->setAutoDefault(false);
    m_confirmBtn->setDefault(false);
    connect(m_confirmBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        m_trustRequested = false;
        emit confirmed(m_spec.packageName, false);
        accept();
    });

    m_trustAndConfirmBtn = new QPushButton(QStringLiteral("Trust && %1").arg(verb), this);   // one "&" would make Alt+Space this yes
    m_trustAndConfirmBtn->setObjectName(QStringLiteral("trustedInstallTrustAndConfirm"));
    m_trustAndConfirmBtn->setAutoDefault(false);
    m_trustAndConfirmBtn->setDefault(false);
    m_trustAndConfirmBtn->setVisible(false);
    connect(m_trustAndConfirmBtn, &QPushButton::clicked, this, [this]() {
        if (m_answered) return;
        m_answered = true;
        m_trustRequested = true;
        emit confirmed(m_spec.packageName, true);
        accept();
    });

    btnRow->addWidget(m_cancelBtn);
    btnRow->addWidget(m_confirmBtn);
    btnRow->addWidget(m_trustAndConfirmBtn);
    root->addLayout(btnRow);

    m_trusted = configureTrustedDialog(this, hostTable, m_cancelBtn);
    if (!m_trusted) {
        m_confirmBtn->setEnabled(false);
        m_trustAndConfirmBtn->setEnabled(false);
    }
    if (m_useKept || m_keptStates) m_cancelBtn->setFocus();   // not the choice, which comes before it
}

void TrustedInstallDialog::addKept(QVBoxLayout* root) {
    const auto& kept = m_spec.kept;
    const QLocale locale;
    const auto line = [this, root](const QString& text, const char* name) { root->addWidget(makePlainLabel(text, this, name)); };
    const QString stays = QStringLiteral("If the app starts empty, this is kept and offered again the next time you install it.");
    if (kept.isUnknown) {
        line(QStringLiteral("Logos Basecamp could not find out whether %1 stored something here before. If you install it now, it starts empty; "
                            "anything it stored before is kept.").arg(m_spec.packageName), "trustedInstallKeptUnknown");
    } else if (kept.choices.empty()) {
        if (kept.refusal)
            line(logos::lcn::whyNotUsed(m_spec.packageName, *kept.refusal) + QStringLiteral(" The app starts empty; what it stored is kept."),
                 "trustedInstallKeptRefused");
    } else if (kept.choices.size() == 1) {
        const auto& state = kept.choices.front();
        m_useKept = new QCheckBox(QStringLiteral("Use what this app stored before"), this);
        m_useKept->setObjectName(QStringLiteral("trustedInstallUseKept"));
        m_useKept->setChecked(true);
        const QString about = QStringLiteral("From version %1, removed on %2 (%3). ")
                                  .arg(state.version, logos::lcn::removedOn(state, locale), logos::lcn::sizeOf(state, locale)) + stays;
        m_useKept->setAccessibleDescription(about);
        root->addWidget(m_useKept);
        line(about, "trustedInstallKeptAbout");
    } else {
        line(QStringLiteral("Use what this app stored before:"), "trustedInstallKeptHeading");
        m_keptStates = new OneMarked(this);
        m_keptStates->setObjectName(QStringLiteral("trustedInstallKeptStates"));
        m_keptStates->setAccessibleName(QStringLiteral("Use what this app stored before"));
        m_keptStates->setMaximumHeight(110);
        for (const auto& state : kept.choices) {
            auto* item = new QListWidgetItem(QStringLiteral("Version %1, removed on %2, %3")
                                                 .arg(state.version, logos::lcn::removedOn(state, locale), logos::lcn::sizeOf(state, locale)), m_keptStates);
            item->setData(Qt::UserRole, state.instance);
        }
        m_keptStates->addItem(QStringLiteral("Start empty"));
        m_keptStates->setCurrentRow(0);
        root->addWidget(m_keptStates);
        line(QStringLiteral("What you do not choose is kept and offered again the next time you install the app."), "trustedInstallKeptAbout");
    }
}

QString TrustedInstallDialog::chosenState() const {
    if (m_useKept) return m_useKept->isChecked() ? m_spec.kept.choices.front().instance : QString();
    const auto marked = m_keptStates ? m_keptStates->selectedItems() : QList<QListWidgetItem*>();
    return marked.isEmpty() ? QString() : marked.first()->data(Qt::UserRole).toString();
}

void TrustedInstallDialog::updateTrustSummary(const QVariantMap& trust) {
    const bool blocked = trust.value(QStringLiteral("blocked")).toBool();
    const bool pending = trust.value(QStringLiteral("pending")).toBool();
    const bool canTrust = trust.value(QStringLiteral("canTrust")).toBool();
    const bool needsPrompt = trust.value(QStringLiteral("needsPrompt")).toBool();
    const QString summary = trust.value(QStringLiteral("summary")).toString();

    if (!summary.isEmpty()) {
        m_trustLabel->setText(summary);
        m_trustLabel->setVisible(true);
    }
    m_confirmBtn->setEnabled(m_trusted && !blocked && !pending);
    m_trustAndConfirmBtn->setVisible(needsPrompt && canTrust && !blocked && !pending);
    m_trustAndConfirmBtn->setEnabled(m_trusted && !blocked && !pending);
}

// Every line of the sheet can be read. A layout that is short of room hides lines of a wrapped text, and that happens to an open
// sheet when a line is added to it, and to a new one on a narrow screen: the sheet grows instead, up to the screen's height.
bool TrustedInstallDialog::event(QEvent* event) {
    const auto type = event->type();
    const bool done = QDialog::event(event);
    // Only after these: an answered sheet is deleted in here (QEvent::DeferredDelete), and is gone when this comes back.
    if ((type == QEvent::Show || type == QEvent::Resize || type == QEvent::LayoutRequest) && layout() && screen()) {
        const int needed = std::min(layout()->totalHeightForWidth(width()), screen()->availableGeometry().height());
        if (height() < needed) resize(width(), needed);
    }
    return done;
}

void TrustedInstallDialog::reject() {
    if (!m_answered) {
        m_answered = true;
        emit cancelled(m_spec.packageName);
    }
    QDialog::reject();
}

}  // namespace logos::dialogs

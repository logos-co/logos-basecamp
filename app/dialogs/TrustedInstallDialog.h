#pragma once
// TrustedInstallDialog.h: Window-modal Qt Widgets dialog replacing QML `installGateDialog`
// and `upgradeCascadeDialog` (`G1263`, `O15`, `SPEC BCP l.386-387`).
//
// Displays authenticated package/version, verified signer key fingerprint, manifest commitment
// root, source host/digest, resolved dependency changes, and requested permissions visibly
// separated from publisher/requester descriptions (`Qt::PlainText`, `Qt::NoTextInteraction`).
// Cancel is the default button; shown strictly via `open()` (NEVER `exec()`).

#include "../lcn/KeptState.h"

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class QCheckBox;
class QLabel;
class QListWidget;
class QPushButton;
class QVBoxLayout;

namespace logos::dialogs {

struct InstallDialogSpec {
    bool isUpgrade = false;
    int upgradeModeKind = 0;  // 0=Upgrade, 1=Downgrade, 2=Reinstall
    bool finishesSetup = false;   // it is installed, and its install stopped in between (G1507)
    QString packageName;
    QString version;
    QString requestId;
    QString requesterName;
    bool requesterBundled = false;
    QString sourceLabel;
    QString verifiedSignerFingerprint;
    QString verifiedPublisher;     // in words, only for the key that this Basecamp was built with [G1479]
    QString manifestCommitmentHex;
    QStringList requestedPermissions;
    QVariantList depChanges;
    QStringList loadedDependents;
    // Untrusted app-supplied text (framed separately). Nothing fills it yet. Before something does, its box needs a fixed height that
    // scrolls: on a full screen a long text would push lines of the warnings out of sight.
    QString publisherDescription;
    // [O11, G1318] When true (auto-enabled on Windows, injectable in tests), displays a
    // prominent authenticated plain-words warning that an app's program runs unsandboxed as the
    // current user (`placement: "process"`, `"plain"` host), and separates OS-enforced permissions
    // out of enforced lists.
    bool unsandboxedBackendNotice = false;
    // [G1476] Where an app's views share the window's program, and its own program is held back: the
    // place as a sentence begins with it ("On macOS"). Says that the app's screen can do everything,
    // since nothing asks again before it opens. Empty: not said.
    QString sharedWindowWhere;
    // What the app stored before it was removed, as far as this install may use it.
    logos::lcn::KeptOffer kept;
};

class TrustedInstallDialog final : public QDialog {
    Q_OBJECT

public:
    explicit TrustedInstallDialog(const InstallDialogSpec& spec,
                                  QWidget* parent = nullptr,
                                  const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~TrustedInstallDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }
    QString packageName() const { return m_spec.packageName; }
    QString requestId() const { return m_spec.requestId; }
    bool trustRequested() const noexcept { return m_trustRequested; }

    // Read at the Yes: the instance whose data the person wants for the app. Empty: it starts without.
    QString chosenState() const;

    void updateTrustSummary(const QVariantMap& trust);

    QPushButton* cancelButton() const noexcept { return m_cancelBtn; }
    QPushButton* confirmButton() const noexcept { return m_confirmBtn; }

    // [O11, G1318] Returns true for OS-enforced permission identifiers (`fs-read`, `fs-write`,
    // `net-outbound`, `net-listen`, `process-spawn`, `resource-limits`, `display`) that are NOT
    // enforced on Windows because Windows has no OS sandbox placement yet (`G998`).
    static bool isOsEnforcedPermission(const QString& perm);

signals:
    void confirmed(const QString& packageName, bool trustPublisher);
    void cancelled(const QString& packageName);

protected:
    void reject() override;
    bool event(QEvent* event) override;

private:
    void addKept(QVBoxLayout* root);

    InstallDialogSpec m_spec;
    bool m_trusted = false;
    bool m_trustRequested = false;
    bool m_answered = false;

    QLabel* m_trustLabel = nullptr;
    QCheckBox* m_useKept = nullptr;       // one state is on offer
    QListWidget* m_keptStates = nullptr;  // several are
    QPushButton* m_cancelBtn = nullptr;
    QPushButton* m_confirmBtn = nullptr;
    QPushButton* m_trustAndConfirmBtn = nullptr;
};

}  // namespace logos::dialogs

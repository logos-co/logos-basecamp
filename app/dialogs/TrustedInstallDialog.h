#pragma once
// TrustedInstallDialog.h: Window-modal Qt Widgets dialog replacing QML `installGateDialog`
// and `upgradeCascadeDialog` (`G1263`, `O15`, `SPEC BCP l.386-387`).
//
// Displays authenticated package/version, verified signer key fingerprint, manifest commitment
// root, source host/digest, resolved dependency changes, and requested permissions visibly
// separated from publisher/requester descriptions (`Qt::PlainText`, `Qt::NoTextInteraction`).
// Cancel is the default button; shown strictly via `open()` (NEVER `exec()`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class QLabel;
class QPushButton;

namespace logos::dialogs {

struct InstallDialogSpec {
    bool isUpgrade = false;
    int upgradeModeKind = 0;  // 0=Upgrade, 1=Downgrade, 2=Reinstall
    QString packageName;
    QString version;
    QString requestId;
    QString requesterName;
    bool requesterBundled = false;
    QString sourceLabel;
    QString verifiedSignerFingerprint;
    QString manifestCommitmentHex;
    QStringList requestedPermissions;
    QVariantList depChanges;
    QStringList loadedDependents;
    QString publisherDescription;  // Untrusted app-supplied text (framed separately)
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

    void updateTrustSummary(const QVariantMap& trust);

    QPushButton* cancelButton() const noexcept { return m_cancelBtn; }
    QPushButton* confirmButton() const noexcept { return m_confirmBtn; }

signals:
    void confirmed(const QString& packageName, bool trustPublisher);
    void cancelled(const QString& packageName);

protected:
    void reject() override;

private:
    InstallDialogSpec m_spec;
    bool m_trusted = false;
    bool m_trustRequested = false;
    bool m_answered = false;

    QLabel* m_trustLabel = nullptr;
    QPushButton* m_cancelBtn = nullptr;
    QPushButton* m_confirmBtn = nullptr;
    QPushButton* m_trustAndConfirmBtn = nullptr;
};

}  // namespace logos::dialogs

#pragma once
// TrustedApprovalDialog.h: Window-modal Qt Widgets dialog for grant & permission approvals
// (`G1263`, `O15`, `SPEC BCP l.386-387`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>

class QPushButton;

namespace logos::dialogs {

struct ApprovalDialogSpec {
    QString consumerInstance;    // Authenticated consumer instance id
    QString targetProvider;      // Authenticated target provider / permission name
    QString scopeSummary;        // Authenticated scope / constraints summary
    QString requesterProvenance; // Optional requester provenance (kept apart from consumer)
    QString untrustedReason;     // Caller/manifest reason text (framed separately, Qt::PlainText)
};

class TrustedApprovalDialog final : public QDialog {
    Q_OBJECT

public:
    explicit TrustedApprovalDialog(const ApprovalDialogSpec& spec,
                                   QWidget* parent = nullptr,
                                   const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~TrustedApprovalDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }
    QPushButton* denyButton() const noexcept { return m_denyBtn; }
    QPushButton* approveButton() const noexcept { return m_approveBtn; }

signals:
    void approved();
    void denied();

protected:
    void reject() override;

private:
    bool m_trusted = false;
    bool m_answered = false;
    QPushButton* m_denyBtn = nullptr;
    QPushButton* m_approveBtn = nullptr;
};

}  // namespace logos::dialogs

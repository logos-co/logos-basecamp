#pragma once
// TrustedWindowShareDialog.h: Window-modal Qt Widgets dialog for Form B shared-host
// group admission (`G1263`, `G1266`, `docs/presentation-profile.md` §5, `draft2` §3.4).
//
// Shown BEFORE admitting a third-party app's view module into host group `"ui"` via D2
// `admit-group-member` (never touching `trusted-native.list`).
// Cancel is the default button; shown strictly via `open()` (NEVER `exec()`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>

class QPushButton;

namespace logos::dialogs {

struct WindowShareDialogSpec {
    QString groupName = QStringLiteral("ui");
    QString moduleName;                 // Authenticated view module name (e.g. "storage_ui_view")
    QString packageName;                // Authenticated package name
    QString packageVersion;             // Authenticated package version
    QString verifiedSignerFingerprint;  // Authenticated SLH-DSA-SHA2-192s signer fingerprint / hex prefix
    QString untrustedAppTitle;          // Optional app-supplied `view.cbor` title (framed separately)
    bool restartRequired = true;        // Temporary first-step `ui` group restart (`draft2` §3.4)
};

class TrustedWindowShareDialog final : public QDialog {
    Q_OBJECT

public:
    explicit TrustedWindowShareDialog(const WindowShareDialogSpec& spec,
                                      QWidget* parent = nullptr,
                                      const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~TrustedWindowShareDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }
    QString moduleName() const { return m_spec.moduleName; }
    QString packageName() const { return m_spec.packageName; }

    QPushButton* cancelButton() const noexcept { return m_cancelBtn; }
    QPushButton* approveButton() const noexcept { return m_approveBtn; }

    void reject() override;

signals:
    void approved(const QString& moduleName);
    void cancelled(const QString& moduleName);

private:
    WindowShareDialogSpec m_spec;
    bool m_trusted = false;
    bool m_answered = false;

    QPushButton* m_cancelBtn = nullptr;
    QPushButton* m_approveBtn = nullptr;
};

}  // namespace logos::dialogs

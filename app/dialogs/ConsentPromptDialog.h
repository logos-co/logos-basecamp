#pragma once
// ConsentPromptDialog.h: Trusted Qt Widgets dialog implementing `consent_prompt`
// (`logos-ui-contracts/docs/CONSENT-PROMPT.md` §1.1, §2.1, §2.3; `G1264`, `B1-C2`).
//
// Invariants:
//   - Dialog title & heading derive strictly from `purpose` (`unlock` / `create` / `enter`).
//   - Authenticated caller badge (`module`, `package@version`, `signer`) is visibly separated
//     from the untrusted caller-supplied `message` (`Qt::PlainText`, `Qt::NoTextInteraction`).
//   - Uses `SecretInputWidget` (`QWidget` with `lcnSecretField = true`, zero `QLineEdit` undo
//     history) and erases all secret bytes with `logos::sdk::secure_zero` on submit/cancel/destroy.
//   - Window-modal (`Qt::WindowModal`), `open()` only (NEVER `exec()`), Cancel default button,
//     registered with `configureTrustedDialog` (single-image `LcnQt::guard_widgets`).

#include "SecretInputWidget.h"

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>

#include <cstdint>
#include <vector>

class QLabel;
class QPushButton;

namespace logos::dialogs {

enum class ConsentPurpose {
    Unlock,
    Create,
    Enter,
};

struct ConsentPromptViewModel {
    ConsentPurpose purpose = ConsentPurpose::Unlock;
    QString authenticatedCallerBadge;  // e.g. "wallet_backend (package wallet@1.0.0)"
    QString untrustedMessage;          // Validated §2.2 plain text from caller
    std::uint16_t minBytes = 1u;
    std::uint16_t maxBytes = 1024u;
};

class ConsentPromptDialog final : public QDialog {
    Q_OBJECT

public:
    explicit ConsentPromptDialog(const ConsentPromptViewModel& vm,
                                 QWidget* parent = nullptr,
                                 const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~ConsentPromptDialog() override;

    ConsentPromptDialog(const ConsentPromptDialog&) = delete;
    ConsentPromptDialog& operator=(const ConsentPromptDialog&) = delete;

    // True iff `configureTrustedDialog` succeeded (fail-closed if false!).
    bool isTrusted() const noexcept { return m_trusted; }

    // Extracts the typed UTF-8 secret bytes (only after acceptance) and wipes both inputs.
    std::vector<std::uint8_t> takeSecret();

    // Wipes both input buffers immediately (called automatically on reject/close/destroy).
    void wipeInputs() noexcept;

    // Test & inspection helpers (never expose secret bytes).
    QString problemText() const;
    SecretInputWidget* primaryInput() const noexcept { return m_primary; }
    SecretInputWidget* confirmInput() const noexcept { return m_confirm; }
    QPushButton* okButton() const noexcept { return m_okBtn; }
    QPushButton* cancelButton() const noexcept { return m_cancelBtn; }

public slots:
    void reject() override;

private slots:
    void recheck();
    void handlePrimaryReturn();
    void handleOkClicked();

private:
    ConsentPurpose m_purpose = ConsentPurpose::Unlock;
    std::uint16_t m_minBytes = 1u;
    std::uint16_t m_maxBytes = 1024u;
    bool m_trusted = false;

    SecretInputWidget* m_primary = nullptr;
    SecretInputWidget* m_confirm = nullptr;
    QLabel* m_problem = nullptr;
    QPushButton* m_okBtn = nullptr;
    QPushButton* m_cancelBtn = nullptr;
};

}  // namespace logos::dialogs

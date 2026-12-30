#pragma once
// logosd has refused the person's Quit or did not answer it, so Basecamp goes on [G1483]. "Keep open" is the default, Esc and the
// sheet's own X; accepted means "Try again". A trusted dialog, so that no app's page can press "Try again" (`G1263`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>

class QPushButton;

namespace logos::dialogs {

class QuitFailedDialog final : public QDialog {
    Q_OBJECT

public:
    explicit QuitFailedDialog(QWidget* parent, const lcn_trusted_qt_host_v1_t* hostTable = nullptr);

    bool isTrusted() const noexcept { return m_trusted; }
    QPushButton* keepButton() const noexcept { return m_keep; }
    QPushButton* retryButton() const noexcept { return m_retry; }

    void setVisible(bool visible) override;   // without the keys while another program is in front

private:
    QPushButton* m_keep = nullptr;
    QPushButton* m_retry = nullptr;
    bool m_trusted = false;
};

}  // namespace logos::dialogs

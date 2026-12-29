#pragma once
// WindowRestartDialog.h: says that an app opens only once Logos Basecamp's window has restarted, and asks when [G1476]. The running
// window takes new apps [G1477], so this comes only when it cannot: an app that has ended could not leave the window's program.
// The app is installed and may share the window already, so this asks for no trust. It is a trusted dialog all the same,
// since a view in the window's program must not answer it (`G1263`, `O15`). "Not now" is the default button; shown strictly
// via `open()` (NEVER `exec()`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>

class QPushButton;

namespace logos::dialogs {

class WindowRestartDialog final : public QDialog {
    Q_OBJECT

public:
    explicit WindowRestartDialog(const QString& app,
                                 QWidget* parent = nullptr,
                                 const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~WindowRestartDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }

    QPushButton* notNowButton() const noexcept { return m_notNow; }
    QPushButton* restartButton() const noexcept { return m_restart; }

    void reject() override;

signals:
    void restartChosen();
    void postponed();

private:
    bool m_trusted = false;
    bool m_answered = false;

    QPushButton* m_notNow = nullptr;
    QPushButton* m_restart = nullptr;
};

}  // namespace logos::dialogs

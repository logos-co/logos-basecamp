#pragma once
// What the window's X does, said the first time [G1483]: Basecamp goes on, and where its icon is. Once for each user folder, and not
// on macOS, where a program that stays in the Dock without a window is the custom. "Close the window" is the default, Esc and the
// sheet's own X; accepted means "Quit Basecamp". A trusted dialog, so that no app's page can press "Quit Basecamp" (`G1263`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>

class QPushButton;

namespace logos::dialogs {

class HidingDialog final : public QDialog {
    Q_OBJECT

public:
    HidingDialog(bool withIcon, QWidget* parent, const lcn_trusted_qt_host_v1_t* hostTable = nullptr);

    bool isTrusted() const noexcept { return m_trusted; }
    QPushButton* closeButton() const noexcept { return m_close; }
    QPushButton* quitButton() const noexcept { return m_quit; }

    static bool wasShown(const QString& userDir);
    static void setShown(const QString& userDir);

private:
    QPushButton* m_close = nullptr;
    QPushButton* m_quit = nullptr;
    bool m_trusted = false;
};

}  // namespace logos::dialogs

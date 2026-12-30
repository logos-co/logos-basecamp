#pragma once
// TrustedNoticeDialog.h: Window-modal read-only plain-text Qt Widgets dialog replacing QML
// `missingDepsDialog`, `installErrorDialog`, and `loadFailedDialog` (`G1263`, `O15`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>
#include <QStringList>

class QPushButton;

namespace logos::dialogs {

class TrustedNoticeDialog final : public QDialog {
    Q_OBJECT

public:
    explicit TrustedNoticeDialog(const QString& title,
                                 const QString& heading,
                                 const QString& detailText,
                                 const QStringList& items = {},
                                 QWidget* parent = nullptr,
                                 const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~TrustedNoticeDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }
    QPushButton* okButton() const noexcept { return m_okBtn; }
    // All that it says, by which two are the same notice.
    QString text() const { return m_text; }

private:
    bool m_trusted = false;
    QString m_text;
    QPushButton* m_okBtn = nullptr;
};

}  // namespace logos::dialogs

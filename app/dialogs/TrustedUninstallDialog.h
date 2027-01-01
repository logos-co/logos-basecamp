#pragma once
// TrustedUninstallDialog.h: Window-modal Qt Widgets dialog replacing QML `uninstallDialog`
// and `unloadCascadeDialog` (`G1263`, `O15`).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class QPushButton;

namespace logos::dialogs {

struct UninstallDialogSpec {
    bool isUnloadCascade = false;
    bool isMulti = false;
    QStringList targets;         // Package or module names
    QString requestId;
    QStringList stoppedModules;  // Running modules/dependents that will stop
    QString retainedDataNotice;
    QString notPossible;         // why they cannot be uninstalled: said in place of the question, and the sheet can only be closed
};

class TrustedUninstallDialog final : public QDialog {
    Q_OBJECT

public:
    explicit TrustedUninstallDialog(const UninstallDialogSpec& spec,
                                    QWidget* parent = nullptr,
                                    const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~TrustedUninstallDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }
    QString requestId() const { return m_spec.requestId; }
    const UninstallDialogSpec& spec() const noexcept { return m_spec; }
    QPushButton* cancelButton() const noexcept { return m_cancelBtn; }
    QPushButton* confirmButton() const noexcept { return m_confirmBtn; }

signals:
    void confirmed(const UninstallDialogSpec& spec);
    void cancelled(const UninstallDialogSpec& spec);

protected:
    void reject() override;

private:
    UninstallDialogSpec m_spec;
    bool m_trusted = false;
    bool m_answered = false;
    QPushButton* m_cancelBtn = nullptr;
    QPushButton* m_confirmBtn = nullptr;
};

}  // namespace logos::dialogs

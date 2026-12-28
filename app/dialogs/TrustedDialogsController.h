#pragma once
// TrustedDialogsController.h: Connects `MainUIBackend`'s decision/notice signals to
// window-modal Qt Widgets dialogs (`app/dialogs/`), replacing all 7 QML decision dialogs
// that previously lived in `OverlayDialogs.qml` (`G1263`, `O15`, `G1109`).

#include <lcn/trusted_qt_host.h>

#include <QList>
#include <QObject>
#include <QPointer>
#include <QVariantMap>

class MainUIBackend;
class QDialog;
class QWidget;

namespace logos::dialogs {

class TrustedInstallDialog;
class TrustedUninstallDialog;
class TrustedIntentChooserDialog;

class TrustedDialogsController final : public QObject {
    Q_OBJECT

public:
    explicit TrustedDialogsController(MainUIBackend* backend,
                                      QWidget* parentWindow,
                                      const lcn_trusted_qt_host_v1_t* hostTable = nullptr,
                                      QObject* parent = nullptr);
    ~TrustedDialogsController() override;

    // Deterministically closes and destroys all open trusted dialogs (called during shell
    // teardown before `Window` is destroyed, `G1109`).
    void closeAll();

    int openDialogCount() const;

private:
    void trackAndOpen(QDialog* dlg);

    MainUIBackend* m_backend = nullptr;
    QWidget* m_parentWindow = nullptr;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;

    QList<QPointer<QDialog>> m_openDialogs;
    QPointer<TrustedInstallDialog> m_activeInstall;
    QVariantMap m_installTrust;   // the verdict that came last; an install's comes just before its sheet is asked for
    QPointer<TrustedUninstallDialog> m_activeUninstall;
    QPointer<TrustedIntentChooserDialog> m_activeIntentChooser;
};

}  // namespace logos::dialogs

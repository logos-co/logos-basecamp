#pragma once
// TrustedIntentChooserDialog.h: Window-modal Qt Widgets dialog replacing QML
// `intentChooserDialog` and `intentInstallDialog` (`G1263`, `O15`, `presentation-profile.md` §6).
//
// Shows authenticated requester (or explicit "External link (basecamp://)" for minted link
// requesters), authenticated intent name, and verified provider module/package entries (with
// any `view.cbor` title tagged as app-supplied text).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>
#include <QStringList>
#include <QVariantMap>

class QListWidget;
class QPushButton;

namespace logos::dialogs {

struct IntentProviderChoice {
    QString moduleName;       // Authenticated module/package id
    QString appTitle;         // App-supplied title from view.cbor (tagged as untrusted)
    bool installRequired = false;
};

struct IntentChooserSpec {
    QString dispatchId;
    QString intentName;
    QString requesterName;  // Authenticated requester or empty/link marker
    bool fromExternalLink = false;
    bool installOfferMode = false;
    QList<IntentProviderChoice> choices;
};

class TrustedIntentChooserDialog final : public QDialog {
    Q_OBJECT

public:
    explicit TrustedIntentChooserDialog(const IntentChooserSpec& spec,
                                        QWidget* parent = nullptr,
                                        const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~TrustedIntentChooserDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }
    QString dispatchId() const { return m_spec.dispatchId; }
    QPushButton* cancelButton() const noexcept { return m_cancelBtn; }
    QPushButton* chooseButton() const noexcept { return m_chooseBtn; }

signals:
    void providerChosen(const QString& dispatchId, const QString& providerName);
    void installRequested(const QString& intentName, const QString& providerName);
    void cancelled(const QString& dispatchId);

protected:
    void reject() override;

private:
    IntentChooserSpec m_spec;
    bool m_trusted = false;
    bool m_answered = false;
    QListWidget* m_list = nullptr;
    QPushButton* m_cancelBtn = nullptr;
    QPushButton* m_chooseBtn = nullptr;
};

}  // namespace logos::dialogs

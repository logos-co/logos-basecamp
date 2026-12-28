#pragma once
// TrustedCatalogueDialog.h: asks whether the session is to trust the publisher of an offline catalogue for the catalogue's apps
// [G1479]. It says who that is, the fingerprint of the key that this Basecamp was built with, and every name. It is shown each
// time something would be written, and never says that it is the first time: a key that was taken out again leaves no trace.
// "Cancel" is the default button; shown strictly via `open()` (NEVER `exec()`, G1109).

#include <lcn/trusted_qt_host.h>

#include <QDialog>
#include <QString>
#include <QStringList>

class QPushButton;

namespace logos::dialogs {

struct CatalogueDialogSpec {
    QString publisher;      // in words
    QString keyName;
    QString fingerprint;
    bool forTests = false;  // everybody can sign with this key
    struct App {
        QString name, version;
        QString before;     // the version that the list has now, when it is another one
    };
    QList<App> apps;
    QStringList leaving;    // in the list now, and not after this
};

class TrustedCatalogueDialog final : public QDialog {
    Q_OBJECT

public:
    explicit TrustedCatalogueDialog(const CatalogueDialogSpec& spec,
                                    QWidget* parent = nullptr,
                                    const lcn_trusted_qt_host_v1_t* hostTable = nullptr);
    ~TrustedCatalogueDialog() override = default;

    bool isTrusted() const noexcept { return m_trusted; }

    QPushButton* cancelButton() const noexcept { return m_cancel; }
    QPushButton* addButton() const noexcept { return m_add; }

    void reject() override;

signals:
    void confirmed();
    void cancelled();

protected:
    bool event(QEvent* event) override;

private:
    bool m_trusted = false;
    bool m_answered = false;

    QPushButton* m_cancel = nullptr;
    QPushButton* m_add = nullptr;
};

}  // namespace logos::dialogs

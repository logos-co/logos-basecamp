#include "SensitivePrompt.h"

#include <logos/qt/cbor_variant.hpp>
#include <logos/sdk/cbor.hpp>
#include <logos/sdk/wipe.hpp>

#include <QDialog>
#include <QDialogButtonBox>
#include <QLabel>
#include <QLineEdit>
#include <QVBoxLayout>

namespace logos::lcn {

void SensitivePrompt::wipeByteArray(QByteArray& buf) noexcept {
    // [P2-C2]: guard with isDetached() so QByteArray COW never detaches a fresh copy!
    if (!buf.isEmpty() && buf.isDetached()) {
        logos::sdk::secure_zero(buf.data(), static_cast<std::size_t>(buf.size()));
    }
    buf.clear();
    buf.squeeze();
}

bool SensitivePrompt::submitSecretAndWipe(const std::shared_ptr<logos::qt::IAppRouteSession>& session,
                                          const Request& req,
                                          QByteArray& secretUtf8,
                                          std::function<void(bool ok, const QString& error)> done) {
    if (!session || !session->isOpen() || req.targetMethod.isEmpty()) {
        wipeByteArray(secretUtf8);
        if (done) done(false, QStringLiteral("Target session is unavailable"));
        return false;
    }

    using logos::sdk::cbor::Entry;
    using logos::sdk::cbor::Value;

    std::vector<Entry> entries;
    for (auto it = req.extraFields.cbegin(); it != req.extraFields.cend(); ++it) {
        auto encoded = logos::qt::CborVariantCodec::toCbor(it.value());
        if (encoded) {
            entries.push_back(Entry{Value::text(it.key().toStdString()), std::move(*encoded)});
        }
    }
    entries.push_back(Entry{
        Value::text(req.fieldName.toStdString()),
        Value::text(std::string_view(secretUtf8.constData(), static_cast<std::size_t>(secretUtf8.size()))),
    });

    Value payload = Value::map(std::move(entries));
    std::vector<std::uint8_t> cborBytes = logos::sdk::cbor::encode(payload);

    // Wipe plaintext buffers immediately before awaiting network/IPC completion ([BC-C10]).
    payload.wipe_tree();
    wipeByteArray(secretUtf8);

    // Strip any `<contract>.` qualifier so `IAppRouteSession::submitCall` receives
    // the bare method name matching the backend contract (`DynamicReplica` convention).
    QString bareMethod = req.targetMethod.trimmed();
    const qsizetype dot = bareMethod.lastIndexOf(QLatin1Char('.'));
    if (dot >= 0 && dot + 1 < bareMethod.size()) {
        bareMethod = bareMethod.mid(dot + 1);
    }

    const std::string methodStr = bareMethod.toStdString();
    session->submitCall(
        methodStr,
        cborBytes,
        [done = std::move(done)](logos::qt::CallResult res) {
            bool ok = (res.code == 0);
            QString err = ok ? QString() : QString::fromStdString(res.message);
            if (ok && !res.payload_cbor.empty()) {
                auto dec = logos::sdk::cbor::decode(res.payload_cbor);
                if (dec && dec->is(logos::sdk::cbor::Kind::Map)) {
                    if (const auto* fail = dec->find("failure"); fail && fail->is(logos::sdk::cbor::Kind::Map)) {
                        ok = false;
                        QString code;
                        QString detail;
                        if (const auto* c = fail->find("code"); c && c->is(logos::sdk::cbor::Kind::Text)) {
                            code = QString::fromUtf8(c->text_view().data(), static_cast<int>(c->text_view().size()));
                        }
                        if (const auto* d = fail->find("detail"); d && d->is(logos::sdk::cbor::Kind::Text)) {
                            detail = QString::fromUtf8(d->text_view().data(), static_cast<int>(d->text_view().size()));
                        }
                        err = !detail.isEmpty() ? detail : (!code.isEmpty() ? code : QStringLiteral("operation failed"));
                    }
                    dec->wipe_tree();
                }
            }
            if (!res.payload_cbor.empty()) {
                logos::sdk::wipe(res.payload_cbor);
            }
            if (done) done(ok, err);
        },
        {},
        30000,
        /*sensitive=*/true);

    logos::sdk::wipe(cborBytes);
    return true;
}

void SensitivePrompt::promptAndSubmit(QWidget* parent,
                                      const std::shared_ptr<logos::qt::IAppRouteSession>& session,
                                      const Request& req,
                                      std::function<void(bool ok, const QString& error)> done) {
    QDialog dialog(parent);
    dialog.setWindowTitle(req.title.isEmpty() ? QStringLiteral("Authentication Required") : req.title);
    dialog.setModal(true);

    auto* layout = new QVBoxLayout(&dialog);
    auto* label = new QLabel(
        req.prompt.isEmpty() ? QStringLiteral("Enter passphrase (handled securely in native host):")
                             : req.prompt,
        &dialog);
    label->setWordWrap(true);
    layout->addWidget(label);

    auto* edit = new QLineEdit(&dialog);
    edit->setEchoMode(QLineEdit::Password);
    layout->addWidget(edit);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);

    const int result = dialog.exec();
    QByteArray secretUtf8;
    QString rawText = edit->text();
    const qsizetype rawLen = rawText.size();
    if (result == QDialog::Accepted) {
        secretUtf8 = rawText.toUtf8();
    }
    // [P2-C2 / BC-C10]: zero the temporary QString UTF-16 buffer in place before dropping it.
    if (!rawText.isEmpty() && rawText.isDetached()) {
        logos::sdk::secure_zero(rawText.data(),
                                static_cast<std::size_t>(rawText.size()) * sizeof(char16_t));
    }
    rawText.clear();
    // Overwrite the QLineEdit buffer before destroying the dialog.
    edit->setText(QString(rawLen, QLatin1Char('\0')));
    edit->clear();

    if (result != QDialog::Accepted) {
        wipeByteArray(secretUtf8);
        if (done) done(false, QStringLiteral("cancelled"));
        return;
    }

    submitSecretAndWipe(session, req, secretUtf8, std::move(done));
}

}  // namespace logos::lcn

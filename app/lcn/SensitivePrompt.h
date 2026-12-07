#pragma once

#include <logos/qt/app_route_session.hpp>

#include <QByteArray>
#include <QString>
#include <QVariantMap>

#include <functional>
#include <memory>

class QWidget;

namespace logos::lcn {

// C++-owned sensitive passphrase entry & transmission ([BC-C10], IFC l.380, BCP l.399).
//
// Passphrases NEVER pass through QML's V4 JavaScript garbage-collected string heap:
// when a UI app submits a `basecamp.sensitive.prompt` / `promptSensitive` intent,
// Basecamp presents a native C++ password dialog (never QML TextField), encodes the
// `_sensitive` CBOR request in C++, submits it over the app's 1:1 `IAppRouteSession`
// with `sensitive = true`, and immediately zero-wipes the QByteArray & CBOR buffers
// via `logos::sdk::wipe` / `logos::sdk::secure_zero`.
class SensitivePrompt {
public:
    struct Request {
        QString title;
        QString prompt;
        QString fieldName = QStringLiteral("password");
        QString targetMethod;  // e.g. "unlock_keystore"
        QVariantMap extraFields;
    };

    // Wipes a QByteArray in place using `logos::sdk::secure_zero` before clearing it.
    static void wipeByteArray(QByteArray& buf) noexcept;

    // Encodes `{ fieldName: secretBytes, ...extraFields }` into deterministic CBOR,
    // submits via `session->submitCall(..., sensitive=true)`, and wipes both `secretUtf8`
    // and the encoded CBOR request buffer immediately after submission!
    static bool submitSecretAndWipe(const std::shared_ptr<logos::qt::IAppRouteSession>& session,
                                    const Request& req,
                                    QByteArray& secretUtf8,
                                    std::function<void(bool ok, const QString& error)> done);

    // Interactive C++ QDialog prompt (uses QLineEdit::Password, wipes QLineEdit text and
    // QByteArray immediately on accept/reject).
    static void promptAndSubmit(QWidget* parent,
                                const std::shared_ptr<logos::qt::IAppRouteSession>& session,
                                const Request& req,
                                std::function<void(bool ok, const QString& error)> done);
};

}  // namespace logos::lcn

#pragma once

// The shell's answer to one of intents_module's requests, as `respond_intent` takes it
// (`intents.respond_intent_request`: handle, approved, ? result_cbor, ? error_code, ? error_message,
// ? secret). IntentsModuleHost answers with {ok, data, error}; main.cpp's adapter sends this.

#include <logos/qt/cbor_variant.hpp>

#include <QByteArray>
#include <QJsonObject>
#include <QString>
#include <QVariant>
#include <QVariantMap>

namespace logos::intents {

struct IntentsError {
    QString code;     // `intents.error_code`
    QString message;  // display-safe, at most 256 characters; empty for none
};

// The shell's error text as `intents.error_code` and a message. Its own short codes map to the
// module's; any other text is a `failed` whose message is that text. A denial (`cancelled`) is what
// the module records as `denied`.
inline IntentsError intentsErrorOf(const QString& error) {
    if (error == QLatin1String("cancelled") || error == QLatin1String("denied"))
        return {QStringLiteral("cancelled"), {}};
    if (error == QLatin1String("unavailable")) return {QStringLiteral("unavailable"), {}};
    if (error == QLatin1String("bad_request") || error == QLatin1String("bad-request"))
        return {QStringLiteral("bad-request"), {}};
    if (error == QLatin1String("timeout")) return {QStringLiteral("timeout"), {}};
    if (error == QLatin1String("busy"))
        return {QStringLiteral("failed"), QStringLiteral("Another package change is waiting for an answer.")};
    if (error == QLatin1String("unsupported"))
        return {QStringLiteral("failed"), QStringLiteral("Logos Basecamp cannot confirm this.")};
    return {QStringLiteral("failed"), error.left(256)};
}

// respond_intent's parameters, without the secret, for the host's answer {ok|approved, data, error}.
// An approval's `data`, when there is any, goes as `result_cbor` (deterministic CBOR); a refusal
// carries its error code and message.
inline QVariantMap respondIntentParams(const QString& handle, const QJsonObject& answer) {
    QVariantMap p;
    p.insert(QStringLiteral("handle"), handle);
    const bool approved =
        answer.value(QStringLiteral("approved")).toBool(answer.value(QStringLiteral("ok")).toBool(false));
    p.insert(QStringLiteral("approved"), approved);
    if (approved) {
        const QJsonValue data = answer.value(QStringLiteral("data"));
        if (!data.isNull() && !data.isUndefined()) {
            const auto enc = logos::qt::CborVariantCodec::encodeFromVariant(data.toVariant());
            if (enc)
                p.insert(QStringLiteral("result_cbor"),
                         QByteArray(reinterpret_cast<const char*>(enc->data()), static_cast<qsizetype>(enc->size())));
        }
        return p;
    }
    const IntentsError e = intentsErrorOf(answer.value(QStringLiteral("error")).toString());
    p.insert(QStringLiteral("error_code"), e.code);
    if (!e.message.isEmpty()) p.insert(QStringLiteral("error_message"), e.message);
    return p;
}

}  // namespace logos::intents

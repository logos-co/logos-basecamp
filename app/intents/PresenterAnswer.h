#pragma once

// The shell's side of intents_module's wire (`intents_module.cddl`), for main.cpp's adapter between
// IntentsModuleHost's JSON and basecamp_shell's `intents` target:
//  - the presenter's answer, as `respond_intent` takes it (`intents.respond_intent_request`: handle,
//    approved, ? result_cbor, ? error_code, ? error_message, ? secret), from the host's {ok, data,
//    error};
//  - a `pending_intent` record as the host reads it, its byte strings made text;
//  - the shell's own requests: `invoke_intent`'s parameters and `get_intent_result`'s answer as the
//    host's result envelope {ok, data, error}.

#include "../interfaces/InstanceNames.h"
#include "../lcn/HiddenWindow.h"

#include <logos/qt/cbor_variant.hpp>

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QString>
#include <QVariant>
#include <QVariantList>
#include <QVariantMap>

#include <optional>
#include <span>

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
    if (error == QLatin1String(logos::lcn::kWindowClosed))
        return {QStringLiteral("unavailable"), QString::fromUtf8(logos::lcn::kOpenTheWindow)};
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

// An `intents.error_code` as the shell's own requests read it (IntentsModuleHost's envelope,
// LinkRequestCoordinator, askInstallerApp): the codes they know, '_' for '-'; any other is `failed`.
inline QString shellErrorOf(const QString& code) {
    if (code == QLatin1String("not-declared")) return QStringLiteral("not_declared");
    if (code == QLatin1String("bad-request")) return QStringLiteral("bad_request");
    if (code == QLatin1String("unavailable") || code == QLatin1String("cancelled")
        || code == QLatin1String("timeout"))
        return code;
    return QStringLiteral("failed");
}

// The module's own `failure` as IntentsModuleHost reads it: {ok: false, error, gone}. A call that got
// no answer (no route, none in time, one that can't be read) is no refusal: the host hears empty text
// then, since it says nothing about who holds the presenter role (Fable's S-1).
inline QString refusalJson(const QVariantMap& failure) {
    const QString code = failure.value(QStringLiteral("code")).toString();
    return QString::fromUtf8(QJsonDocument(QJsonObject{
        {QStringLiteral("ok"), false},
        {QStringLiteral("error"), shellErrorOf(code)},
        {QStringLiteral("gone"), code == QLatin1String("unknown-handle")}}).toJson(QJsonDocument::Compact));
}

// `invoke_intent`'s parameters for one of the shell's own requests: the intent and its params as
// `params_cbor` (deterministic CBOR; none when there are none), and the module it is for as
// `target_provider`, when there is one. Nullopt when the params do not encode. Never a link: it has
// no `from_link` (Fable's F1, K3). A link goes by invokeLinkParams.
inline std::optional<QVariantMap> invokeIntentParams(const QString& intent, const QVariantMap& params,
                                                     const QString& targetProvider = {}) {
    QVariantMap p{{QStringLiteral("intent"), intent}};
    if (!targetProvider.isEmpty()) p.insert(QStringLiteral("target_provider"), targetProvider);
    if (!params.isEmpty()) {
        const auto enc = logos::qt::CborVariantCodec::encodeFromVariant(params);
        if (!enc) return std::nullopt;
        p.insert(QStringLiteral("params_cbor"),
                 QByteArray(reinterpret_cast<const char*>(enc->data()), static_cast<qsizetype>(enc->size())));
    }
    return p;
}

// `register_handler`'s parameters for one of IntentsModuleHost::registerHandlers()'s, by the
// presenter: what the module `name` uses. It provides nothing. The module knows a built-in by its present instance.
inline QVariantMap registerHandlerParams(const QString& secret, const QJsonObject& handler,
                                         const builtin::InstanceNames& names = {}) {
    return {{QStringLiteral("secret"), secret},
            {QStringLiteral("module_name"),
             QString::fromStdString(names.present(handler.value(QStringLiteral("name")).toString().toStdString()))},
            {QStringLiteral("display_name"), handler.value(QStringLiteral("displayName")).toString()},
            {QStringLiteral("provides"), QVariantList{}},
            {QStringLiteral("uses"), handler.value(QStringLiteral("uses")).toArray().toVariantList()}};
}

// [IMPL] A link's params, encoded, are at most this (Fable's L5 on G1039: the engine checks a fixed
// bound; the shell refuses above it before sending).
inline constexpr qsizetype kLinkParamsMaxBytes = 8 * 1024;

// `invoke_intent`'s parameters for a link (G1039): the shell's own form with `from_link: true`, so
// intents_module records the requester `"link:"`. Only IntentsModuleHost::linkRequest's call
// (`link_request`) is built from this (Fable's K3). Nullopt when the params do not encode or are
// larger than kLinkParamsMaxBytes.
inline std::optional<QVariantMap> invokeLinkParams(const QString& intent, const QVariantMap& params) {
    auto p = invokeIntentParams(intent, params);
    if (!p) return std::nullopt;
    if (p->value(QStringLiteral("params_cbor")).toByteArray().size() > kLinkParamsMaxBytes) return std::nullopt;
    p->insert(QStringLiteral("from_link"), true);
    return p;
}

// `get_intent_result`'s answer ({state, ? outcome}) as the host reads it: {state, ? result} where
// `result` is the envelope {ok, data, error, ? message} once the request is resolved.
inline QJsonObject requestResultJson(const QVariantMap& res) {
    QJsonObject out{{QStringLiteral("state"), res.value(QStringLiteral("state")).toString()}};
    if (out.value(QStringLiteral("state")).toString() != QLatin1String("resolved")) return out;
    const QVariantMap outcome = res.value(QStringLiteral("outcome")).toMap();
    QJsonObject envelope;
    const bool approved = outcome.value(QStringLiteral("approved")).toBool();
    envelope.insert(QStringLiteral("ok"), approved);
    if (approved) {
        const QByteArray bytes = outcome.value(QStringLiteral("result_cbor")).toByteArray();
        if (!bytes.isEmpty()) {
            const auto dec = logos::qt::CborVariantCodec::decodeToVariant(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size())));
            if (dec) envelope.insert(QStringLiteral("data"), QJsonValue::fromVariant(*dec));
        }
    } else {
        const QString code = outcome.value(QStringLiteral("error_code")).toString();
        envelope.insert(QStringLiteral("error"), shellErrorOf(code.isEmpty() ? QStringLiteral("failed") : code));
        const QString message = outcome.value(QStringLiteral("error_message")).toString();
        if (!message.isEmpty()) envelope.insert(QStringLiteral("message"), message);
    }
    out.insert(QStringLiteral("result"), envelope);
    return out;
}

// A `pending_intent` record as IntentsModuleHost reads it. JSON carries no byte strings, so:
// `params_cbor` becomes `params` (the decoded map; `params_invalid` when it is not one), and the
// source's `object` and `provenance_object` become lower-case hex (StoreOrder's sourceFromJson).
inline QJsonObject pendingItemJson(const QVariantMap& item) {
    QVariantMap m = item;
    if (m.contains(QStringLiteral("params_cbor"))) {
        const QByteArray bytes = m.take(QStringLiteral("params_cbor")).toByteArray();
        if (!bytes.isEmpty()) {
            const auto dec = logos::qt::CborVariantCodec::decodeToVariant(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(bytes.constData()), static_cast<std::size_t>(bytes.size())));
            if (dec && dec->typeId() == QMetaType::QVariantMap) m.insert(QStringLiteral("params"), *dec);
            else m.insert(QStringLiteral("params_invalid"), true);
        }
    }
    if (m.contains(QStringLiteral("source"))) {
        QVariantMap src = m.value(QStringLiteral("source")).toMap();
        for (const QString& key : {QStringLiteral("object"), QStringLiteral("provenance_object")}) {
            if (src.contains(key) && src.value(key).typeId() == QMetaType::QByteArray)
                src.insert(key, QString::fromLatin1(src.value(key).toByteArray().toHex()));
        }
        m.insert(QStringLiteral("source"), src);
    }
    return QJsonObject::fromVariantMap(m);
}

// The module names whoever asks, and a provider, by its instance. The host knows a built-in by its first name.
inline QJsonArray pendingItemsJson(const QVariantList& items, const builtin::InstanceNames& names = {}) {
    QJsonArray out;
    for (const QVariant& v : items) {
        QJsonObject item = pendingItemJson(v.toMap());
        for (const QString& key : {QStringLiteral("requester"), QStringLiteral("provider")}) {
            if (item.contains(key))
                item.insert(key, QString::fromStdString(names.first(item.value(key).toString().toStdString())));
        }
        out.append(item);
    }
    return out;
}

}  // namespace logos::intents

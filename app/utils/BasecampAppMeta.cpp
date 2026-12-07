#include "BasecampAppMeta.h"

#include <logos/sdk/cbor.hpp>

#include <QFile>

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

QString textField(const Value& map, std::string_view key, const QString& fallback = {}) {
    const Value* v = map.find(key);
    if (!v || !v->is(Kind::Text)) return fallback;
    return QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
}

}  // namespace

std::optional<BasecampAppMeta> BasecampAppMeta::parseCbor(std::span<const std::uint8_t> bytes,
                                                          QString* errorOut) {
    auto dec = logos::sdk::cbor::decode(bytes);
    if (!dec) {
        if (errorOut) *errorOut = QStringLiteral("Invalid basecamp-app.cbor: %1")
                                      .arg(QString::fromUtf8(dec.error().what));
        return std::nullopt;
    }
    if (!dec->is(Kind::Map)) {
        if (errorOut) *errorOut = QStringLiteral("basecamp-app.cbor root must be a CBOR map");
        return std::nullopt;
    }

    BasecampAppMeta meta;
    meta.schema = textField(*dec, "schema");
    if (!meta.schema.isEmpty() && meta.schema != QLatin1String("lcn.basecamp_app_meta.v1")) {
        if (errorOut) {
            *errorOut = QStringLiteral("Unsupported basecamp-app.cbor schema: %1").arg(meta.schema);
        }
        return std::nullopt;
    }
    meta.displayName = textField(*dec, "display_name");
    meta.description = textField(*dec, "description");
    meta.category = textField(*dec, "category", QStringLiteral("general"));
    meta.mainQml = textField(*dec, "main_qml", QStringLiteral("Main.qml"));
    meta.icon = textField(*dec, "icon");
    meta.backendModule = textField(*dec, "backend_module");
    meta.minBasecampVersion = textField(*dec, "min_basecamp_version");
    if (const Value* acts = dec->find("intent_actions"); acts && acts->is(Kind::Array)) {
        for (const Value& item : acts->items()) {
            if (item.is(Kind::Text)) {
                meta.intentActions.append(
                    QString::fromUtf8(item.text_view().data(), static_cast<int>(item.text_view().size())));
            }
        }
    }
    return meta;
}

std::optional<BasecampAppMeta> BasecampAppMeta::parseFile(const QString& filePath, QString* errorOut) {
    QFile f(filePath);
    if (!f.open(QIODevice::ReadOnly)) {
        if (errorOut) *errorOut = QStringLiteral("Failed to open %1: %2").arg(filePath, f.errorString());
        return std::nullopt;
    }
    const QByteArray raw = f.readAll();
    return parseCbor(std::span<const std::uint8_t>(
                         reinterpret_cast<const std::uint8_t*>(raw.constData()),
                         static_cast<std::size_t>(raw.size())),
                     errorOut);
}

QVariantMap BasecampAppMeta::toVariantMap() const {
    return {
        {QStringLiteral("schema"), schema},
        {QStringLiteral("displayName"), displayName},
        {QStringLiteral("description"), description},
        {QStringLiteral("category"), category},
        {QStringLiteral("mainQml"), mainQml},
        {QStringLiteral("icon"), icon},
        {QStringLiteral("backendModule"), backendModule},
        {QStringLiteral("intentActions"), intentActions},
        {QStringLiteral("minBasecampVersion"), minBasecampVersion},
    };
}

}  // namespace logos::lcn

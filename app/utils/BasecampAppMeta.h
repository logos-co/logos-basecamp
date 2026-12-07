#pragma once

#include <QString>
#include <QStringList>
#include <QVariantMap>

#include <cstdint>
#include <optional>
#include <span>

namespace logos::lcn {

// Parsed `ui/basecamp-app.cbor` (`lcn.basecamp_app_meta.v1`, AD-4 / BC-C4).
// Stored in LGX v1 packages as `id == "basecamp-app-meta"`, `kind == "data"`.
struct BasecampAppMeta {
    QString schema;
    QString displayName;
    QString description;
    QString category;
    QString mainQml = QStringLiteral("Main.qml");
    QString icon;
    QString backendModule;
    QStringList intentActions;
    QString minBasecampVersion;

    static std::optional<BasecampAppMeta> parseCbor(std::span<const std::uint8_t> bytes,
                                                    QString* errorOut = nullptr);
    static std::optional<BasecampAppMeta> parseFile(const QString& filePath,
                                                    QString* errorOut = nullptr);
    QVariantMap toVariantMap() const;
};

}  // namespace logos::lcn

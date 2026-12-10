#include "CatalogNames.h"

#include "LogosBasecampPaths.h"

#include <QVariantMap>

namespace logos::trust {

bool reservesCatalogNames()
{
    return (LogosBasecampPaths::isPortableBuild() && !LogosBasecampPaths::isDevPortableBuild())
        || qEnvironmentVariable("LOGOS_RESERVE_CATALOG_NAMES") == QLatin1String("1");
}

QString logosIndexOf(const QVariantList& repositories)
{
    for (const QVariant& v : repositories) {
        const QVariantMap r = v.toMap();
        if (r.value(QStringLiteral("isDefault")).toBool()) return r.value(QStringLiteral("url")).toString();
    }
    return {};
}

} // namespace logos::trust

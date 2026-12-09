#include "CatalogNames.h"

#include "LogosBasecampPaths.h"

namespace logos::trust {

bool reservesCatalogNames()
{
    return (LogosBasecampPaths::isPortableBuild() && !LogosBasecampPaths::isDevPortableBuild())
        || qEnvironmentVariable("LOGOS_RESERVE_CATALOG_NAMES") == QLatin1String("1");
}

} // namespace logos::trust

#pragma once

#include <logos/installer/LogosNames.h>

// The names Logos's catalogue holds. Modules may let a caller in by its name,
// so a package under one installs only if Logos signed it (InstallTrust.h's
// asReplacement(), `official`). package_downloader reads them from Logos's
// catalogue and keeps them; what a package under one is judged is
// basecamp-installer-common's (LogosNames.h), which the installer apps share.
// Whether this build holds them is Basecamp's.
namespace logos::trust {

// Whether the names are Logos's only: in every build Logos publishes; in one a
// developer built (dev, dev portable) only with LOGOS_RESERVE_CATALOG_NAMES=1,
// which can turn the rule on and never off.
bool reservesCatalogNames();

} // namespace logos::trust

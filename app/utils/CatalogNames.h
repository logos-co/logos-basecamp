#pragma once

#include <logos/installer/LogosNames.h>

#include <QString>
#include <QVariantList>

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

// Logos's own index: the repository package_downloader's list
// (listRepositories()) marks `isDefault`, its `url` as given; empty with none.
// Only the words for a package under a Logos name depend on it
// (OfficialNames::indexUrl).
QString logosIndexOf(const QVariantList& repositories);

} // namespace logos::trust

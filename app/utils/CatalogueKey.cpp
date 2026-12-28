#include "CatalogueKey.h"

#ifndef BASECAMP_CATALOGUE_KID
#error "CatalogueKey.cmake gives the key of nix/catalogue/key.pub"
#endif

namespace logos::catalogue {

Key builtInKey() {
    return {QStringLiteral(BASECAMP_CATALOGUE_KID), QStringLiteral(BASECAMP_CATALOGUE_KEY), BASECAMP_CATALOGUE_KEY_IS_FOR_TESTS != 0};
}

QString publisherOf(const QString& publicKeyHex, const Key& builtIn) {
    if (publicKeyHex.isEmpty() || publicKeyHex.compare(builtIn.publicKey, Qt::CaseInsensitive) != 0) return {};
    // With the private half in the source, the name would be a claim that anybody can make.
    return builtIn.forTests ? QStringLiteral("Logos Basecamp's key for tests") : QStringLiteral("Logos Basecamp");
}

}  // namespace logos::catalogue

#pragma once
// The one publisher whose offline catalogue the window can add [G1479]: the public key that this Basecamp was built with. Being
// here gives it no trust. A session trusts it for the apps of a catalogue once the person has added that catalogue.

#include <QString>

namespace logos::catalogue {

struct Key {
    QString kid;         // its name in the trust file
    QString publicKey;   // 96 hex digits
    bool forTests = false;   // everybody has the private half (nix/catalogue/test.key)
};

Key builtInKey();

// The publisher in words, for a key that is the one above, else empty: any other key has only its fingerprint.
QString publisherOf(const QString& publicKeyHex, const Key& builtIn = builtInKey());

}  // namespace logos::catalogue

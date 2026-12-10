#pragma once

#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/PackageTrust.hpp>
#include <logos/installer/core/Trust.hpp>

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

// Trust at install (LGX v1): upgraded from Ed25519 `did:jwk` to post-quantum
// `SLH-DSA-SHA2-192s` (48-byte public key + `kid`) + `BLAKE3-256` + `trust.cbor`
// continuity via `BasecampInstaller::core` (`Trust.hpp`, `PackageTrust.hpp`),
// preserving Basecamp's host-shell policy rules (built-ins, reserved names,
// `<app>_backend` hijacking protection, and `[BC-C5]` anti-spoofing consent).
namespace logos::trust {

// Converts a 48-byte SLH-DSA-SHA2-192s public key (hex or raw QByteArray) to bytes.
std::vector<std::uint8_t> decodePublicKey(const QString& hexOrKey);
QString encodePublicKeyHex(std::span<const std::uint8_t> publicKey);
QString fingerprintOfKey(const QString& publicKeyHex);

// Applies Basecamp's host-shell replacement rules to a `Package` judged against `trust.cbor`.
Package asReplacement(Package package, const QVariantMap& record, const QStringList& bundled,
                      const LogosKeys& logos = defaultLogosKeys());

// Who may call package_manager / storage fetchers.
QStringList packageModuleCallers();

// Applies asReplacement() plus `<app>_backend` collision guard.
Package asInstall(Package package, const QString& type, const QVariantMap& record,
                  const QVariantMap& backendRecord, const QStringList& bundled,
                  const LogosKeys& logos = defaultLogosKeys());

// Reserved runtime/shell identity names that no installed package may claim.
QStringList identityNames();
QStringList updatableBundledModules();
QStringList reservedNames(const QStringList& modules, const QStringList& apps);
QStringList reservedFor(const QStringList& bundled, const QVariantList& installed,
                        const QVariantList& plan);
bool isReservedName(const QString& name, const QStringList& reserved);

// Local `.lgx` path validation (forbids UNC/network shares).
QString localPackagePath(const QString& path, bool fromPackageManager);

// BLAKE3-256 digest of a local file in lowercase hex; empty on error.
QString blake3OfFile(const QString& path);

// Whether a confirm request targets a local `.lgx` file.
bool requestsLocalFile(const QVariantMap& params);

// Converts a `TrustSummary` into the QVariantMap consumed by QML trust notices & dialogs.
QVariantMap summaryToVariantMap(const TrustSummary& summary);

// The install sheet's trust section for what the Package Manager inspected (Fable's F7 on 70b4d0a):
// the signer of `package_inspect_record`, whose signature the Package Manager validated under an
// accepted trust anchor for this exact package (PM l.1290-1293), named as the keyring names it. A
// key that is not 48 bytes is `unknown`. Never the requester's own `signer_kid`.
QVariantMap inspectedSignerVerdict(const QString& name, const QString& version, const QByteArray& signerPublicKey,
                                   const TrustDocument& keyring, const LogosKeys& logos = defaultLogosKeys());

// Builds a `[BC-C5]` strictly separated consent dialog model
// `{ authenticatedFacts: {...}, untrustedPublisherClaims: {...} }`.
QVariantMap buildConsentDialogModel(const Package& pkg,
                                    const std::vector<logos::installer::ModuleDeclarationInfo>& modules,
                                    const TrustDocument& trustDoc,
                                    const QString& fromVersion = {},
                                    const QString& claimedDisplayName = {},
                                    const QString& claimedDescription = {},
                                    const LogosKeys& logos = defaultLogosKeys());

}  // namespace logos::trust

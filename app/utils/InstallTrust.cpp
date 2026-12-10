#include "InstallTrust.h"

#include "BuiltInApps.h"
#include "interfaces/DefaultApps.h"

#include <logos/installer/qt/IntentConsentPresenter.h>

#include <QDir>
#include <QFile>

#include <algorithm>
#include <utility>

namespace logos::trust {

namespace {

bool containsKey(const std::vector<std::vector<std::uint8_t>>& keys,
                 std::span<const std::uint8_t> needle) {
    if (needle.size() != kSlhDsa192sPublicKeyBytes) return false;
    return std::any_of(keys.begin(), keys.end(), [&](const auto& k) {
        return k.size() == needle.size() && std::equal(k.begin(), k.end(), needle.begin());
    });
}

}  // namespace

std::vector<std::uint8_t> decodePublicKey(const QString& hexOrKey) {
    QString trimmed = hexOrKey.trimmed();
    if (trimmed.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)) {
        trimmed = trimmed.mid(2);
    }
    auto bytes = logos::installer::hash::from_hex(trimmed.toStdString());
    if (!bytes || bytes->size() != kSlhDsa192sPublicKeyBytes) return {};
    return *bytes;
}

QString encodePublicKeyHex(std::span<const std::uint8_t> publicKey) {
    if (publicKey.empty()) return {};
    return QString::fromStdString(logos::installer::hash::to_hex_lower(publicKey));
}

QString fingerprintOfKey(const QString& publicKeyHex) {
    const auto key = decodePublicKey(publicKeyHex);
    if (key.empty()) return {};
    return QString::fromStdString(fingerprint(key));
}

Package asReplacement(Package package, const QVariantMap& record, const QStringList& bundled,
                      const LogosKeys& logos) {
    const QString qName = QString::fromStdString(package.name);
    // (logosd reserves no view-id prefix: a view instance's id is the Runtime's, G975.)
    if (builtin::isBuiltIn(qName) || isReservedName(qName, identityNames())) {
        package.status = Status::Invalid;
        package.built_in = true;
        return package;
    }
    const bool isLogosKey = containsKey(logos.public_keys, package.signer_public_key);
    if (isReservedName(qName, bundled) && !isLogosKey) {
        package.status = Status::Invalid;
        package.reserved = true;
        return package;
    }

    const QString installType = record.value(QStringLiteral("installType")).toString();
    if (installType == QLatin1String("embedded")) {
        if (!logos.public_keys.empty() && !isLogosKey) {
            package.replaces_signed_by = logos.public_keys.front();
        }
        return package;
    }
    if (installType != QLatin1String("user")) {
        return package;
    }

    const auto hadKey = decodePublicKey(record.value(QStringLiteral("signerPublicKey")).toString());
    if (hadKey.empty()) {
        if (!package.signer_public_key.empty() && !isLogosKey) {
            package.replaces_unverified = true;
        }
        return package;
    }

    const bool logosBefore = containsKey(logos.public_keys, hadKey) || containsKey(logos.revoked, hadKey);
    if (hadKey != package.signer_public_key && !(logosBefore && isLogosKey)) {
        package.replaces_signed_by = hadKey;
    }
    return package;
}

QStringList packageModuleCallers() {
    return defaultapps::packageModuleCallers();
}

Package asInstall(Package package, const QString& type, const QVariantMap& record,
                  const QVariantMap& backendRecord, const QStringList& bundled,
                  const LogosKeys& logos) {
    package = asReplacement(std::move(package), record, bundled, logos);
    if (type == QLatin1String("ui_qml") && !backendRecord.isEmpty()) {
        package.status = Status::Invalid;
        package.backend_taken = true;
    }
    return package;
}

QStringList identityNames() {
    return {
        QStringLiteral("core"),
        QStringLiteral("core_service"),
        QStringLiteral("main_ui"),
        QStringLiteral("logos_link"),
        QStringLiteral("basecamp_shell"),
        QStringLiteral("basecamp_view"),
        QStringLiteral("logosctl"),
        QStringLiteral("lcn_call"),
        QStringLiteral("logos_package_manager"),
        QStringLiteral("logos_capability_authority"),
        QStringLiteral("logos_module_loader"),
    };
}

QStringList updatableBundledModules() {
    return {QStringLiteral("storage_module")};
}

QStringList reservedNames(const QStringList& modules, const QStringList& apps) {
    QStringList names;
    for (const QString& module : modules) {
        if (!updatableBundledModules().contains(module, Qt::CaseInsensitive)) {
            names << module;
        }
    }
    names << packageModuleCallers() << QStringLiteral("intents_module")
          << QStringLiteral("https_fetch_module") << QStringLiteral("lcn_local_store");
    for (const QString& app : apps) {
        names << app << app + QStringLiteral("_backend");
    }
    return names;
}

QStringList reservedFor(const QStringList& bundled, const QVariantList& installed,
                        const QVariantList& plan) {
    QStringList names = bundled;
    for (const QVariantList* packages : {&installed, &plan}) {
        for (const QVariant& v : *packages) {
            const QVariantMap package = v.toMap();
            if (package.value(QStringLiteral("type")).toString() == QLatin1String("ui_qml")) {
                names << package.value(QStringLiteral("name")).toString() + QStringLiteral("_backend");
            }
        }
    }
    return names;
}

bool isReservedName(const QString& name, const QStringList& reserved) {
    return reserved.contains(name, Qt::CaseInsensitive);
}

QString localPackagePath(const QString& path, bool fromPackageManager) {
    if (!fromPackageManager || path.size() < 2) return {};
    const auto separator = [](QChar c) { return c == QLatin1Char('/') || c == QLatin1Char('\\'); };
    if (separator(path.at(0)) && separator(path.at(1))) return {};
    if (!QDir::isAbsolutePath(path) || !path.endsWith(QLatin1String(".lgx"), Qt::CaseInsensitive)) {
        return {};
    }
    return path;
}

QString blake3OfFile(const QString& path) {
    const auto d = logos::installer::hash::blake3_256_file(path.toStdString());
    if (!d) return {};
    return QString::fromStdString(logos::installer::hash::to_hex_lower(*d));
}

bool requestsLocalFile(const QVariantMap& params) {
    return !params.value(QStringLiteral("localPath")).toString().isEmpty();
}

QVariantMap inspectedSignerVerdict(const QString& name, const QString& version, const QByteArray& signerPublicKey,
                                   const TrustDocument& keyring, const LogosKeys& logos) {
    Package pkg;
    pkg.name = name.toStdString();
    pkg.version = version.toStdString();
    pkg.signer_public_key.assign(reinterpret_cast<const std::uint8_t*>(signerPublicKey.constData()),
                                 reinterpret_cast<const std::uint8_t*>(signerPublicKey.constData()) + signerPublicKey.size());
    pkg.status = pkg.signer_public_key.size() == kSlhDsa192sPublicKeyBytes ? Status::Trusted : Status::Unknown;
    const auto sum = summarize({pkg}, keyring, pkg.name, logos);
    return summaryToVariantMap(sum).value(QStringLiteral("byName")).toMap().value(name).toMap();
}

QVariantMap summaryToVariantMap(const TrustSummary& summary) {
    auto pubToMap = [](const PublisherVerdict& p) {
        QStringList pkgs;
        for (const auto& s : p.packages) pkgs << QString::fromStdString(s);
        return QVariantMap{
            {QStringLiteral("kid"), QString::fromStdString(p.kid)},
            {QStringLiteral("publicKey"), QString::fromStdString(p.public_key_hex)},
            {QStringLiteral("fingerprint"), QString::fromStdString(p.fingerprint)},
            {QStringLiteral("name"), QString::fromStdString(p.claimed_name)},
            {QStringLiteral("url"), QString::fromStdString(p.claimed_url)},
            {QStringLiteral("packages"), pkgs},
            {QStringLiteral("impersonates"), QString::fromStdString(p.impersonates)},
        };
    };

    auto pkgToMap = [](const PackageVerdict& v) {
        return QVariantMap{
            {QStringLiteral("name"), QString::fromStdString(v.name)},
            {QStringLiteral("version"), QString::fromStdString(v.version)},
            {QStringLiteral("status"), QString::fromStdString(statusName(v.status))},
            {QStringLiteral("signerKid"), QString::fromStdString(v.signer_kid)},
            {QStringLiteral("signerPublicKey"), QString::fromStdString(v.signer_public_key_hex)},
            {QStringLiteral("signerFingerprint"), QString::fromStdString(v.signer_fingerprint)},
            {QStringLiteral("blake3Digest"), QString::fromStdString(v.blake3_digest)},
            {QStringLiteral("publisher"), QString::fromStdString(v.publisher)},
            {QStringLiteral("claimedSignerName"), QString::fromStdString(v.claimed_signer_name)},
            {QStringLiteral("claimedSignerUrl"), QString::fromStdString(v.claimed_signer_url)},
            {QStringLiteral("impersonates"), QString::fromStdString(v.impersonates)},
            {QStringLiteral("builtIn"), v.built_in},
            {QStringLiteral("reserved"), v.reserved},
            {QStringLiteral("backendTaken"), v.backend_taken},
            {QStringLiteral("checkFailed"), v.check_failed},
            {QStringLiteral("replaces"), QString::fromStdString(v.replaces)},
            {QStringLiteral("replacesUnverified"), v.replaces_unverified},
            {QStringLiteral("installed"), v.installed},
            {QStringLiteral("offered"), v.offered},
        };
    };

    QVariantList attention;
    for (const auto& a : summary.attention_packages) attention << pkgToMap(a);

    QVariantList untrusted;
    for (const auto& u : summary.untrusted_publishers) untrusted << pubToMap(u);

    QVariantMap byName;
    for (const auto& [k, v] : summary.by_name) {
        byName.insert(QString::fromStdString(k), pkgToMap(v));
    }

    QVariantMap out{
        {QStringLiteral("needsPrompt"), summary.needs_prompt},
        {QStringLiteral("blocked"), summary.blocked},
        {QStringLiteral("canTrust"), summary.can_trust},
        {QStringLiteral("trustCoversAll"), summary.trust_covers_all},
        {QStringLiteral("attention"), attention},
        {QStringLiteral("untrustedPublishers"), untrusted},
        {QStringLiteral("byName"), byName},
    };
    if (summary.trust_candidate) {
        out.insert(QStringLiteral("trustCandidate"), pubToMap(*summary.trust_candidate));
    }
    return out;
}

QVariantMap buildConsentDialogModel(
    const Package& pkg,
    const std::vector<logos::installer::ModuleDeclarationInfo>& modules,
    const TrustDocument& trustDoc,
    const QString& fromVersion,
    const QString& claimedDisplayName,
    const QString& claimedDescription,
    const LogosKeys& logos) {
    const auto pres = logos::installer::buildConsentPresentation(
        pkg,
        modules,
        trustDoc,
        fromVersion.toStdString(),
        claimedDisplayName.toStdString(),
        claimedDescription.toStdString(),
        logos);
    return logos::installer::qt::IntentConsentPresenter::toDialogModel(pres);
}

}  // namespace logos::trust

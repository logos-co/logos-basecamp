#include "InstalledIntegrity.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/Semver.hpp>
#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstring>

namespace logos::integrity {

namespace {

// Resolves a relative artifact path strictly inside `packageDir`, rejecting any `..`
// traversal or symlink escape outside `packageDir` ([P2-C3]).
bool resolveContainedArtifactPath(const QDir& packageDir,
                                  const QString& rawPath,
                                  QString* resolvedOut) {
    if (rawPath.isEmpty()) return false;
    const QString rootCanon = QFileInfo(packageDir.absolutePath()).canonicalFilePath();
    if (rootCanon.isEmpty()) return false;

    const QString candidate = QDir::isAbsolutePath(rawPath)
                                  ? QDir::cleanPath(rawPath)
                                  : QDir::cleanPath(packageDir.absoluteFilePath(rawPath));
    // Reject obvious lexical escape before touching disk.
    const QString rootPrefix = rootCanon.endsWith(QLatin1Char('/'))
                                   ? rootCanon
                                   : (rootCanon + QLatin1Char('/'));
    if (!QDir::isAbsolutePath(rawPath)) {
        const QString cleanRoot = QDir::cleanPath(packageDir.absolutePath());
        const QString cleanPrefix = cleanRoot.endsWith(QLatin1Char('/'))
                                        ? cleanRoot
                                        : (cleanRoot + QLatin1Char('/'));
        if (!candidate.startsWith(cleanPrefix)) {
            return false;
        }
    }
    // If file exists on disk, verify its canonical path (resolving symlinks) is still inside root.
    if (QFileInfo::exists(candidate)) {
        const QString canon = QFileInfo(candidate).canonicalFilePath();
        if (canon.isEmpty() || !canon.startsWith(rootPrefix)) {
            return false;
        }
    }
    if (resolvedOut) *resolvedOut = candidate;
    return true;
}

}  // namespace

QByteArray blake3File(const QString& path) {
    const auto d = logos::installer::hash::blake3_256_file(path.toStdString());
    if (!d) return {};
    return QByteArray(reinterpret_cast<const char*>(d->data()), static_cast<int>(d->size()));
}

Problem verifyArtifacts(const QList<InstalledArtifactRecord>& artifacts,
                        QString* failedArtifactId) {
    using Kind = Problem::Kind;
    if (artifacts.isEmpty()) {
        return {QStringLiteral("installed package lists no verifiable artifacts"), Kind::Unverifiable};
    }

    for (const InstalledArtifactRecord& art : artifacts) {
        if (art.expectedBlake3.size() != static_cast<int>(logos::installer::hash::kBlake3Bytes)) {
            if (failedArtifactId) *failedArtifactId = art.id;
            return {QStringLiteral("artifact %1 has an invalid BLAKE3-256 digest length").arg(art.id),
                    Kind::Unverifiable};
        }
        if (art.localPath.isEmpty() || !QFile::exists(art.localPath)) {
            if (failedArtifactId) *failedArtifactId = art.id;
            return {QStringLiteral("artifact %1 is missing on disk").arg(art.id), Kind::Changed};
        }
        const QByteArray actual = blake3File(art.localPath);
        if (actual.size() != art.expectedBlake3.size()) {
            if (failedArtifactId) *failedArtifactId = art.id;
            return {QStringLiteral("artifact %1 could not be hashed").arg(art.id), Kind::Unchecked};
        }
        if (actual != art.expectedBlake3) {
            if (failedArtifactId) *failedArtifactId = art.id;
            return {QStringLiteral("artifact %1 failed BLAKE3-256 integrity verification").arg(art.id),
                    Kind::Changed};
        }
    }
    return {};
}

Problem examine(const QString& packageDir) {
    using Kind = Problem::Kind;
    const QDir dir(packageDir);
    if (!dir.exists()) {
        return {QStringLiteral("the installed package is missing"), Kind::Unverifiable};
    }

    // 1. Canonical LGX v1 installed layout: `artifacts.cbor` containing
    //    `[{ id, kind, local_path, hash: bstr(32) }]`.
    const QString artifactsCborPath = dir.filePath(QStringLiteral("artifacts.cbor"));
    if (QFile::exists(artifactsCborPath)) {
        QFile f(artifactsCborPath);
        if (!f.open(QIODevice::ReadOnly)) {
            return {QStringLiteral("its artifacts.cbor could not be read"), Kind::Unchecked};
        }
        const QByteArray raw = f.readAll();
        auto dec = logos::sdk::cbor::decode(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(raw.constData()),
            static_cast<std::size_t>(raw.size())));
        if (!dec || !dec->is(logos::sdk::cbor::Kind::Array)) {
            return {QStringLiteral("its artifacts.cbor is malformed"), Kind::Unverifiable};
        }
        QList<InstalledArtifactRecord> records;
        for (const auto& item : dec->items()) {
            // [P2-C3]: fail closed if any entry is not a Map or lacks required fields.
            if (!item.is(logos::sdk::cbor::Kind::Map)) {
                return {QStringLiteral("its artifacts.cbor contains a non-map entry"), Kind::Unverifiable};
            }
            const auto* vId = item.find("id");
            const auto* vPath = item.find("local_path");
            const auto* vHash = item.find("hash");
            if (!vId || !vId->is(logos::sdk::cbor::Kind::Text) || vId->text_view().empty() ||
                !vPath || !vPath->is(logos::sdk::cbor::Kind::Text) || vPath->text_view().empty() ||
                !vHash || !vHash->is(logos::sdk::cbor::Kind::Bytes) ||
                vHash->data().size() != logos::installer::hash::kBlake3Bytes) {
                return {QStringLiteral("its artifacts.cbor entry is missing required id, local_path, or 32-byte hash"),
                        Kind::Unverifiable};
            }
            InstalledArtifactRecord rec;
            rec.id = QString::fromUtf8(vId->text_view().data(), static_cast<int>(vId->text_view().size()));
            if (const auto* vKind = item.find("kind"); vKind && vKind->is(logos::sdk::cbor::Kind::Text)) {
                rec.kind = QString::fromUtf8(vKind->text_view().data(), static_cast<int>(vKind->text_view().size()));
            }
            const QString rawPath =
                QString::fromUtf8(vPath->text_view().data(), static_cast<int>(vPath->text_view().size()));
            if (!resolveContainedArtifactPath(dir, rawPath, &rec.localPath)) {
                return {QStringLiteral("artifact %1 path escapes package directory").arg(rec.id),
                        Kind::Unverifiable};
            }
            rec.expectedBlake3 = QByteArray(
                reinterpret_cast<const char*>(vHash->data().data()), static_cast<int>(vHash->data().size()));
            records.append(std::move(rec));
        }
        return verifyArtifacts(records);
    }

    // 2. If `artifacts.cbor` is absent, verify all variant artifact BLAKE3-256 hashes from
    //    `manifest.cbor` against files on disk — NEVER return OK without verifying BLAKE3-256 ([P2-C3]).
    const QString manifestCborPath = dir.filePath(QStringLiteral("manifest.cbor"));
    if (QFile::exists(manifestCborPath)) {
        QFile mf(manifestCborPath);
        if (!mf.open(QIODevice::ReadOnly)) {
            return {QStringLiteral("its manifest.cbor could not be read"), Kind::Unchecked};
        }
        const QByteArray raw = mf.readAll();
        auto dec = logos::sdk::cbor::decode(std::span<const std::uint8_t>(
            reinterpret_cast<const std::uint8_t*>(raw.constData()),
            static_cast<std::size_t>(raw.size())));
        if (!dec || !dec->is(logos::sdk::cbor::Kind::Map)) {
            return {QStringLiteral("its manifest.cbor is not deterministic CBOR"), Kind::Unverifiable};
        }
        const auto* variants = dec->find("variants");
        if (!variants || !variants->is(logos::sdk::cbor::Kind::Array) || variants->items().empty()) {
            return {QStringLiteral("its manifest.cbor contains no verifiable variant artifacts"),
                    Kind::Unverifiable};
        }
        QList<InstalledArtifactRecord> records;
        for (const auto& v : variants->items()) {
            if (!v.is(logos::sdk::cbor::Kind::Map)) {
                return {QStringLiteral("its manifest.cbor has a malformed variant entry"), Kind::Unverifiable};
            }
            QString variantDirPrefix;
            if (const auto* vid = v.find("id"); vid && vid->is(logos::sdk::cbor::Kind::Text)) {
                variantDirPrefix = QStringLiteral("variants/") +
                                   QString::fromUtf8(vid->text_view().data(), static_cast<int>(vid->text_view().size()));
            }
            const auto* arts = v.find("artifacts");
            if (!arts || !arts->is(logos::sdk::cbor::Kind::Array)) {
                return {QStringLiteral("its manifest.cbor variant is missing artifacts"), Kind::Unverifiable};
            }
            for (const auto& art : arts->items()) {
                if (!art.is(logos::sdk::cbor::Kind::Map)) {
                    return {QStringLiteral("its manifest.cbor has a malformed artifact entry"),
                            Kind::Unverifiable};
                }
                const auto* aId = art.find("id");
                const auto* aPath = art.find("path");
                if (!aPath) aPath = art.find("local_path");
                const auto* aHash = art.find("hash");
                if (!aId || !aId->is(logos::sdk::cbor::Kind::Text) || aId->text_view().empty() ||
                    !aPath || !aPath->is(logos::sdk::cbor::Kind::Text) || aPath->text_view().empty() ||
                    !aHash || !aHash->is(logos::sdk::cbor::Kind::Bytes) ||
                    aHash->data().size() != logos::installer::hash::kBlake3Bytes) {
                    return {QStringLiteral("its manifest.cbor artifact is missing id, path, or 32-byte hash"),
                            Kind::Unverifiable};
                }
                InstalledArtifactRecord rec;
                rec.id = QString::fromUtf8(aId->text_view().data(), static_cast<int>(aId->text_view().size()));
                if (const auto* aKind = art.find("kind"); aKind && aKind->is(logos::sdk::cbor::Kind::Text)) {
                    rec.kind = QString::fromUtf8(aKind->text_view().data(), static_cast<int>(aKind->text_view().size()));
                }
                const QString relPath = QString::fromUtf8(
                    aPath->text_view().data(), static_cast<int>(aPath->text_view().size()));
                QString resolved;
                // Accept either `variants/<vid>/<relPath>` (staged LGX tree) or `<relPath>` directly in packageDir.
                const QString stagedRel =
                    variantDirPrefix.isEmpty() ? relPath : (variantDirPrefix + QLatin1Char('/') + relPath);
                if (!variantDirPrefix.isEmpty() &&
                    resolveContainedArtifactPath(dir, stagedRel, &resolved) &&
                    QFileInfo::exists(resolved)) {
                    rec.localPath = resolved;
                } else if (resolveContainedArtifactPath(dir, relPath, &resolved)) {
                    rec.localPath = resolved;
                } else {
                    return {QStringLiteral("manifest artifact %1 path escapes package directory").arg(rec.id),
                            Kind::Unverifiable};
                }
                rec.expectedBlake3 = QByteArray(
                    reinterpret_cast<const char*>(aHash->data().data()),
                    static_cast<int>(aHash->data().size()));
                records.append(std::move(rec));
            }
        }
        return verifyArtifacts(records);
    }

    // 3. No verifiable LGX v1 manifest present.
    return {QStringLiteral("its manifest.cbor / artifacts.cbor is missing"), Kind::Unverifiable};
}

Problem problemWithAny(const QStringList& paths, const QString& installRoot,
                       QString* failedPackageDir) {
    return problemWithAny(paths, installRoot, &examine, failedPackageDir);
}

Preflight preflight(const ICoreRuntime& core, const QString& moduleName,
                    const QString& installRoot) {
    return preflight(core, moduleName, installRoot, &examine);
}

void preflightInBackground(const QString& modulesInfoJson, const QString& moduleName,
                           const QString& installRoot, QObject* context,
                           std::function<void(const Preflight&)> done) {
    preflightInBackground(modulesInfoJson, moduleName, installRoot, &examine, context,
                          std::move(done));
}

QString copyThatRuns(const QString& name, const QStringList& modulesDirs) {
    QString winner;
    std::string winnerVersion;
    for (const QString& modulesDir : modulesDirs) {
        if (modulesDir.isEmpty()) continue;
        const QString dir = QDir(modulesDir).filePath(name);
        QString versionStr;

        QFile cborFile(QDir(dir).filePath(QStringLiteral("manifest.cbor")));
        if (cborFile.open(QIODevice::ReadOnly)) {
            const QByteArray raw = cborFile.readAll();
            auto dec = logos::sdk::cbor::decode(std::span<const std::uint8_t>(
                reinterpret_cast<const std::uint8_t*>(raw.constData()),
                static_cast<std::size_t>(raw.size())));
            if (dec && dec->is(logos::sdk::cbor::Kind::Map)) {
                const auto* pkg = dec->find("package");
                const auto* ver = dec->find("version");
                if (pkg && pkg->is(logos::sdk::cbor::Kind::Text) &&
                    QString::fromUtf8(pkg->text_view().data(), static_cast<int>(pkg->text_view().size())) == name &&
                    ver && ver->is(logos::sdk::cbor::Kind::Text)) {
                    versionStr = QString::fromUtf8(ver->text_view().data(),
                                                   static_cast<int>(ver->text_view().size()));
                }
            }
        }
        if (versionStr.isEmpty()) {
            QFile jsonFile(QDir(dir).filePath(QStringLiteral("manifest.json")));
            if (jsonFile.open(QIODevice::ReadOnly)) {
                const QJsonObject manifest = QJsonDocument::fromJson(jsonFile.readAll()).object();
                if (manifest.value(QStringLiteral("name")).toString() == name &&
                    manifest.value(QStringLiteral("type")).toString() == QLatin1String("core")) {
                    versionStr = manifest.value(QStringLiteral("version")).toString();
                }
            }
        }
        if (versionStr.isEmpty()) continue;

        const std::string verStd = versionStr.toStdString();
        if (!winner.isEmpty() && logos::installer::semver::compare(winnerVersion, verStd) > 0) {
            continue;
        }
        winner = dir;
        winnerVersion = verStd;
    }
    return winner;
}

}  // namespace logos::integrity

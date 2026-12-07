#include "InstalledIntegrity.h"

#include <logos/installer/core/Blake3.hpp>
#include <logos/installer/core/Semver.hpp>
#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>

#include <cstring>

namespace logos::integrity {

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
            if (!item.is(logos::sdk::cbor::Kind::Map)) continue;
            InstalledArtifactRecord rec;
            if (const auto* v = item.find("id"); v && v->is(logos::sdk::cbor::Kind::Text)) {
                rec.id = QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
            }
            if (const auto* v = item.find("kind"); v && v->is(logos::sdk::cbor::Kind::Text)) {
                rec.kind = QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
            }
            if (const auto* v = item.find("local_path"); v && v->is(logos::sdk::cbor::Kind::Text)) {
                const QString lp = QString::fromUtf8(v->text_view().data(), static_cast<int>(v->text_view().size()));
                rec.localPath = QDir::isAbsolutePath(lp) ? lp : dir.filePath(lp);
            }
            if (const auto* v = item.find("hash"); v && v->is(logos::sdk::cbor::Kind::Bytes)) {
                rec.expectedBlake3 = QByteArray(
                    reinterpret_cast<const char*>(v->data().data()), static_cast<int>(v->data().size()));
            }
            records.append(std::move(rec));
        }
        return verifyArtifacts(records);
    }

    // 2. Canonical LGX v1 `manifest.cbor` + `manifest.cose` presence check.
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
        return {};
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

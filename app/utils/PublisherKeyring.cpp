#include "PublisherKeyring.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSaveFile>

#include <algorithm>

#ifdef Q_OS_UNIX
#include <sys/stat.h>
#endif

namespace logos::trust {

PublisherKeyring::PublisherKeyring(QObject* parent, LogosKeys logos)
    : QObject(parent), m_logos(std::move(logos)) {}

void PublisherKeyring::setTrustFilePath(const QString& trustCborPath) {
    m_trustPath = trustCborPath;
    refresh();
}

bool PublisherKeyring::isLogosKey(std::span<const std::uint8_t> pubKey) const {
    if (pubKey.size() != kSlhDsa192sPublicKeyBytes) return false;
    auto matches = [&](const auto& list) {
        return std::any_of(list.begin(), list.end(), [&](const auto& k) {
            return k.size() == pubKey.size() && std::equal(k.begin(), k.end(), pubKey.begin());
        });
    };
    return matches(m_logos.public_keys) || matches(m_logos.revoked);
}

QVariantList PublisherKeyring::publishers() const {
    QVariantList rows;
    for (const TrustAnchor& a : m_doc.anchors) {
        const QString kidStr = QString::fromStdString(formatKid(a.kid));
        const QString pubHex = encodePublicKeyHex(a.public_key);
        const QString fp = QString::fromStdString(fingerprint(a.public_key));
        const bool builtIn = isLogosKey(a.public_key);
        QString label = QString::fromStdString(
            publisherName(a.display_name.empty() ? formatKid(a.kid) : a.display_name,
                          a.public_key, m_logos));
        if (label.isEmpty()) label = QStringLiteral("key ") + fp;
        QStringList pkgs;
        for (const auto& p : a.packages) pkgs << QString::fromStdString(p);
        rows << QVariantMap{
            {QStringLiteral("name"), kidStr},
            {QStringLiteral("kid"), kidStr},
            {QStringLiteral("did"), pubHex},  // kept for backwards QML column compatibility
            {QStringLiteral("publicKey"), pubHex},
            {QStringLiteral("fingerprint"), fp},
            {QStringLiteral("displayName"), label},
            {QStringLiteral("url"), QString::fromStdString(publisherUrl(a.url, a.public_key, m_logos))},
            {QStringLiteral("packages"), pkgs},
            {QStringLiteral("builtIn"), builtIn},
            {QStringLiteral("busy"), m_removing.contains(kidStr)},
        };
    }

    std::sort(rows.begin(), rows.end(), [](const QVariant& a, const QVariant& b) {
        const QVariantMap x = a.toMap();
        const QVariantMap y = b.toMap();
        const bool xLogos = x.value(QStringLiteral("builtIn")).toBool();
        if (xLogos != y.value(QStringLiteral("builtIn")).toBool()) return xLogos;
        return x.value(QStringLiteral("displayName")).toString().compare(
                   y.value(QStringLiteral("displayName")).toString(), Qt::CaseInsensitive) < 0;
    });
    return rows;
}

void PublisherKeyring::refresh() {
    if (m_trustPath.isEmpty()) {
        m_doc = TrustDocument{};
        m_doc.revision = 1;
        m_readable = true;
        emit changed();
        return;
    }

    QFile f(m_trustPath);
    if (!f.exists()) {
        m_doc = TrustDocument{};
        m_doc.revision = 1;
        m_readable = true;
        emit changed();
        return;
    }

    if (!f.open(QIODevice::ReadOnly)) {
        m_readable = false;
        emit changeFailed({}, tr("Couldn't open trust.cbor: %1").arg(f.errorString()));
        emit changed();
        return;
    }
    const QByteArray raw = f.readAll();
    std::string err;
    auto parsed = parseTrustCbor(std::span<const std::uint8_t>(
                                     reinterpret_cast<const std::uint8_t*>(raw.constData()),
                                     static_cast<std::size_t>(raw.size())),
                                 &err);
    if (!parsed) {
        m_readable = false;
        emit changeFailed({}, tr("Couldn't parse trust.cbor: %1").arg(QString::fromStdString(err)));
        emit changed();
        return;
    }
    m_doc = std::move(*parsed);
    m_readable = true;
    emit changed();
}

bool PublisherKeyring::saveDocument(const TrustDocument& nextDoc,
                                    bool tryLiveReload,
                                    QString* errorOut) {
    std::string err;
    if (!validateTrustDocument(nextDoc, &err)) {
        if (errorOut) *errorOut = QString::fromStdString(err);
        return false;
    }
    if (m_readable && m_doc.revision > 0) {
        const ContinuityCheck cc = checkTrustContinuity(m_doc, nextDoc, /*require_additive_only=*/false);
        if (!cc.ok) {
            if (errorOut) *errorOut = QString::fromStdString(cc.error);
            return false;
        }
    }

    const std::vector<std::uint8_t> encoded = encodeTrustCbor(nextDoc);

    auto writeAtomic0600 = [&]() -> bool {
        if (m_trustPath.isEmpty()) return true;
        QDir().mkpath(QFileInfo(m_trustPath).absolutePath());
        QSaveFile sf(m_trustPath);
        if (!sf.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
            if (errorOut) *errorOut = sf.errorString();
            return false;
        }
        const qint64 written = sf.write(reinterpret_cast<const char*>(encoded.data()),
                                        static_cast<qint64>(encoded.size()));
        if (written != static_cast<qint64>(encoded.size())) {
            sf.cancelWriting();
            if (errorOut) *errorOut = QStringLiteral("Short write to trust.cbor");
            return false;
        }
        if (!sf.commit()) {
            if (errorOut) *errorOut = sf.errorString();
            return false;
        }
#ifdef Q_OS_UNIX
        ::chmod(QFile::encodeName(m_trustPath).constData(), 0600);
#endif
        return true;
    };

    // [P2-C3]: When attached to a live connected logosd, invoke `reload-package-trust`
    // FIRST (which atomically persists trust.cbor + trust-mark.cbor inside logosd).
    // Only write via QSaveFile + set m_restartRequired when offline/unavailable or on
    // withdrawal ([I179]); never write or flag restart on daemon validation rejection!
    if (tryLiveReload && m_liveReload) {
        QString reloadErr;
        const LiveReloadStatus status = m_liveReload(encoded, &reloadErr);
        if (status == LiveReloadStatus::Rejected) {
            if (errorOut) *errorOut = reloadErr.isEmpty() ? QStringLiteral("Trust update rejected by daemon") : reloadErr;
            return false;
        }
        if (status == LiveReloadStatus::DaemonUnavailable) {
            if (!writeAtomic0600()) return false;
            m_restartRequired = true;
            emit restartRequiredChanged();
        }
        // AppliedOnline: logosd atomically persisted trust.cbor + trust-mark.cbor online.
    } else {
        if (!writeAtomic0600()) return false;
        if (!tryLiveReload) {
            // Withdrawals always require a full logosd restart ([I179]).
            m_restartRequired = true;
            emit restartRequiredChanged();
        }
    }

    m_doc = nextDoc;
    m_readable = true;
    emit changed();
    return true;
}

bool PublisherKeyring::addPublisher(const QString& kid,
                                    const QString& publicKeyHex,
                                    const QStringList& packages,
                                    const QString& displayName,
                                    const QString& url,
                                    QString* errorOut) {
    const auto pubKey = decodePublicKey(publicKeyHex);
    if (!isValidPublicKey(pubKey)) {
        const QString msg = QStringLiteral("Invalid 48-byte SLH-DSA-SHA2-192s public key");
        if (errorOut) *errorOut = msg;
        emit changeFailed(kid, msg);
        return false;
    }
    const QByteArray kidBytes = kid.toUtf8();
    std::vector<std::uint8_t> kidVec(kidBytes.begin(), kidBytes.end());
    if (!isValidKid(kidVec)) {
        const QString msg = QStringLiteral("Invalid key identifier (kid)");
        if (errorOut) *errorOut = msg;
        emit changeFailed(kid, msg);
        return false;
    }

    TrustDocument next = m_doc;
    next.format = std::string(kTrustFormatV2);
    next.signing_profile = std::string(kSigningProfileSlhDsa192s);
    next.revision = m_doc.revision + 1;

    // Merge into existing anchor with same kid + key, or append new anchor.
    bool merged = false;
    for (TrustAnchor& existing : next.anchors) {
        if (existing.kid == kidVec) {
            if (existing.public_key != pubKey) {
                const QString msg = QStringLiteral("Anchor kid already exists with a different key");
                if (errorOut) *errorOut = msg;
                emit changeFailed(kid, msg);
                return false;
            }
            for (const QString& p : packages) {
                const std::string ps = p.toStdString();
                if (std::find(existing.packages.begin(), existing.packages.end(), ps) ==
                    existing.packages.end()) {
                    existing.packages.push_back(ps);
                }
            }
            std::sort(existing.packages.begin(), existing.packages.end());
            merged = true;
            break;
        }
    }

    if (!merged) {
        TrustAnchor anchor;
        anchor.kid = std::move(kidVec);
        anchor.public_key = pubKey;
        for (const QString& p : packages) {
            if (!p.isEmpty()) anchor.packages.push_back(p.toStdString());
        }
        std::sort(anchor.packages.begin(), anchor.packages.end());
        anchor.packages.erase(std::unique(anchor.packages.begin(), anchor.packages.end()),
                              anchor.packages.end());
        anchor.display_name = displayName.toStdString();
        anchor.url = url.toStdString();
        next.anchors.push_back(std::move(anchor));
    }

    QString saveErr;
    if (!saveDocument(next, /*tryLiveReload=*/true, &saveErr)) {
        if (errorOut) *errorOut = saveErr;
        emit changeFailed(kid, saveErr);
        return false;
    }
    return true;
}

bool PublisherKeyring::removePublisher(const QString& kid, QString* errorOut) {
    if (m_removing.contains(kid)) return false;
    m_removing.insert(kid);
    emit changed();

    TrustDocument next = m_doc;
    next.format = std::string(kTrustFormatV2);
    next.signing_profile = std::string(kSigningProfileSlhDsa192s);
    next.revision = m_doc.revision + 1;

    const auto oldSize = next.anchors.size();
    next.anchors.erase(
        std::remove_if(next.anchors.begin(), next.anchors.end(),
                       [&](const TrustAnchor& a) {
                           return QString::fromStdString(formatKid(a.kid)) == kid;
                       }),
        next.anchors.end());

    m_removing.remove(kid);
    if (next.anchors.size() == oldSize) {
        const QString msg = QStringLiteral("Publisher anchor not found: %1").arg(kid);
        if (errorOut) *errorOut = msg;
        emit changeFailed(kid, msg);
        emit changed();
        return false;
    }

    QString saveErr;
    // Trust withdrawals cannot reload online ([I179]); persist + require daemon restart.
    if (!saveDocument(next, /*tryLiveReload=*/false, &saveErr)) {
        if (errorOut) *errorOut = saveErr;
        emit changeFailed(kid, saveErr);
        emit changed();
        return false;
    }
    return true;
}

}  // namespace logos::trust

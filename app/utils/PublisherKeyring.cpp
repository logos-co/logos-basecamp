#include "PublisherKeyring.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>

#include <algorithm>

namespace logos::trust {

std::optional<TrustDocument> withPublisher(const TrustDocument& now, const QString& kid, const QString& publicKeyHex,
                                           const QStringList& packages, QString* errorOut) {
    const auto refused = [errorOut](const QString& why) {
        if (errorOut) *errorOut = why;
        return std::nullopt;
    };
    const auto pubKey = decodePublicKey(publicKeyHex);
    if (!isValidPublicKey(pubKey)) return refused(QStringLiteral("Invalid 48-byte SLH-DSA-SHA2-192s public key"));
    const QByteArray kidBytes = kid.toUtf8();
    const std::vector<std::uint8_t> kidVec(kidBytes.begin(), kidBytes.end());
    if (!isValidKid(kidVec)) return refused(QStringLiteral("Invalid key identifier (kid)"));

    TrustDocument next = now;
    next.format = std::string(kTrustFormatV2);
    next.signing_profile = std::string(kSigningProfileSlhDsa192s);
    auto anchor = std::find_if(next.anchors.begin(), next.anchors.end(), [&](const TrustAnchor& a) { return a.kid == kidVec; });
    if (anchor != next.anchors.end() && anchor->public_key != pubKey)
        return refused(QStringLiteral("Anchor kid already exists with a different key"));
    if (anchor == next.anchors.end()) {
        TrustAnchor added;
        added.kid = kidVec;
        added.public_key = pubKey;
        anchor = next.anchors.insert(next.anchors.end(), std::move(added));
    }
    const std::size_t before = anchor->packages.size();
    for (const QString& p : packages)
        if (!p.isEmpty()) anchor->packages.push_back(p.toStdString());
    std::sort(anchor->packages.begin(), anchor->packages.end());
    anchor->packages.erase(std::unique(anchor->packages.begin(), anchor->packages.end()), anchor->packages.end());
    if (before != 0 && anchor->packages.size() == before) return now;
    next.revision = now.revision + 1;
    return next;
}

QString keyNamed(const TrustDocument& now, const QString& kid) {
    const QByteArray bytes = kid.toUtf8();
    const std::vector<std::uint8_t> name(bytes.begin(), bytes.end());
    for (const TrustAnchor& a : now.anchors)
        if (a.kid == name) return encodePublicKeyHex(a.public_key);
    return {};
}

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

bool PublisherKeyring::saveDocument(const TrustDocument& nextDoc, QString* errorOut) {
    std::string err;
    if (!validateTrustDocument(nextDoc, &err)) {
        if (errorOut) *errorOut = QString::fromStdString(err);
        return false;
    }
    if (m_readable && m_doc.revision > 0) {
        const ContinuityCheck cc = checkTrustContinuity(m_doc, nextDoc, /*require_additive_only=*/true);
        if (!cc.ok) {
            if (errorOut) *errorOut = QString::fromStdString(cc.error);
            return false;
        }
    }

    // The shell never writes the node's trust file itself: an addition goes to the running
    // logosd as `reload-package-trust`, which checks it, persists trust.cbor and its mark, and
    // applies it (O-BC1, owner-only and additive only). With no running node there is nothing to
    // do here; the operator uses `logosctl trust` offline ([IMPL]).
    if (!m_liveReload) {
        if (errorOut) *errorOut = tr("No node to send the trust change to.");
        return false;
    }
    const std::vector<std::uint8_t> encoded = encodeTrustCbor(nextDoc);
    QString reloadErr;
    const LiveReloadStatus status = m_liveReload(encoded, &reloadErr);
    if (status == LiveReloadStatus::Rejected) {
        if (errorOut) *errorOut = reloadErr.isEmpty() ? tr("The node refused the trust change.") : reloadErr;
        return false;
    }
    if (status == LiveReloadStatus::DaemonUnavailable) {
        if (errorOut) {
            *errorOut = tr("The node is not running, so the publisher was not added. Start the node and "
                           "try again, or add it offline with `logosctl trust anchor add`.");
        }
        return false;
    }
    // AppliedOnline: logosd persisted trust.cbor and trust-mark.cbor and applied them.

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
    QString why;
    auto next = withPublisher(m_doc, kid, publicKeyHex, packages, &why);
    if (!next) {
        if (errorOut) *errorOut = why;
        emit changeFailed(kid, why);
        return false;
    }
    // The person asked for a change: the node says what it makes of one that changes nothing.
    next->revision = m_doc.revision + 1;
    if (next->anchors.size() > m_doc.anchors.size()) {
        next->anchors.back().display_name = displayName.toStdString();
        next->anchors.back().url = url.toStdString();
    }

    QString saveErr;
    if (!saveDocument(*next, &saveErr)) {
        if (errorOut) *errorOut = saveErr;
        emit changeFailed(kid, saveErr);
        return false;
    }
    return true;
}

bool PublisherKeyring::removePublisher(const QString& kid, QString* errorOut) {
    // Removing an anchor withdraws trust, which never applies to a running node ([I179]); the
    // shell does not write the trust file to stage it. The operator removes it offline.
    const QString msg =
        tr("Removing a publisher is done on the node while it is stopped: run `logosctl "
           "--session-dir %1 trust anchor remove --kid %2`, then start the node again.")
            .arg(m_trustPath.isEmpty() ? QStringLiteral("<session>") : QFileInfo(m_trustPath).absolutePath(),
                 kid);
    if (errorOut) *errorOut = msg;
    emit changeFailed(kid, msg);
    return false;
}

}  // namespace logos::trust

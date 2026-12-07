#pragma once

#include "InstallTrust.h"

#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>

namespace logos::trust {

enum class LiveReloadStatus {
    AppliedOnline,      // logosd atomically persisted trust.cbor + trust-mark.cbor online
    DaemonUnavailable,  // offline or daemon unreachable -> persist locally + flag restartRequired
    Rejected,           // daemon rejected invalid trust input -> fail without writing or flagging restart
};

// Trusted publishers backed by canonical `logos-core-nim.trust.v2` (`trust.cbor`)
// with SLH-DSA-SHA2-192s 48-byte public keys + `kid`s and monotonic revision
// continuity ([BC-C7], [I179]).
//
// Additive anchor additions can reload online via `logosctl reload-package-trust`
// ([O-BC1]); removals/withdrawals persist `trust.cbor` and flag `restartRequired`.
class PublisherKeyring : public QObject {
    Q_OBJECT
public:
    using ReloadCallback = std::function<LiveReloadStatus(const std::vector<std::uint8_t>& trustCbor,
                                                          QString* errorOut)>;

    explicit PublisherKeyring(QObject* parent = nullptr, LogosKeys logos = defaultLogosKeys());

    void setTrustFilePath(const QString& trustCborPath);
    QString trustFilePath() const { return m_trustPath; }

    // Optional live reload hook calling `DaemonCtlClient::reloadPackageTrust` ([O-BC1]).
    void setLiveReloadCallback(ReloadCallback cb) { m_liveReload = std::move(cb); }

    bool readable() const { return m_readable; }
    bool restartRequired() const { return m_restartRequired; }
    const TrustDocument& document() const { return m_doc; }

    // QML rows: `{ name (kid), kid, publicKey, fingerprint, displayName, url,
    //              packages, builtIn, busy }`.
    QVariantList publishers() const;

    void refresh();

    // Adds a trusted SLH-DSA-SHA2-192s publisher anchor (strictly monotonic revision).
    // Performs additive live reload when a callback is configured ([BC-C7]).
    bool addPublisher(const QString& kid,
                      const QString& publicKeyHex,
                      const QStringList& packages,
                      const QString& displayName = {},
                      const QString& url = {},
                      QString* errorOut = nullptr);

    // Removes an anchor by `kid` (persists revision+1 to `trust.cbor` and sets
    // `restartRequired = true` because trust withdrawals require logosd restart per [I179]).
    bool removePublisher(const QString& kid, QString* errorOut = nullptr);

signals:
    void changed();
    void changeFailed(const QString& keyName, const QString& message);
    void restartRequiredChanged();

private:
    bool saveDocument(const TrustDocument& nextDoc, bool tryLiveReload, QString* errorOut);
    bool isLogosKey(std::span<const std::uint8_t> pubKey) const;

    const LogosKeys m_logos;
    QString m_trustPath;
    ReloadCallback m_liveReload;
    TrustDocument m_doc;
    bool m_readable = false;
    bool m_restartRequired = false;
    QSet<QString> m_removing;
};

}  // namespace logos::trust

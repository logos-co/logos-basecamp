#pragma once

#include "InstallTrust.h"

#include <QObject>
#include <QSet>
#include <QString>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <optional>

namespace logos::trust {

enum class LiveReloadStatus {
    AppliedOnline,      // logosd atomically persisted trust.cbor + trust-mark.cbor online
    DaemonUnavailable,  // no node is running: the change fails; nothing is written
    Rejected,           // the node refused the change: it fails; nothing is written
};

// `now` with `packages` accepted from this publisher too, and the next revision: the same document when it accepts all of them
// already. Nullopt, with `errorOut` set, where the key or its name does not fit, or the name belongs to another key.
std::optional<TrustDocument> withPublisher(const TrustDocument& now, const QString& kid, const QString& publicKeyHex,
                                           const QStringList& packages, QString* errorOut = nullptr);
// The key that `now` accepts under this name, in hex; empty: none.
QString keyNamed(const TrustDocument& now, const QString& kid);

// Trusted publishers backed by canonical `logos-core-nim.trust.v2` (`trust.cbor`)
// with SLH-DSA-SHA2-192s 48-byte public keys + `kid`s and monotonic revision
// continuity ([BC-C7], [I179]).
//
// The shell reads the node's `trust.cbor` but never writes it. An addition goes to the running
// node as `logosctl reload-package-trust` (O-BC1: owner-only, additive only), which persists and
// applies it; a removal is a withdrawal, done by the operator offline with `logosctl trust`.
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
    const TrustDocument& document() const { return m_doc; }

    // QML rows: `{ name (kid), kid, publicKey, fingerprint, displayName, url,
    //              packages, builtIn, busy }`.
    QVariantList publishers() const;

    void refresh();

    // Adds a trusted SLH-DSA-SHA2-192s publisher anchor (strictly monotonic revision) through the
    // running node's additive reload. Fails, writing nothing, when no node runs or it refuses.
    bool addPublisher(const QString& kid,
                      const QString& publicKeyHex,
                      const QStringList& packages,
                      const QString& displayName = {},
                      const QString& url = {},
                      QString* errorOut = nullptr);

    // Always refuses, with the `logosctl trust anchor remove` command to run instead: a withdrawal
    // applies only offline ([I179]), and the shell does not write the node's trust file.
    bool removePublisher(const QString& kid, QString* errorOut = nullptr);

signals:
    void changed();
    void changeFailed(const QString& keyName, const QString& message);

private:
    bool saveDocument(const TrustDocument& nextDoc, QString* errorOut);
    bool isLogosKey(std::span<const std::uint8_t> pubKey) const;

    const LogosKeys m_logos;
    QString m_trustPath;
    ReloadCallback m_liveReload;
    TrustDocument m_doc;
    bool m_readable = false;
    QSet<QString> m_removing;
};

}  // namespace logos::trust

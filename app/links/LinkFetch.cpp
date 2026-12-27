#include "LinkFetch.h"

#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QObject>
#include <QPointer>
#include <QSslConfiguration>
#include <QTimer>

#include <memory>

namespace LinkFetch {

Abort get(QNetworkAccessManager* network, const QUrl& url, qint64 maxBytes, int timeoutMs, Done done)
{
    if (!network || url.scheme() != QStringLiteral("https")) {
        done(false, {}, QStringLiteral("not_https"), {});
        return [] {};
    }
    QNetworkRequest request(url);
    // Never from https to http, and not round in circles.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LogosBasecamp"));
    // The bound counts the bytes as they arrive, and Qt would unpack a packed
    // body after that, to many times its size. Asked for by name, it asks for
    // none and unpacks none.
    request.setRawHeader("Accept-Encoding", "identity");
#ifdef ENABLE_QML_INSPECTOR
    // Developer builds only (the ones with the QML inspector; no release has
    // it): a test CA, so a headless run can serve a repository over https on
    // 127.0.0.1. Qt reads no SSL_CERT_FILE of its own.
    const QString extraCa = qEnvironmentVariable("LOGOS_DEV_LINK_EXTRA_CA");
    if (!extraCa.isEmpty()) {
        QSslConfiguration ssl = QSslConfiguration::defaultConfiguration();
        ssl.addCaCertificates(extraCa);
        request.setSslConfiguration(ssl);
    }
#endif

    QPointer<QNetworkReply> reply = network->get(request);
    // Set once: the first answer, or the caller's abort, ends it.
    auto over = std::make_shared<bool>(false);
    auto answer = [over, done](bool ok, const QByteArray& body, const QString& reason, const QString& detail) {
        if (*over) return;
        *over = true;
        done(ok, body, reason, detail);
    };
    const auto stop = [reply, answer](const QString& reason) {
        answer(false, {}, reason, {});
        if (reply) reply->abort();
    };

    // A total deadline: a transfer timeout restarts with every byte, so a
    // server sending one byte every few seconds would keep it going for hours.
    auto* deadline = new QTimer(reply);
    deadline->setSingleShot(true);
    QObject::connect(deadline, &QTimer::timeout, reply, [stop] { stop(QStringLiteral("timeout")); });
    deadline->start(timeoutMs);

    // A body over the bound is refused as it arrives, not after it is in memory.
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply,
                     [maxBytes, stop](qint64 received, qint64 total) {
        if (received > maxBytes || total > maxBytes) stop(QStringLiteral("too_large"));
    });
    QObject::connect(reply, &QNetworkReply::finished, reply, [reply, maxBytes, answer]() {
        reply->deleteLater();
        const QNetworkReply::NetworkError error = reply->error();
        if (error == QNetworkReply::OperationCanceledError) return;   // answered by whoever aborted it
        if (error == QNetworkReply::InsecureRedirectError || error == QNetworkReply::TooManyRedirectsError) {
            answer(false, {}, QStringLiteral("redirect"), {});
            return;
        }
        if (error != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            if (status > 0) answer(false, {}, QStringLiteral("http"), QString::number(status));
            else answer(false, {}, QStringLiteral("network"), reply->errorString().left(kMaxDetailChars));
            return;
        }
        if (reply->url().scheme() != QStringLiteral("https")) {
            answer(false, {}, QStringLiteral("not_https"), {});
            return;
        }
        const QByteArray body = reply->readAll();
        if (body.size() > maxBytes) {
            answer(false, {}, QStringLiteral("too_large"), {});
            return;
        }
        answer(true, body, {}, {});
    });

    return [over, reply] {
        *over = true;
        if (reply) reply->abort();
    };
}

} // namespace LinkFetch

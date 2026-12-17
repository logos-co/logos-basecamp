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

void get(QNetworkAccessManager* network, const QUrl& url, qint64 maxBytes, int timeoutMs, Done done)
{
    if (!network || url.scheme() != QStringLiteral("https")) {
        done(false, {}, QObject::tr("only https addresses are read"));
        return;
    }
    QNetworkRequest request(url);
    // Never from https to http, and not round in circles.
    request.setAttribute(QNetworkRequest::RedirectPolicyAttribute,
                         QNetworkRequest::NoLessSafeRedirectPolicy);
    request.setMaximumRedirectsAllowed(5);
    request.setTransferTimeout(timeoutMs);
    request.setHeader(QNetworkRequest::UserAgentHeader, QStringLiteral("LogosBasecamp"));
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

    QNetworkReply* reply = network->get(request);
    auto answered = std::make_shared<bool>(false);
    auto answer = [answered, done](bool ok, const QByteArray& body, const QString& error) {
        if (*answered) return;
        *answered = true;
        done(ok, body, error);
    };

    // A body over the bound is refused as it arrives, not after it is in memory.
    QObject::connect(reply, &QNetworkReply::downloadProgress, reply,
                     [reply, maxBytes, answer](qint64 received, qint64 total) {
        if (received > maxBytes || total > maxBytes) {
            answer(false, {}, QObject::tr("it is larger than %1 KiB").arg(maxBytes / 1024));
            reply->abort();
        }
    });
    QObject::connect(reply, &QNetworkReply::finished, reply, [reply, maxBytes, answer]() {
        reply->deleteLater();
        if (reply->error() == QNetworkReply::OperationCanceledError) {
            answer(false, {}, QObject::tr("it timed out"));
            return;
        }
        if (reply->error() != QNetworkReply::NoError) {
            const int status = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
            answer(false, {}, status > 0 ? QObject::tr("it answered HTTP %1").arg(status)
                                         : reply->errorString());
            return;
        }
        if (reply->url().scheme() != QStringLiteral("https")) {
            answer(false, {}, QObject::tr("it redirected away from https"));
            return;
        }
        const QByteArray body = reply->readAll();
        if (body.size() > maxBytes) {
            answer(false, {}, QObject::tr("it is larger than %1 KiB").arg(maxBytes / 1024));
            return;
        }
        answer(true, body, {});
    });
}

} // namespace LinkFetch

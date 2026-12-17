#pragma once

#include <functional>

#include <QByteArray>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;

// The network read LinkInstallFlow::Host::fetch is in the app: one GET, https
// only (redirects too), at most `maxBytes`, `timeoutMs` in all. The answer's
// `error` is for a person: "timed out", "HTTP 404", the TLS reason.
namespace LinkFetch {

using Done = std::function<void(bool ok, const QByteArray& body, const QString& error)>;

void get(QNetworkAccessManager* network, const QUrl& url, qint64 maxBytes, int timeoutMs, Done done);

} // namespace LinkFetch

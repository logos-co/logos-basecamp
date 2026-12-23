#pragma once

#include <functional>

#include <QByteArray>
#include <QString>
#include <QUrl>

class QNetworkAccessManager;

// The network read LinkInstallFlow::Host::fetch is in the app: one GET, https
// only (redirects too), at most `maxBytes`, `timeoutMs` in all, however
// slowly the bytes come. The answer says what happened as a code, for the
// dialog to put in words (G11):
//   "not_https"  the address, or a redirect, isn't https
//   "too_large"  more than `maxBytes`
//   "timeout"    not done within `timeoutMs`
//   "http"       an HTTP error; `detail` is the status
//   "redirect"   too many redirects, or one that would leave https
//   "network"    anything else; `detail` is Qt's error text, cut short
namespace LinkFetch {

using Done = std::function<void(bool ok, const QByteArray& body, const QString& reason, const QString& detail)>;
// Stops the read; `done` is then never called. Safe to call after it answered.
using Abort = std::function<void()>;

// How much of Qt's error text `detail` carries.
constexpr int kMaxDetailChars = 200;

Abort get(QNetworkAccessManager* network, const QUrl& url, qint64 maxBytes, int timeoutMs, Done done);

} // namespace LinkFetch

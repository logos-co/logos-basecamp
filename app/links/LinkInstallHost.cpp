#include "LinkInstallHost.h"

#include <QNetworkAccessManager>
#include <QTimer>

#include <memory>

LinkInstallHost::LinkInstallHost(Needs needs, QObject* parent)
    : LinkInstallHost(std::move(needs), Timing{}, parent)
{
}

LinkInstallHost::LinkInstallHost(Needs needs, Timing timing, QObject* parent)
    : QObject(parent)
    , m_needs(std::move(needs))
    , m_timing(timing)
{
    if (!m_needs.fetch) {
        m_network = new QNetworkAccessManager(this);
        m_needs.fetch = [this](const QUrl& url, qint64 maxBytes, LinkFetch::Done done) {
            return LinkFetch::get(m_network, url, maxBytes, m_timing.fetchMs, std::move(done));
        };
    }
}

LinkInstallFlow::Host LinkInstallHost::host()
{
    LinkInstallFlow::Host h;
    h.fetch = m_needs.fetch;
    h.whenReady = m_needs.whenCatalogLoaded;
    h.repositories = m_needs.repositories;
    h.installedVersion = m_needs.installedVersion;
    h.installedIcon = m_needs.installedIcon;
    h.judge = m_needs.judge;
    h.addRepository = [this](const QString& url, LinkInstallFlow::Host::ChangeDone done) {
        change(QStringLiteral("add"), url, m_needs.addRepository, std::move(done));
    };
    h.enableRepository = [this](const QString& url, LinkInstallFlow::Host::ChangeDone done) {
        change(QStringLiteral("setEnabled"), url, m_needs.enableRepository, std::move(done));
    };
    h.awaitCatalog = [this](const QString& url, const QStringList& names,
                            std::function<void(const QStringList&)> done) {
        awaitCatalog(url, names, std::move(done));
    };
    h.approve = m_needs.approve;
    h.revoke = m_needs.revoke;
    h.handOff = [this](const QString& url, const QStringList& names,
                       std::function<void(bool, const QString&, const QVariantList&)> done) {
        handOff(url, names, std::move(done));
    };
    h.showApps = m_needs.showApps;
    h.openApp = m_needs.openApp;
    return h;
}

void LinkInstallHost::change(const QString& operation, const QString& url,
                             const std::function<void(const QString&)>& ask,
                             LinkInstallFlow::Host::ChangeDone done)
{
    const quint64 id = ++m_nextChange;
    m_changes.append({id, operation, LinkInstallFlow::normalizedRepositoryUrl(url), std::move(done)});
    QTimer::singleShot(m_timing.repositoryChangeMs, this,
                       [this, id] { finishChange(id, false, QStringLiteral("timeout"), {}); });
    ask(url);
}

void LinkInstallHost::repositoryOperationCompleted(const QString& operation, const QString& url, bool ok,
                                                   const QString& error)
{
    const QString normalized = LinkInstallFlow::normalizedRepositoryUrl(url);
    for (const Change& c : std::as_const(m_changes))
        if (c.operation == operation && c.url == normalized) {
            finishChange(c.id, ok, ok ? QString() : QStringLiteral("failed"), error);
            return;
        }
}

void LinkInstallHost::finishChange(quint64 id, bool ok, const QString& reason, const QString& detail)
{
    for (int i = 0; i < m_changes.size(); ++i) {
        if (m_changes.at(i).id != id) continue;
        const Change c = m_changes.takeAt(i);   // answered once: the deadline or the module, whichever is first
        c.done(ok, reason, detail);
        return;
    }
}

void LinkInstallHost::awaitCatalog(const QString& url, const QStringList& names,
                                   std::function<void(const QStringList&)> done)
{
    // Basecamp's own catalog, polled: it is rebuilt on the downloader's
    // catalogChanged after the add, and asked again once if that is slow.
    auto polls = std::make_shared<int>(0);
    auto* timer = new QTimer(this);
    timer->setInterval(m_timing.catalogPollMs);
    connect(timer, &QTimer::timeout, this, [this, timer, polls, url, names, done]() {
        QStringList listed;
        for (const QString& n : names)
            if (m_needs.catalogLists(url, n)) listed.append(n);
        ++*polls;
        if (*polls == m_timing.catalogRefreshAt && listed.size() < names.size()) m_needs.refreshCatalogs();
        if (listed.size() == names.size() || *polls >= m_timing.catalogPolls) {
            timer->stop();
            timer->deleteLater();
            done(listed);
        }
    });
    timer->start();
}

void LinkInstallHost::handOff(const QString& url, const QStringList& names,
                              std::function<void(bool, const QString&, const QVariantList&)> done)
{
    if (!m_needs.request) {
        done(false, QStringLiteral("unavailable"), {});
        return;
    }
    // A list, not a QStringList: the payload rules take only the former.
    QVariantList list;
    for (const QString& n : names) list.append(n);
    // Basecamp's own request: the person confirmed in Basecamp's dialog. App
    // Manager takes a batch from no one else, and answers when it is over,
    // with {results}; a refusal at once, without.
    m_needs.request(QString::fromLatin1(kBatchIntent),
                    {{QStringLiteral("repositoryUrl"), url}, {QStringLiteral("names"), list}},
                    [done](const QVariantMap& envelope) {
        const bool ok = envelope.value(QStringLiteral("ok")).toBool();
        done(ok, ok ? QString() : envelope.value(QStringLiteral("error")).toString(),
             envelope.value(QStringLiteral("data")).toMap().value(QStringLiteral("results")).toList());
    });
}

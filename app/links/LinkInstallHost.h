#pragma once

#include "LinkFetch.h"
#include "LinkInstallFlow.h"
#include "ModuleCallFailure.h"

#include <functional>

#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

class QNetworkAccessManager;

// ── LinkInstallHost ─────────────────────────────────────────────────────────
//
// LinkInstallFlow's Host in the app: what a link's install may ask of
// Basecamp, built on calls Basecamp already has (Needs), with the waits in
// between: a repository change answered by its repositoryOperationCompleted
// (or a deadline), Basecamp's catalog polled until it lists the apps (asked
// to refresh once if that is slow), and the hand-off to App Manager. The
// waits are here, not in MainUIBackend, so a test drives them with fakes.
class LinkInstallHost : public QObject {
    Q_OBJECT
public:
    struct Needs {
        // The network read; unset, LinkFetch on this object's own manager.
        std::function<LinkFetch::Abort(const QUrl& url, qint64 maxBytes, LinkFetch::Done done)> fetch;
        std::function<void(std::function<void()> then)> whenCatalogLoaded;
        std::function<QVariantList()> repositories;
        std::function<QString(const QString& name)> installedVersion;
        std::function<QString(const QString& name)> installedIcon;
        std::function<void(const QVariantMap& plans, std::function<void(const QVariantMap&)> done)> judge;
        // Asks for the change; repositoryOperationCompleted() answers it
        // ("add" or "setEnabled", the URL as the module gives it).
        std::function<void(const QString& url)> addRepository;
        std::function<void(const QString& url)> enableRepository;
        std::function<bool(const QString& url, const QString& name)> catalogLists;
        std::function<void()> refreshCatalogs;
        std::function<void(const QString& url, const QVariantMap& shownByApp)> approve;
        std::function<void(const QString& url)> revoke;
        // Basecamp's own intent request (not a link's); `done` gets the
        // envelope {ok, error, data}. Unset while intents_module isn't up.
        std::function<void(const QString& intent, const QVariantMap& params,
                           std::function<void(const QVariantMap& envelope)> done)>
            request;
        std::function<void()> showApps;
        std::function<void(const QString& name)> openApp;
    };
    struct Timing {
        int fetchMs = 20 * 1000;              // each read, in all
        // An add or turn-on, answered. PackageCoordinator answers it itself,
        // at kRepositoryChangeMs at the latest: this is only for one whose
        // module never started, and never the first to give up.
        int repositoryChangeMs = kRepositoryChangeMs + 30 * 1000;
        int catalogPollMs = 500;
        int catalogRefreshAt = 20;            // polls before asking for a refresh, once
        int catalogPolls = 120;               // polls before answering with what is listed
    };
    // The intent App Manager installs a link's batch under.
    static constexpr const char* kBatchIntent = "apps.install_batch";

    explicit LinkInstallHost(Needs needs, QObject* parent = nullptr);
    LinkInstallHost(Needs needs, Timing timing, QObject* parent = nullptr);

    LinkInstallFlow::Host host();

public slots:
    // PackageCoordinator::repositoryOperationCompleted.
    void repositoryOperationCompleted(const QString& operation, const QString& url, bool ok,
                                      const QString& error);

private:
    struct Change {
        quint64 id = 0;
        QString operation;
        QString url;   // normalised
        LinkInstallFlow::Host::ChangeDone done;
    };
    void change(const QString& operation, const QString& url, const std::function<void(const QString&)>& ask,
                LinkInstallFlow::Host::ChangeDone done);
    void finishChange(quint64 id, bool ok, const QString& reason, const QString& detail);
    void awaitCatalog(const QString& url, const QStringList& names, std::function<void(const QStringList&)> done);
    void handOff(const QString& url, const QStringList& names,
                 std::function<void(bool, const QString&, const QVariantList&)> done);

    Needs m_needs;
    Timing m_timing;
    QNetworkAccessManager* m_network = nullptr;
    QList<Change> m_changes;
    quint64 m_nextChange = 0;
};

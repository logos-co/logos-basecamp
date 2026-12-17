#pragma once

#include <functional>

#include <QByteArray>
#include <QHash>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QUrl>
#include <QVariantList>
#include <QVariantMap>

// ── LinkInstallFlow ──────────────────────────────────────────────────────────
//
// "Add this repository and install these apps", from a `basecamp://` link
// (LinkUrl's AddAndInstall), logos-basecamp#626.
//
// A LINK MAY SUGGEST, NEVER DECIDE. Everything it carries came from a web page
// with no identity Basecamp can vouch for. This class reads the repository the
// link names (a read, nothing more), has Basecamp's own trust check judge what
// it lists (Host::judge), shows all that through `state`, and does exactly what
// the person's click picked from what it showed: never a name it did not list
// as installable, never from another repository, never more than kMaxLinkApps.
// Unknown, unreachable, unjudged and malformed all stop before anything is
// added (G2).
//
// The flow lives here, not in QML: the dialog stays up through the installs
// and their results, but the person may hide it and the installs go on, so
// the work is not the view's. Every module call it needs comes in through
// Host, so the whole of it is tested without modules.
class LinkInstallFlow : public QObject {
    Q_OBJECT
public:
    // What the flow asks of Basecamp. Every member must be set.
    struct Host {
        // GET `url`, at most `maxBytes`; done(ok, body, error). https only is
        // the caller's to check (it is, before every call).
        std::function<void(const QUrl& url, qint64 maxBytes,
                           std::function<void(bool ok, const QByteArray& body, const QString& error)>)>
            fetch;
        // Runs `then` once the repositories and what is installed are known.
        std::function<void(std::function<void()> then)> whenReady;
        // The added repositories: [{url, enabled, name, displayName}].
        std::function<QVariantList()> repositories;
        // The installed version of a package, "" when it isn't installed.
        std::function<QString(const QString& name)> installedVersion;
        // The icon of the installed copy of an app (a local URL), "" when it
        // has none. Asked only for installed apps: a row never shows an icon
        // the link's repository supplies (G1).
        std::function<QString(const QString& name)> installedIcon;
        // Basecamp's own trust check (the install dialog's), for each app as
        // it would be installed: `plans` is {app: [{name, version, rootHash,
        // repositoryUrl, versions}]}, the app first, then what it would
        // download, each with the index's entries for it. Answers with
        // {app: summary} (logos::trust::summary(): byName, blocked, packages).
        std::function<void(const QVariantMap& plans, std::function<void(const QVariantMap& byApp)>)> judge;

        // After the click, in this order.
        std::function<void(const QString& url, std::function<void(bool ok, const QString& error)>)>
            addRepository;
        std::function<void(const QString& url, std::function<void(bool ok, const QString& error)>)>
            enableRepository;
        // Waits for Basecamp's own catalog to list `names` from `url`, then
        // answers with those it lists (a deadline answers with what it has).
        std::function<void(const QString& url, const QStringList& names,
                           std::function<void(const QStringList& listed)>)>
            awaitCatalog;
        // The click's consent for these, from this repository, for one batch.
        std::function<void(const QString& url, const QStringList& names)> approve;
        // App Manager's apps.install {name, repositoryUrl, names}. It answers
        // when the batch is over, with one result per name: {name, outcome,
        // error}; outcome "installed", "failed", "cancelled", "not_listed",
        // "unavailable" or "installed_already". A refusal answers at once,
        // without results.
        std::function<void(const QString& url, const QStringList& names,
                           std::function<void(bool ok, const QString& error, const QVariantList& results)>)>
            handOff;
        // Applications to the front.
        std::function<void()> showApps;
        // Opens an installed app in a tab.
        std::function<void(const QString& name)> openApp;
    };

    // Bounds on what is read; see the spec's validation table.
    static constexpr qint64 kMaxDescriptorBytes = 64 * 1024;
    static constexpr qint64 kMaxIndexBytes = 8 * 1024 * 1024;

    explicit LinkInstallFlow(Host host, QObject* parent = nullptr);

    // A link's request. While nothing has started (loading, the confirm
    // screen, a problem screen, the results), it replaces the open one as
    // Cancel would. While an add or install runs it is never swapped in (G2):
    // the open dialog says why it didn't open (state's `anotherLink`, still
    // true on the results), and that counts as answered (true). False, and
    // nothing changes, when it can't be shown anywhere (the dialog is hidden,
    // or the address is refused): refusal() says why, for a notice.
    bool start(const QString& repositoryUrl, const QStringList& apps);
    // Why the last start() returned false, in plain words.
    QString refusal() const { return m_refusal; }

    // What the dialog shows:
    //   phase       "idle", "loading", "ready", "unreachable" or "invalid"
    //               (with `message`), "working", "results"
    //   single      the link named one app
    //   repository  {url, host, name, displayName, description, homepage,
    //               added, enabled, sameNameAs, trust, appCount}; `trust` is
    //               the verdict most of its apps share, {} while judged
    //   apps        [{name, displayName, version, size, downloadSize,
    //               description, homepage, releasedAt, platforms, status,
    //               checked, trust, ownTrust, blockedBy, packages}]; status
    //               "available", "installed", "no_build", "not_found",
    //               "not_app" or "blocked"; `trust` {pending: true} until
    //               judged; `ownTrust` when it differs from the repository's;
    //               `notice` {needsPrompt, blocked, packages, publishers}, the
    //               install dialog's warning for it, once judged;
    //               `packages` [{name, version, size, state, trust}] with state
    //               "install", "have" or "outside"
    //   judging     some app's trust is still being checked
    //   progress    in working and results: {step ("adding", "listing",
    //               "installing", ""), hidden, repositoryOnly, added,
    //               repositoryError, items: [{name, displayName, version,
    //               state, reason, error, fraction, received, total,
    //               iconSource}]}; state "waiting", "installing",
    //               "installed", "failed" or "skipped"; `iconSource` is the
    //               installed copy's icon
    QVariantMap state() const { return m_state; }

    // The person's click, with the names checked. False when refused (G3): a
    // name the dialog did not offer as available, one whose trust is not
    // judged, more than kMaxLinkApps, not `ready`, or nothing to do. Nothing
    // happens then.
    bool confirm(const QStringList& names);
    // Escape or Cancel: before the click nothing changes; while working it
    // hides the dialog; on the results it closes them.
    void cancel();
    // `unreachable` only: read the repository again.
    void retry();
    // While working: the dialog goes, the installs go on, and a notice says
    // how they ended.
    void hide();
    // Opens `name`, only an app this dialog shows as installed, and the
    // dialog goes: it closes, or while others still install it hides.
    bool openApp(const QString& name);
    // Applications to the front; the results close.
    void showApplications();

    // What Basecamp sees while the installs run: a package's bytes, and that
    // the installed packages (or the apps among them) were read again.
    void packageProgress(const QString& name, qint64 received, qint64 total);
    void installedChanged();

    // Normalised as package_downloader does it, for comparing with the added
    // repositories: lower-case scheme and host, no :443.
    static QString normalizedRepositoryUrl(const QString& url);

signals:
    void stateChanged();
    // The installs ended while the dialog was hidden: for a notification.
    // `ok`: everything chosen installed.
    void notice(const QString& title, const QString& message, bool ok);

private:
    void setPhase(const QString& phase, const QString& message = {});
    void read();
    void readIndex(const QUrl& indexUrl, const QVariantMap& descriptor);
    void build(const QVariantMap& descriptor, const QVariantList& packages);
    void judged(const QVariantMap& byApp);
    void carryOut(const QStringList& names, bool add, bool enable);
    void handOver(const QStringList& names);
    void ended(bool ok, const QString& error, const QVariantList& results);
    void finish();
    // While working: the dialog goes and the installs go on. False when
    // there was nothing to hide.
    bool setHidden();
    void setProgress(const QVariantMap& progress);
    QVariantMap progress() const { return m_state.value(QStringLiteral("progress")).toMap(); }

    Host m_host;
    QVariantMap m_state;
    QString m_url;
    QString m_refusal;
    QStringList m_requested;
    // Bumped on every start/cancel: an answer for an older read is dropped.
    quint64 m_epoch = 0;
    // Each item's packages, by package name, for its download progress:
    // package -> app, and package -> {received, total}.
    QHash<QString, QString> m_packageOwner;
    QHash<QString, QPair<qint64, qint64>> m_bytes;
};

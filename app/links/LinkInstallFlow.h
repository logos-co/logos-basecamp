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
//
// It is also the link dialog's part of Basecamp's API: the shell reads it as
// `backend.linkInstall`, shows `state` and `progress`, and answers with its
// methods.
class LinkInstallFlow : public QObject {
    Q_OBJECT
    Q_PROPERTY(QVariantMap state READ state NOTIFY stateChanged)
    Q_PROPERTY(QVariantMap progress READ progress NOTIFY progressChanged)
public:
    // What the flow asks of Basecamp. Every member must be set.
    struct Host {
        // GET `url`, at most `maxBytes`; done(ok, body, reason, detail), with
        // LinkFetch's reason codes. https only is the caller's to check (it
        // is, before every call). Returns what stops the read: a newer link,
        // or Cancel, aborts it, and `done` is never called then.
        using FetchDone = std::function<void(bool ok, const QByteArray& body, const QString& reason,
                                             const QString& detail)>;
        std::function<std::function<void()>(const QUrl& url, qint64 maxBytes, FetchDone done)> fetch;
        // Runs `then` once the repositories and what is installed are known.
        std::function<void(std::function<void()> then)> whenReady;
        // The added repositories: [{url, enabled, name, displayName}], `url`
        // as it was given when it was added.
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
        // {app: summary} (logos::trust::summary(): byName, blocked, packages,
        // ... and `plan`, what approving it pins). Asked for at most
        // kJudgeChunk apps at a time.
        std::function<void(const QVariantMap& plans, std::function<void(const QVariantMap& byApp)>)> judge;

        // After the click, in this order; `url` is the repository's as it was
        // added, or as the link gives it. done(ok, reason, detail): reason
        // "timeout" (no answer in time) or "failed", detail the module's own
        // words, if any.
        using ChangeDone = std::function<void(bool ok, const QString& reason, const QString& detail)>;
        std::function<void(const QString& url, ChangeDone done)> addRepository;
        std::function<void(const QString& url, ChangeDone done)> enableRepository;
        // Waits for Basecamp's own catalog to list `names` from `url`, then
        // answers with those it lists (a deadline answers with what it has).
        std::function<void(const QString& url, const QStringList& names,
                           std::function<void(const QStringList& listed)>)>
            awaitCatalog;
        // The click's approval of one batch from this repository: for each
        // app, what the dialog showed of it ({app: {plan, trust}}, as `judge`
        // answered). Held until revoke(), which comes when App Manager
        // answers the batch or the hand-off fails.
        std::function<void(const QString& url, const QVariantMap& shownByApp)> approve;
        std::function<void(const QString& url)> revoke;
        // App Manager's apps.install_batch {repositoryUrl, names}. It answers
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
    // Bounds on what a repository's index makes Basecamp do: the apps listed
    // (what the link names first), and how many are judged per call, one
    // call after another, so a repository listing thousands costs no more
    // than this many.
    static constexpr int kMaxListedApps = 50;
    static constexpr int kJudgeChunk = 10;

    explicit LinkInstallFlow(Host host, QObject* parent = nullptr);

    // A link's request. A dialog the person may be about to answer (loading
    // or ready) is never repointed under their cursor, and neither is one
    // whose add or install runs (G10): the open dialog says another link
    // wasn't opened (state's `anotherLink`, still true on the results), and
    // that counts as answered (true). The same link again changes nothing.
    // A problem screen or the results are replaced, as Cancel would. False,
    // and nothing changes, when it can't be shown anywhere: refused() says
    // why ("address": a repository address Basecamp can't use; "busy":
    // another link's installs run with the dialog hidden).
    bool start(const QString& repositoryUrl, const QStringList& apps);

    // What the dialog shows. Codes and data only: the dialog has the words.
    //   phase       "idle", "loading", "ready", "unreachable" or "invalid"
    //               (with `reason` and `detail`), "working", "results".
    //               unreachable: LinkFetch's reasons; invalid:
    //               "not_repository", "index_missing", "index_address",
    //               "not_index", "includes" (it merges other catalogues,
    //               which a link doesn't install from yet)
    //   canRetry    unreachable: reading it again may go better (not when the
    //               server answers with something Basecamp won't read)
    //   anotherLink a second link came while this one was open, and wasn't
    //               opened
    //   single      the link named one app
    //   repository  {url, host, name, displayName, description, homepage,
    //               added, enabled, sameNameAs, appCount, unlisted};
    //               `unlisted`: its apps beyond kMaxListedApps, not listed
    //   apps        [{name, displayName, version, rootHash, size,
    //               downloadSize, description, homepage, releasedAt,
    //               platforms, status, checked, trust, blockedBy, problem,
    //               packages, optional}];
    //               status "available", "installed", "no_build", "not_found",
    //               "not_app" or "blocked"; `trust` {pending: true} until
    //               judged; `notice` {needsPrompt, blocked, packages,
    //               publishers}, the install dialog's warning for it, once
    //               judged; `problem`, when Basecamp can't plan it
    //               (linkplan::Plan: "too_large", "too_much", "unreadable"):
    //               blocked, with nothing to judge; `packages` [{name,
    //               version, rootHash, size, state, from, action, trust}],
    //               each app's own release of it, with state "install",
    //               "have", "change" (it replaces the installed `from`:
    //               `action` "upgrade" or "downgrade") or "outside";
    //               `optional` the names of packages it can also use
    //   judging     some app's trust is still being checked
    QVariantMap state() const { return m_state; }
    // In working and results, else {}: {step ("adding", "listing",
    // "installing", ""), hidden, repositoryOnly, added, repositoryError ("",
    // "timeout" or "failed"), repositoryErrorDetail, items: [{name,
    // displayName, version, state, reason, error, fraction, received, total,
    // iconSource}]}; state "waiting", "installing", "installed", "failed" or
    // "skipped"; `iconSource` is the installed copy's icon. Apart from
    // `state`: a download reports here many times a second, and the lists
    // don't go to the dialog again for it.
    QVariantMap progress() const { return m_progress; }

    // The person's click, with the names checked. False when refused (G3): a
    // name the dialog did not offer as available, one whose trust is not
    // judged, more than kMaxLinkApps, not `ready`, or nothing to do. Nothing
    // happens then.
    Q_INVOKABLE bool confirm(const QStringList& names);
    // Escape or Cancel: before the click nothing changes; while working it
    // hides the dialog; on the results it closes them.
    Q_INVOKABLE void cancel();
    // `unreachable` only: read the repository again.
    Q_INVOKABLE void retry();
    // While working: the dialog goes, the installs go on, and a notice says
    // how they ended.
    void hide();
    // Opens `name`, only an app this dialog shows as installed, and the
    // dialog goes: it closes, or while others still install it hides.
    Q_INVOKABLE bool openApp(const QString& name);
    // Applications to the front; the dialog closes, unless it still reads or
    // installs.
    Q_INVOKABLE void showApplications();

    // What Basecamp sees while the installs run: a package's bytes, and that
    // the installed packages (or the apps among them) were read again.
    void packageProgress(const QString& name, qint64 received, qint64 total);
    void installedChanged();

    // Normalised as package_downloader does it, for comparing with the added
    // repositories: lower-case scheme and host, no :443.
    static QString normalizedRepositoryUrl(const QString& url);

signals:
    void stateChanged();
    void progressChanged();
    // The installs ended while the dialog was hidden, for a notice: {ok,
    // repository (its name as shown), enabled (it was added already, and
    // disabled), repositoryOnly, repositoryError, repositoryErrorDetail,
    // chosen, installed, notInstalled ([{name, as shown, and reason, the
    // item's}]), only (the app's name as shown, when one was chosen)}. `ok`:
    // everything chosen installed.
    void ended(const QVariantMap& outcome);
    // A link start() didn't open: "address" or "busy".
    void refused(const QString& reason);

private:
    void setPhase(const QString& phase, const QString& reason = {}, const QString& detail = {});
    void read();
    void readIndex(const QUrl& indexUrl, const QVariantMap& descriptor);
    void build(const QVariantMap& descriptor, const QVariantList& packages);
    // The next kJudgeChunk of m_toJudge, until none is left.
    void judgeNext();
    void judged(const QVariantMap& byApp);
    void carryOut(const QStringList& names, bool add, bool enable);
    void handOver(const QStringList& names);
    void batchEnded(bool ok, const QString& error, const QVariantList& results);
    // `item` is on disk: as what is there.
    void setInstalled(QVariantMap& item) const;
    // Stops a read under way; its answer would be dropped anyway.
    void abortFetch();
    void finish();
    // While working: the dialog goes and the installs go on. False when
    // there was nothing to hide.
    bool setHidden();
    void setProgress(const QVariantMap& progress);
    void setIdle();

    Host m_host;
    QVariantMap m_state;
    QVariantMap m_progress;
    QString m_url;             // the link's, normalised: what is read
    QString m_repositoryUrl;   // what Basecamp has it under: as added, else m_url
    QStringList m_requested;
    std::function<void()> m_abortFetch;
    // Each listed app's plan for Basecamp's check, those not judged yet, and
    // what the check answered: what the dialog shows, and what a click on it
    // approves.
    QVariantMap m_plans;
    QStringList m_toJudge;
    QVariantMap m_shown;
    // Bumped on every start/cancel: an answer for an older read is dropped.
    quint64 m_epoch = 0;
    // Each item's packages, by package name, for its download progress:
    // package -> app, and package -> {received, total}.
    QHash<QString, QString> m_packageOwner;
    QHash<QString, QPair<qint64, qint64>> m_bytes;
};

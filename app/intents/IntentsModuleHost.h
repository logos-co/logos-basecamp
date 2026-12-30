#pragma once

#include "IntentBroker.h"
#include "lcn/PendingCheck.h"

#include <QElapsedTimer>
#include <QHash>
#include <QJsonArray>
#include <QJsonObject>
#include <QList>
#include <QMap>
#include <QObject>
#include <QPointer>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <type_traits>

class QTimer;
class QWidget;
class LinkRequestCoordinator;

// Basecamp as intents_module's presenter: claims the module
// before any app loads, tells it what is installed, pulls its work, opens a
// request at once when what ships with Basecamp asks or the person just
// clicked in the asking app's screen, starts the provider the person picks,
// and provides the shell's own intents.
// The module knows modules; here an app's backend is shown as its app. The
// dialogs stay MainUIBackend's; this only says what to show and passes the
// person's answers back.
class IntentsModuleHost : public QObject {
    Q_OBJECT
public:
    // A call to intents_module, as the host. Nothing waits for it: `reply`
    // gets its JSON answer, or "" when the call failed, once.
    using Reply = std::function<void(const QString& reply)>;
    using Call = std::function<void(const QString& method, const QVariantList& args, Reply reply)>;
    // One of the shell's own intents, delivered: how many handlers took it. 0
    // answers `unavailable`. The answer comes later, through respondShell().
    using ShellProvider = std::function<int(const QString& id, const QString& intent,
                                            const QVariantMap& params, const QString& requester)>;
    // A provider the person chose has to be running before it is delivered to.
    // `done` once it is, or once it could not be started. An app's backend
    // starts with its app, here; this is for any other module.
    using ProviderStarter = std::function<void(const QString& provider, std::function<void()> done)>;
    // The app `module` is the backend of; empty for any other module.
    using AppOfModule = std::function<QString(const QString& module)>;
    // Whether the package `module` comes from shipped with Basecamp.
    using RequesterBundled = std::function<bool(const QString& module)>;
    // The module Basecamp's own request for `intent` goes to, with no chooser,
    // when it is one of those offered; "" for none. The request names it, so
    // intents_module refuses at once (`unavailable`) when it provides nothing.
    using DefaultProvider = std::function<QString(const QString& intent)>;

    explicit IntentsModuleHost(Call call, QObject* parent = nullptr);

    // Loading, showing and probing apps; the old broker's seam.
    void setPresenter(IntentPresenter* presenter) { m_presenter = presenter; }
    void setShellProvider(ShellProvider provider) { m_shellProvider = std::move(provider); }
    void setProviderStarter(ProviderStarter starter) { m_providerStarter = std::move(starter); }
    void setAppOfModule(AppOfModule appOf) { m_appOfModule = std::move(appOf); }
    void setRequesterBundled(RequesterBundled bundled) { m_requesterBundled = std::move(bundled); }
    void setDefaultProvider(DefaultProvider provider) { m_defaultProvider = std::move(provider); }

    // For a presenter whose connection to intents_module somebody else keeps, and which ends with the
    // module (basecamp_shell's own route; it is also the one the module's configuration names, G985):
    // `there` says whether there is one now, and `ask` has it tried soon. Nothing is asked while there
    // is none, and whoever keeps it calls restarted() for each new one, the first too. What was
    // declared before goes to the module then, and the work that waited there is pulled.
    // Not set: every call brings its own connection.
    void setConnection(std::function<bool()> there, std::function<void()> ask)
    {
        m_connected = std::move(there);
        m_connect = std::move(ask);
    }

    // Basecamp's own request through intents_module, as the shell: only for what the person did in the
    // shell (Fable's condition on the shell's own intents). A link never comes here: `invoke_intent`
    // cannot mark one, so the module would take it as the shell's (Fable's F1); links stay in the
    // shell (LinkRequestCoordinator::setShellIntentsOnly). `done` gets the result envelope {ok, data, error} once it settles; it is
    // `failed` when the module refuses it, restarts first, or doesn't hold the
    // shell's declaration and what is installed. While those are on their way
    // to it, the request waits for them to land.
    using ResultFn = std::function<void(const QVariantMap& envelope)>;
    void shellRequest(const QString& intent, const QVariantMap& params, ResultFn done = {});

    // A link's request (G1039; Fable's K3 on intents-link-requester): the one function that sends a
    // link, as `invoke_intent` with `from_link: true`, so intents_module records the requester
    // `"link:"` and reaches only `web: true` handlers. A link sent by shellRequest() would be the
    // shell's own request, with the shell's `uses`: the field fails open by omission. So only the
    // link coordinator can make the key this takes, and shellRequest() never sets the field.
    class LinkKey {
        friend class ::LinkRequestCoordinator;
        // A body, not `= default` (Q8, Fable's step-1 review): under C++17 a class whose constructor is
        // only defaulted is still an aggregate, and `LinkKey{}` would compile anywhere.
        LinkKey() {}
    };
    static_assert(!std::is_aggregate_v<LinkKey> && !std::is_default_constructible_v<LinkKey>,
                  "only the link coordinator makes a LinkKey");
    void linkRequest(LinkKey, const QString& intent, const QVariantMap& params, ResultFn done = {});

    // "bundled" (the default): a request from what ships with Basecamp opens
    // at once, any other only when the person just clicked in the asking
    // app's screen, so another core module's never does. "interactive": every
    // request needs that click. "immediate": every request opens at once,
    // for developer builds only (intentsAttentionFor()). What doesn't open
    // waits in the pending list.
    void setAttention(const QString& attention) { m_attention = attention; }
    // `done` says whether Basecamp holds the presenter role; at once when it
    // already does.
    void claim(std::function<void(bool claimed)> done = {});
    bool isClaimed() const { return !m_secret.isEmpty(); }
    // Claimed, and the module took the shell's declaration and what is
    // installed. Both are sent again until it does: after 1 s, then twice as
    // long each time, up to a minute.
    bool isReady() const;
    void setSyncRetryMs(int firstMs, int capMs = 60 * 1000)
    {
        m_syncRetryMs = m_syncDelayMs = m_claimDelayMs = firstMs;
        m_syncRetryCapMs = capMs;
    }
    // intents_module was loaded again after it stopped. A new instance is
    // claimed and told everything again; the old one's dialogs close. If it
    // refuses the claim, presenterRoleLost(). A question it doesn't answer is
    // asked again after 1 s, then twice as long each time, up to a minute:
    // until then nothing changes, since the instance may be the old one after all.
    void restarted();

    // Whether intents_module, seen not running, should be loaded again: not
    // while a reload is under way, not once shutdown began, at most 3 times
    // a session. With setConnection(), not before the first claim either:
    // until then the module is still starting, and there is no connection yet.
    // True takes the reload; reloadFinished() ends it. One that fails leaves
    // no module to ask until the next, on the next change to what runs, and
    // counts towards the 3; past the last, intents through the module are off
    // for the session.
    bool takeReload(bool moduleRunning);
    void reloadFinished(bool loaded);
    // Basecamp is quitting: nothing restarts the module, and the shell's own requests still pending
    // are cancelled in it (cancel_intent, which G1032's requester_methods grant the shell; Fable's
    // smaller point on 70b4d0a): nobody is left to hear their outcome.
    void shutdown();

    void declareShell(const QJsonObject& shell);
    // [{ name, installDir, displayName, iconSource }]. Sent when it or a
    // package's <installDir>/metadata.json changed since the last time: the
    // module reads what each declares from there.
    void setInstalled(const QJsonArray& packages);
    // In place of setInstalled(), for an intents_module that reads no packages (basecamp_shell's):
    // [{ name, displayName, uses: [intent] }], each sent with its own `register_handler`, to every
    // new instance. None of them provides anything. From then on setInstalled() does nothing: what
    // a package's metadata.json says was verified by nobody (G1459).
    void registerHandlers(const QJsonArray& handlers);
    // Whether setInstalled() does anything: collecting the packages is work, every 2 s.
    bool takesInstalled() const { return !m_onlyHandlers; }
    // An app's backend is up, or stopped: what a pick of the app waits for.
    void registerBackend(const QString& app, const QString& module);
    void unregisterBackend(const QString& app);
    // An app finished loading. One started for a pick that brought up no
    // backend is answered anyway, and delivering to it fails.
    void appReady(const QString& app);

    // ── Clicks ──────────────────────────────────────────────────────────
    // Input in `view` is a click in `app`, for the next request its backend
    // makes. Every view an app gets (a rebuilt one too) is watched.
    void watchView(const QString& app, QWidget* view);
    // Posted events (the QML inspector's clicks) count too. Inspector builds only.
    void setAcceptSynthesizedInput(bool accept) { m_acceptSynthesized = accept; }
    void setInputWindowMs(int ms) { m_inputWindowMs = ms; }

    // ── Work ────────────────────────────────────────────────────────────
    // On work_available. Not before isReady(): the work waits in the module,
    // and is pulled once it is. A sync that failed is tried again at once.
    void pullWork();
    // Asks after the shell's own requests (`get_intent_result`): on intents_module's
    // intent_resolved_event, and on the slow fallback. Each one's result goes to who asked, once.
    void checkShellRequests();
    // The shell's caller identity at intents_module (`register_presenter`'s presenter_id): a general
    // request that names it among its providers is the shell's to answer.
    QString presenterId() const { return m_presenterId; }

    bool ownsChoice(const QString& id) const { return m_choices.contains(id); }
    void choose(const QString& id, const QString& provider);
    // `error`: why nobody could be asked, in place of the person's "no".
    void cancelChoice(const QString& id, const QString& error = {});
    // An app started for a pick didn't load: the pick is answered, and
    // delivering to it fails as `unavailable`.
    void appLoadFailed(const QString& app);
    // How long a pick waits for its app to come up; tests shorten it.
    void setStartTimeoutMs(int ms) { m_startTimeoutMs = ms; }

    bool ownsShellDelivery(const QString& id) const { return m_shellDeliveries.contains(id); }
    // Fable's F5 ruling: right before the shell carries out one of its deliveries (the store step of
    // an approved install, an approved uninstall), it lists the pending requests once and goes on
    // only if the handle is still there. `done`: Listed; Gone when it is no longer listed or its
    // delivery ended already; Unknown when the module is not ready or the call fails (A1: the request
    // may still be pending). What the listing shows ended goes, as on any pull (its sheet closes).
    void stillPending(const QString& id, std::function<void(logos::lcn::PendingCheck)> done);
    // Answers a delivery to the shell, once. False when it is none the shell
    // owes. `taken` learns whether the module took the answer: false when the
    // request already ended, or the module went first, and nobody heard it.
    bool respondShell(const QString& id, bool ok, const QVariant& data, const QString& error,
                      std::function<void(bool taken)> taken = {});

    // Auto-return timings, as in IntentBroker; tests shorten them.
    void setReturnDwellFloorMs(int ms) { m_dwellFloorMs = ms; }
    void setReturnBreakerCooldownMs(int ms) { m_breakerCooldownMs = ms; }

signals:
    // `providers` as the shell's chooser takes them: {moduleName, displayName, iconSource}.
    void chooserRequested(const QString& id, const QString& intent,
                          const QString& requesterName, const QVariantList& providers);
    void chooserDismissed(const QString& id);
    // Nothing installed provides `intent`; the shell may offer one from its catalogue.
    void installOffered(const QString& intent);
    // A delivery to the shell ended without its answer: its dialog has to go.
    void shellDeliveryEnded(const QString& id);
    // intents_module refused the claim: someone else may hold it,
    // so it must not keep running.
    void presenterRoleLost();

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

private:
    // Answered once by `then`, or by `dropped` if the instance goes first.
    void callJson(const QString& method, const QVariantList& args,
                  std::function<void(const QJsonObject& reply)> then = {}, std::function<void()> dropped = {});
    // The app a module is the backend of, else empty; nameFor() falls back to the module.
    QString appOf(const QString& module) const;
    QString nameFor(const QString& module) const;
    bool takeInput(const QString& app);
    void start(const QString& provider, std::function<void()> done);
    void startApp(const QString& app, std::function<void()> done);
    void finishStart(const QString& app);
    void answer(const QString& workId, const QJsonObject& answer, std::function<void(bool taken)> taken = {});
    void take(const QJsonArray& items);
    void handle(const QJsonObject& item);
    // The module's own pending list (`list_pending_intents`): a `basecamp.confirm_*` record goes to
    // the shell's sheet once; one that left the list (answered, cancelled, expired) closes it.
    void handleConfirmation(const QJsonObject& item);
    // A `general` record whose providers include the shell: one of the shell's own intents
    // (registerShellProvider), asked by a module, answered through the shell's handlers.
    void handleGeneral(const QJsonObject& item);
    void noteListed(const QJsonArray& items);
    void finishShellRequest(const QString& handle, const QVariantMap& envelope);
    void forgetInstance();
    void checkClaim();
    void askLater();
    void reclaim();
    // How a claim ended: only the module's own refusal is a lost role (Fable's S-1).
    enum class Role { Held, Refused, NoAnswer };
    void askForRole(std::function<void(Role)> done);
    void sendShellRequest(const QString& intent, const QVariantMap& params, ResultFn done, bool link);
    void request(const QString& intent, const QVariantMap& params, ResultFn done, bool link);
    void failWaitingRequests();
    void sync();
    void syncStep(const QString& method, const QString& payload, std::function<void()> taken);
    void maybeReturn(const QJsonObject& completed);
    bool mayReturn(const QString& requester, const QString& provider) const;
    void noteReturn();

    Call m_call;
    std::function<bool()> m_connected;
    std::function<void()> m_connect;
    QTimer* m_claimTimer = nullptr;
    int m_claimDelayMs = 1000;          // before the next restarted(), if nobody answers this one
    bool m_claimedOnce = false;
    QString m_attention = QStringLiteral("bundled");
    QString m_secret;
    QString m_presenterId;
    QElapsedTimer m_clock;
    IntentPresenter* m_presenter = nullptr;
    ShellProvider m_shellProvider;
    ProviderStarter m_providerStarter;
    AppOfModule m_appOfModule;
    bool m_acceptSynthesized = false;
    int m_inputWindowMs = 2000;
    int m_startTimeoutMs = 45 * 1000;

    // What the module was told, to tell a restarted one again.
    QJsonObject m_shell;
    bool m_shellDeclared = false;
    bool m_shellAcked = false;
    QJsonArray m_installed;
    QStringList m_installedRevisions;   // each package's metadata.json, as it was sent
    bool m_installedSent = false;
    bool m_installedAcked = false;
    QJsonArray m_handlers;              // registerHandlers()'s, and how many the module has
    bool m_onlyHandlers = false;
    qsizetype m_handlersTaken = 0;
    quint64 m_shellVersion = 0;         // which declaration, so an older one's ack doesn't count
    quint64 m_installedVersion = 0;
    bool m_syncing = false;             // a sync call in flight; the next step waits for it
    QTimer* m_syncTimer = nullptr;
    int m_syncRetryMs = 1000;
    int m_syncRetryCapMs = 60 * 1000;
    int m_syncDelayMs = 1000;           // before the next attempt, if this one fails
    bool m_workWaiting = false;         // pulled once ready
    bool m_pulling = false;             // a next_work in flight
    bool m_pullAgain = false;           // asked for while one was
    QHash<quint64, std::function<void()>> m_inFlight;   // call -> who hears if the instance goes first
    quint64 m_nextCall = 0;
    bool m_reclaimed = false;           // "claimed again" is said once ready
    QJsonArray m_heldWork;              // pulled before ready, handled once it is
    RequesterBundled m_requesterBundled;
    DefaultProvider m_defaultProvider;
    // Which instance delayed work belongs to; a new one drops the old's.
    quint64 m_generation = 0;
    // Lost the presenter role: intents_module is not loaded again.
    bool m_gaveUp = false;
    QHash<QString, ResultFn> m_shellRequests;   // handle -> who waits for its result
    QHash<QString, QString> m_shellReceipts;     // handle -> its receipt (get_intent_result's)
    QSet<QString> m_checking;                    // handles with a get_intent_result on its way
    struct ShellAsk {
        QString intent;
        QVariantMap params;
        ResultFn done;
        bool link = false;  // linkRequest()'s
    };
    QList<ShellAsk> m_asksWaiting;              // until the sync on its way lands
    QHash<QString, QString> m_backends;          // app -> its running backend

    QHash<const QObject*, QString> m_appOfView;  // watched view -> its app
    QHash<QString, qint64> m_inputAtMs;          // app -> its unspent click
    QSet<QString> m_choices;                     // chooser work ids on screen
    QHash<QString, QHash<QString, QString>> m_choiceModules;   // chooser -> shown name -> module
    QSet<QString> m_shellDeliveries;             // deliver work ids the shell owes an answer
    // Handles taken from the module's pending list (confirmations, and general requests for the
    // shell), until they leave it.
    QSet<QString> m_listed;
    QHash<QString, QList<std::function<void()>>> m_starting;   // app -> picks waiting for it
    QHash<QString, QTimer*> m_startTimers;       // app -> when to give up waiting
    QHash<QString, qint64> m_navigatedAt;        // dispatch -> when its provider was presented

    bool m_reloading = false;
    int m_reloads = 0;
    bool m_shuttingDown = false;

    QList<qint64> m_returns;
    bool m_returnsPaused = false;
    qint64 m_returnsPausedAtMs = 0;
    int m_dwellFloorMs = 400;
    qint64 m_breakerCooldownMs = 30 * 1000;
};

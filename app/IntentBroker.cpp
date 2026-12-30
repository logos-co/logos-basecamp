#include "IntentBroker.h"

#include "IntentRegistry.h"
#include "LogosIntent.h"
#ifdef LOGOS_BASECAMP_SHELL_MODULE
#include <QLoggingCategory>
namespace logos::shell::detail {
class LineBudget {
public:
    explicit LineBudget(QString what) : m_what(std::move(what)) {}
    bool take() {
        if (m_used < 200) {
            ++m_used;
            return true;
        }
        if (!m_capped) {
            m_capped = true;
            qWarning().noquote() << "IntentBroker: further" << m_what << "are suppressed";
        }
        return false;
    }
private:
    QString m_what;
    int m_used = 0;
    bool m_capped = false;
};
}  // namespace logos::shell::detail
#else
#include <lcn/qt/SandboxLogging.h>
#endif

#include <QDebug>
#include <QTimer>
#include <QUuid>

namespace {

constexpr int kSweepIntervalMs = 250;

// Not a decision deadline — a leak backstop for a chooser that was mounted and
// then vanished, long enough that a real person reading a dialog never hits it.
// Reported as `cancelled`: from the requester's side that is what it looks like.
constexpr int kChooserBackstopMs = 10 * 60 * 1000;
// Auto-return timings.
constexpr qint64 kReturnBreakerWindowMs   = 3 * 1000;
constexpr int    kReturnBreakerLimit      = 5;

QString mintDispatchId()
{
    return QUuid::createUuid().toString(QUuid::WithoutBraces);
}

} // namespace

IntentBroker::IntentBroker(IntentRegistry* registry,
                           IntentPresenter* presenter,
                           QObject* parent)
    : QObject(parent)
    , m_registry(registry)
    , m_presenter(presenter)
{
    m_clock.start();

    // ONE timer for every deadline. Per-request QTimers would be hundreds of
    // objects with individually wrong lifetimes; a timer in the bridge would be
    // a second clock that can disagree about the same request.
    m_sweepTimer = new QTimer(this);
    m_sweepTimer->setInterval(kSweepIntervalMs);
    connect(m_sweepTimer, &QTimer::timeout, this, &IntentBroker::sweep);
}

IntentBroker::~IntentBroker() = default;

qint64 IntentBroker::nowMs() const
{
    return m_clock.elapsed();
}

void IntentBroker::setTimeouts(int activationMs, int responseMs, int errorFloorMs)
{
    m_activationTimeoutMs = activationMs;
    m_responseTimeoutMs = responseMs;
    m_errorFloorMs = errorFloorMs;
}

void IntentBroker::setReturnDwellFloorMs(int ms)
{
    m_returnDwellFloorMs = ms;
}

void IntentBroker::setReturnBreakerCooldownMs(int ms)
{
    m_returnBreakerCooldownMs = ms;
}

int IntentBroker::pendingCount() const
{
    return m_pending.size();
}

// ── Endpoint bookkeeping ─────────────────────────────────────────────────────

void IntentBroker::setPresenter(IntentPresenter* presenter)
{
    m_presenter = presenter;
}

void IntentBroker::setChooser(IntentChooser* chooser)
{
    m_chooser = chooser;
}

void IntentBroker::setInstaller(IntentInstaller* installer)
{
    m_installer = installer;
}

bool IntentBroker::isShellProvider(const QString& providerName) const
{
    return m_registry && m_registry->isShellProvider(providerName);
}

void IntentBroker::registerEndpoint(const QString& appName, IntentEndpoint* endpoint)
{
    if (!endpoint || appName.isEmpty())
        return;

    // One bridge per app is an invariant the requester's identity rests on. If
    // a pointer ever appears under two names, two apps have silently collapsed
    // into one identity.
    const QString existing = m_endpointNames.value(endpoint);
    if (!existing.isEmpty() && existing != appName) {
        qWarning() << "IntentBroker: endpoint already registered as" << existing
                   << "— refusing to also register it as" << appName;
        return;
    }

    m_endpointNames.insert(endpoint, appName);
    m_endpointsByName.insert(appName, endpoint);
}

void IntentBroker::unregisterEndpoint(IntentEndpoint* endpoint)
{
    endpointDestroyed(endpoint);
}

QString IntentBroker::nameForEndpoint(IntentEndpoint* endpoint) const
{
    return m_endpointNames.value(endpoint);
}

bool IntentBroker::logLineFor(const QString& appName)
{
#ifdef LOGOS_BASECAMP_SHELL_MODULE
    auto quotedLocal = [](const QString& s) {
        QString out;
        out.reserve(s.size() + 2);
        out.append(QLatin1Char('"'));
        for (const QChar c : s) {
            if (c == QLatin1Char('\\') || c == QLatin1Char('"')) {
                out.append(QLatin1Char('\\'));
                out.append(c);
            } else if (c == QLatin1Char('\n')) {
                out.append(QStringLiteral("\\n"));
            } else if (c == QLatin1Char('\r')) {
                out.append(QStringLiteral("\\r"));
            } else if (c.unicode() < 0x20u) {
                out.append(QStringLiteral("\\x%1").arg(static_cast<unsigned int>(c.unicode()), 2, 16, QLatin1Char('0')));
            } else {
                out.append(c);
            }
        }
        out.append(QLatin1Char('"'));
        return out;
    };
    auto& budget = m_lineBudgets[appName];
    if (!budget)
        budget = std::make_shared<logos::shell::detail::LineBudget>(
            QStringLiteral("IntentBroker lines about app=%1").arg(quotedLocal(appName)));
    return budget->take();
#else
    std::shared_ptr<::lcn::qt::sandbox::RefusalBudget>& budget = m_lineBudgets[appName];
    if (!budget)
        budget = std::make_shared<::lcn::qt::sandbox::RefusalBudget>(
            QString(), QStringLiteral("IntentBroker lines about app=%1").arg(::lcn::qt::sandbox::quoted(appName)));
    return budget->take();
#endif
}

// ── Submission ───────────────────────────────────────────────────────────────

namespace {

// An intent name in a line logged before the broker has checked that the app declares it: the app's own
// text, quoted (its quotes and line breaks escaped) and cut, so it cannot end the shell's line or go on as
// the shell's words.
constexpr qsizetype kIntentShown = 128;

QString shownIntent(const QString& intent)
{
#ifdef LOGOS_BASECAMP_SHELL_MODULE
    auto quoteIt = [](const QString& s) {
        QString out;
        out.reserve(s.size() + 2);
        out.append(QLatin1Char('"'));
        for (const QChar c : s) {
            if (c == QLatin1Char('\\') || c == QLatin1Char('"')) {
                out.append(QLatin1Char('\\'));
                out.append(c);
            } else if (c == QLatin1Char('\n')) {
                out.append(QStringLiteral("\\n"));
            } else if (c == QLatin1Char('\r')) {
                out.append(QStringLiteral("\\r"));
            } else if (c.unicode() < 0x20u) {
                out.append(QStringLiteral("\\x%1").arg(static_cast<unsigned int>(c.unicode()), 2, 16, QLatin1Char('0')));
            } else {
                out.append(c);
            }
        }
        out.append(QLatin1Char('"'));
        return out;
    };
    if (intent.size() <= kIntentShown) return quoteIt(intent);
    return quoteIt(intent.left(kIntentShown))
           + QStringLiteral(" (cut, %1 characters more)").arg(intent.size() - kIntentShown);
#else
    if (intent.size() <= kIntentShown) return ::lcn::qt::sandbox::quoted(intent);
    return ::lcn::qt::sandbox::quoted(intent.left(kIntentShown))
           + QStringLiteral(" (cut, %1 characters more)").arg(intent.size() - kIntentShown);
#endif
}

}  // namespace

void IntentBroker::submit(IntentEndpoint* from, const QString& requestId,
                          const QString& intent, const QVariantMap& params)
{
    if (!from)
        return;

    // Type bound, before anything is recorded: can this value cross between two
    // QML engines at all — depth, size, and a closed type list refusing QObject*
    // and QJSValue. Intent-independent, so it needs no registry lookup.
    //
    // Floored rather than answered inline, because a provider may also mint
    // bad_request: an instant answer would tell the caller no provider was
    // consulted, the existence oracle the merged `unavailable` prevents.
    const bool payloadOk = logos::intent::isCanonicalPayload(params);
    if (!payloadOk && logLineFor(nameForEndpoint(from)))
        qWarning().noquote()
            << "IntentBroker: refusing non-canonical params for" << shownIntent(intent)
            << "— a payload must be plain data (see isCanonicalPayload)";

    PendingRequest request;
    request.dispatchId = mintDispatchId();
    request.requestId = requestId;
    request.requester = from;
    request.requesterName = nameForEndpoint(from);
    request.intent = intent;
    request.params = params;
    request.phase = Phase::Accepted;
    request.acceptedAtMs = nowMs();
    request.phaseSinceMs = request.acceptedAtMs;


    m_pending.insert(request.dispatchId, request);

    if (!m_sweepTimer->isActive())
        m_sweepTimer->start();

    // QUEUED, ALWAYS. Every entry point is reachable from a QML click handler,
    // and working on that stack is the known crash shape here: a delegate's
    // handler still on the stack while the work tears down the item owning it.
    const QString dispatchId = request.dispatchId;
    if (!payloadOk) {
        failWithFloor(dispatchId, logos::intent::errBadRequest());
        return;
    }

    QMetaObject::invokeMethod(this, [this, dispatchId]() {
        startRequest(dispatchId);
    }, Qt::QueuedConnection);
}

void IntentBroker::startRequest(const QString& dispatchId)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end())
        return;   // requester died before we got here

    const QString intent = it->intent;
    const QString requesterName = it->requesterName;

    if (!m_registry) {
        failWithFloor(dispatchId, logos::intent::errUnavailable());
        return;
    }

    // R7: declaration is mandatory. This is the one error that is NOT floored —
    // it is a fact about the caller's own manifest and leaks nothing about what
    // else is installed.
    if (requesterName.isEmpty() || !m_registry->declaresUse(requesterName, intent)) {
        finish(dispatchId, false, QVariant(), logos::intent::errNotDeclared(),
               CompletionPath::Rejected);
        return;
    }

    // Restricted intent, wrong requester. Floored and merged with "nothing
    // provides it" — the same reason `unavailable` covers denial: an app that
    // could tell the two apart would learn the intent exists.
    if (!m_registry->requesterAllowed(intent, requesterName)) {
        if (logLineFor(requesterName))
            qWarning().noquote()
                << "IntentBroker: refusing" << intent << "from" << requesterName
                << "— not a permitted requester";
        failWithFloor(dispatchId, logos::intent::errUnavailable());
        return;
    }

    // resolveFor, not resolve: the registry narrows the candidate set to what
    // THIS requester may reach. For every app requester that is the full set;
    // for a clicked link it is the providers that opted in. The broker holds no
    // opinion about which requesters are constrained — it passes the name it
    // already has and the policy stays in the registry.
    const IntentRegistry::Resolution resolution =
        m_registry->resolveFor(requesterName, intent);

    if (resolution.status == IntentRegistry::None) {
        // Nothing installed services this, but the catalog might know a package
        // that would — the SHELL offers it. The requester learns nothing either
        // way: an app that could tell "we offered an install" from "no match
        // existed" could enumerate what is not installed.
        const QStringList installable =
            m_registry->installableFor(requesterName, intent);

        if (installable.isEmpty()) {
            if (logLineFor(requesterName))
                qWarning().noquote()
                    << "IntentBroker: nothing installed provides" << intent
                    << "and the catalog knows no package that would";
            if (m_installer) m_installer->nothingInstallable(intent);
        }

        if (!installable.isEmpty() && m_installer) {
            if (logLineFor(requesterName))
                qWarning().noquote()
                    << "IntentBroker: suggesting an install for" << intent << "—"
                    << installable.join(QStringLiteral(", "));

            // A SUGGESTION, not a continuation: the request is answered below
            // either way. If the user installs something they retry, and that
            // retry resolves like any other request.
            m_installer->offerInstall(intent, installable);
        }

        // Merged with "denied" deliberately. Answering here rather than after the
        // user decides also keeps the request's lifetime independent of how long
        // they deliberate, which would be a slower signal saying the same thing.
        failWithFloor(dispatchId, logos::intent::errUnavailable());
        return;
    }

    // AN APP ASKING FOR ITS OWN CAPABILITY dispatches straight to itself.
    // Declaring both `provides` and `uses` for one intent is reasonable — it is
    // internal navigation — and a chooser here would ask the user to pick an app
    // to answer itself: consent for a boundary that is not being crossed. The
    // name is HOST-ATTESTED, never taken from the payload.
    if (!requesterName.isEmpty() && m_registry->declaresProvide(requesterName, intent)) {
        chooseProvider(dispatchId, requesterName);
        return;
    }

    if (resolution.status == IntentRegistry::Ok) {
        // ONE PROVIDER IS NOT A REASON TO SKIP THE USER — dispatching straight
        // through would make the single-provider case the silent one, and the
        // ambiguous case the safer, which is backwards. Both exemptions are the
        // shell: it cannot be impersonated (the registry refuses `logos.*` from
        // disk records), and confirming the navigation the user just clicked is a
        // dialog answering itself. Requester-side, only with exactly one
        // provider: if several could answer, WHICH one still deserves a choice.
        const QString only = resolution.found.first().moduleName;
        if (isShellProvider(only) || isShellProvider(requesterName)) {
            chooseProvider(dispatchId, only);
            return;
        }
        // Fall through: confirm it like any other choice, with one candidate.
    }

    // AwaitingChoice has NO deadline in sweep(): a human is deciding and killing
    // that mid-thought is worse than waiting. That only holds if a chooser really
    // exists, so present() reports its receiver count and we fail closed on zero.
    // Asking the seam rather than this object's own signal is the point — the
    // shell always connects it to re-emit for QML, so the count here would be 1
    // with no dialog mounted and the request would hang for the process lifetime.
    QVariantList providers;
    for (const IntentRegistry::ProviderEntry& entry : resolution.found) {
        providers.append(QVariantMap{
            { QStringLiteral("moduleName"), entry.moduleName },
            { QStringLiteral("displayName"), entry.displayName },
            { QStringLiteral("iconSource"), entry.iconSource },
        });
    }

    it->phase = Phase::AwaitingChoice;
    it->phaseSinceMs = nowMs();
    it->choiceProviders = providers;

    // QUEUE, DO NOT REPOINT. openWith() on a visible chooser silently swaps its
    // contents, so a user reaching for a provider row would answer a request
    // that arrived a moment ago instead of the one they read — and an app
    // controls its own request timing, making that a consent swap.
    //
    // Queued broker-side, not refused dialog-side: a QML refusal returns a
    // receiver count of 0, which reads as "no chooser exists" and becomes
    // `unavailable`. Arriving at a busy moment must not fail a request.
    if (aChoiceIsOnScreen())
        return;   // drainChoiceQueue() picks it up when the current one ends

    presentPendingChoice(dispatchId);
}

bool IntentBroker::aChoiceIsOnScreen() const
{
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it) {
        if (it->choicePresented && it->phase == Phase::AwaitingChoice)
            return true;
    }
    return false;
}

void IntentBroker::presentPendingChoice(const QString& dispatchId)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end() || it->choicePresented)
        return;

    // Copies: the chooser may answer before present() returns (see dispatchTo).
    const QString intent = it->intent;
    const QString requesterName = it->requesterName;
    const QVariantList providers = it->choiceProviders;
    const int shown = m_chooser
        ? m_chooser->present(dispatchId, intent, requesterName, providers)
        : 0;
    if (shown == 0) {
        if (logLineFor(requesterName))
            qWarning() << "IntentBroker: no chooser mounted for" << intent
                       << "— answering unavailable";
        failWithFloor(dispatchId, logos::intent::errUnavailable());
        return;
    }
    it = m_pending.find(dispatchId);
    if (it == m_pending.end())
        return;
    it->choicePresented = true;
    emit chooserRequested(dispatchId, intent, requesterName, providers);
}

void IntentBroker::drainChoiceQueue()
{
    if (aChoiceIsOnScreen())
        return;

    // Oldest first. A non-deterministic order would make which request the user
    // is answering depend on hash iteration order.
    QString oldest;
    qint64 oldestAt = 0;
    for (auto it = m_pending.cbegin(); it != m_pending.cend(); ++it) {
        if (it->choicePresented) continue;
        if (it->phase != Phase::AwaitingChoice) continue;
        if (oldest.isEmpty() || it->acceptedAtMs < oldestAt) {
            oldest = it.key();
            oldestAt = it->acceptedAtMs;
        }
    }
    if (!oldest.isEmpty())
        presentPendingChoice(oldest);
}

void IntentBroker::resolveChooser(const QString& dispatchId,
                                  const QString& providerName)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end() || it->phase != Phase::AwaitingChoice)
        return;

    if (!m_registry || !m_registry->declaresProvide(providerName, it->intent)) {
        failWithFloor(dispatchId, logos::intent::errUnavailable());
        return;
    }

    chooseProvider(dispatchId, providerName);
}

void IntentBroker::cancelChooser(const QString& dispatchId)
{
    refuseChooser(dispatchId, logos::intent::errCancelled());
}

void IntentBroker::refuseChooser(const QString& dispatchId, const QString& error)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end() || it->phase != Phase::AwaitingChoice)
        return;

    // A cancel is indistinguishable from a provider-side one, deliberately.
    // Rejected, not ProviderResponse: no dispatch happened, so the user never
    // left the requester and there is nothing to return from.
    finish(dispatchId, false, QVariant(), error, CompletionPath::Rejected);
}

void IntentBroker::chooseProvider(const QString& dispatchId, const QString& providerName)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end())
        return;

    it->providerName = providerName;
    if (it->choicePresented) {
        if (m_chooser) m_chooser->dismiss(dispatchId);
        emit chooserDismissed(dispatchId);
        // Either can re-enter the broker (see dispatchTo).
        it = m_pending.find(dispatchId);
        if (it == m_pending.end())
            return;
        it->choicePresented = false;
    }

    // The dialog is free the moment a choice is MADE, not when the request
    // finally completes — a provider can take as long as it likes to answer,
    // and queueing the next question behind that would look like the shell
    // had ignored it. Deferred so the current request finishes its own
    // dispatch first; presenting mid-dispatch would re-enter this file.
    it->choicePresented = false;
    QMetaObject::invokeMethod(this, [this]() { drainChoiceQueue(); },
                              Qt::QueuedConnection);

    // The host is always up. Skip activation entirely — there is nothing to
    // load, and routing it through the presenter makes basecamp try to load
    // itself as a plugin.
    if (isShellProvider(providerName)) {
        dispatchTo(dispatchId);
        return;
    }

    if (!m_presenter) {
        failWithFloor(dispatchId, logos::intent::errUnavailable());
        return;
    }

    if (m_presenter->isAppLoaded(providerName)) {
        dispatchTo(dispatchId);
        return;
    }

    it->phase = Phase::Activating;
    it->phaseSinceMs = nowMs();

    // Ask the shell to load it exactly once, however many requests are queued.
    QStringList& queue = m_activationQueue[providerName];
    const bool alreadyRequested = !queue.isEmpty();
    queue.append(dispatchId);
    if (!alreadyRequested)
        m_presenter->ensureAppLoaded(providerName);
}

void IntentBroker::onAppReady(const QString& appName)
{
    drainActivationQueue(appName, /*ready=*/true);
}

void IntentBroker::onAppUnavailable(const QString& appName)
{
    drainActivationQueue(appName, /*ready=*/false);
}

void IntentBroker::drainActivationQueue(const QString& appName, bool ready)
{
    const QStringList queued = m_activationQueue.take(appName);
    for (const QString& dispatchId : queued) {
        if (!m_pending.contains(dispatchId))
            continue;
        if (ready)
            dispatchTo(dispatchId);
        else
            failWithFloor(dispatchId, logos::intent::errUnavailable());
    }
}

// Does a value look like the type the provider said it wanted? Deliberately
// lenient about number width — QML hands us Int or Double depending on whether
// the literal had a fractional part, and no provider means to distinguish those.
static bool matchesDeclaredType(const QVariant& v, const QString& declared)
{
    const int t = v.userType();
    if (declared == QLatin1String("string"))
        return t == QMetaType::QString;
    if (declared == QLatin1String("number"))
        return t == QMetaType::Int    || t == QMetaType::UInt
            || t == QMetaType::LongLong || t == QMetaType::ULongLong
            || t == QMetaType::Double || t == QMetaType::Float;
    if (declared == QLatin1String("bool"))
        return t == QMetaType::Bool;
    if (declared == QLatin1String("object"))
        return t == QMetaType::QVariantMap;
    if (declared == QLatin1String("array"))
        return t == QMetaType::QVariantList || t == QMetaType::QStringList;

    // A type we do not recognise. The provider may be ahead of us, and refusing
    // a payload because the SHELL is out of date would be the wrong party
    // paying for it.
    return true;
}

QString IntentBroker::specViolation(const QString& providerName,
                                    const QString& intent,
                                    const QVariantMap& params) const
{
    if (!m_registry)
        return QString();

    const QVariantList spec = m_registry->paramsSpecFor(providerName, intent);
    if (spec.isEmpty())
        return QString();   // undescribed — not the same as "takes nothing"

    for (const QVariant& entry : spec) {
        const QVariantMap p = entry.toMap();
        const QString name = p.value(QStringLiteral("name")).toString();
        if (name.isEmpty())
            continue;

        const bool present = params.contains(name);
        if (!present) {
            if (p.value(QStringLiteral("required")).toBool())
                return QStringLiteral("missing required parameter '%1'").arg(name);
            continue;
        }

        const QString type = p.value(QStringLiteral("type")).toString();
        if (!type.isEmpty() && !matchesDeclaredType(params.value(name), type)) {
            return QStringLiteral("parameter '%1' should be %2").arg(name, type);
        }
    }

    // Params the provider did not describe are allowed through. A caller
    // written against a newer version of a provider must not be broken by the
    // older description, and a provider is free to accept more than it lists.
    return QString();
}

void IntentBroker::dispatchTo(const QString& dispatchId)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end())
        return;

    IntentEndpoint* provider = m_endpointsByName.value(it->providerName);
    if (!provider) {
        failWithFloor(dispatchId, logos::intent::errUnavailable());
        return;
    }

    // Last gate before another app is handed the payload. The reason goes to
    // the log, not to the requester: the result surface carries a code and
    // nothing else, so `bad_request` is what the app sees and this line is
    // what its developer reads.
    const QString violation = specViolation(it->providerName, it->intent, it->params);
    if (!violation.isEmpty()) {
        if (logLineFor(it->requesterName))
            qWarning() << "IntentBroker: refusing" << it->intent << "from"
                       << it->requesterName << "—" << violation
                       << "(declared by" << it->providerName << "in its metadata.json)";
        failWithFloor(dispatchId, logos::intent::errBadRequest());
        return;
    }

    // POINTER identity, recorded now and compared on response. A reloaded app
    // is a different endpoint and must not inherit the old one's requests.
    it->provider = provider;
    it->phase = Phase::Dispatched;
    it->phaseSinceMs = nowMs();

    // SNAPSHOT, not a lookup at completion. rebuild() clears and refills the
    // registry whenever plugins change, so reading this on the way out could
    // answer differently from the declaration that was in force when the user
    // was sent here — the navigation contract would change under a request in
    // flight. Same reason `provider` above is a pointer taken now.
    it->isHandoff = m_registry
                 && m_registry->isHandoff(it->providerName, it->intent);

    // Copies, and a fresh lookup after each call below: either can re-enter the
    // broker (the shell answers before deliverRequest returns), and finish()
    // erases the record `it` points into.
    const QString providerName = it->providerName;
    const QString intent = it->intent;
    const QVariantMap params = it->params;
    const QString requesterName = it->requesterName;

    // Not for the shell: it has no widget to raise, and its handler does its
    // own navigating (the repositories intent lands the user on Settings).
    // Calling presentApp here would either no-op or fight that.
    if (m_presenter && !isShellProvider(providerName)) {
        m_presenter->presentApp(providerName);
        it = m_pending.find(dispatchId);
        if (it == m_pending.end())
            return;
        it->didNavigate = true;
        it->navigatedAtMs = nowMs();
    }

    const int receivers = provider->deliverRequest(dispatchId, intent, params, requesterName);
    it = m_pending.find(dispatchId);
    if (it == m_pending.end())
        return;   // answered during delivery
    it->providerHadHandler = (receivers > 0);
    if (receivers == 0) {
        // Declared the capability, shipped no handler. Left to time out rather
        // than failed immediately: a handler installed from an async Loader or
        // a later Component.onCompleted legitimately arrives after this point,
        // and the deadline is the honest bound on "it never showed up".
        if (logLineFor(requesterName))
            qWarning() << "IntentBroker: provider" << providerName
                       << "has no handler for" << intent
                       << "— the request will time out";
    }
}

// ── Completion ───────────────────────────────────────────────────────────────

bool IntentBroker::submitResponse(IntentEndpoint* from, const QString& dispatchId,
                                  bool ok, const QVariant& data, const QString& error)
{
    auto it = m_pending.find(dispatchId);

    // Three checks, and every failure tells the responder nothing. One log line
    // for all of them: the distinction matters to us, never to the caller.
    const char* reject = nullptr;
    if (it == m_pending.end())            reject = "unknown dispatch id";
    else if (it->phase != Phase::Dispatched) reject = "not dispatched";
    else if (it->provider != from)        reject = "wrong endpoint";
    if (reject) {
        if (logLineFor(nameForEndpoint(from)))
            qWarning() << "IntentBroker: dropped response —" << reject;
        return false;
    }

    // A provider's response payload crosses back into the requester's engine, so
    // it gets the same type bound the request did. This one stays `failed`, not
    // bad_request: the REQUESTER did nothing wrong, and telling it otherwise
    // would send a developer hunting through their own call site.
    if (!logos::intent::isCanonicalValue(data)) {
        if (logLineFor(it->providerName))
            qWarning().noquote()
                << "IntentBroker: provider" << it->providerName
                << "answered" << it->intent << "with a non-canonical payload — dropped";
        finish(dispatchId, false, QVariant(), logos::intent::errFailed(),
               CompletionPath::ProviderResponse);
        return false;
    }

    // A provider may only report cancelled / timeout / failed / bad_request.
    // Free text and the two broker-only codes are coerced here, at the boundary.
    const QString normalized = logos::intent::normalizeError(ok, error);
    finish(dispatchId, ok, data, normalized, CompletionPath::ProviderResponse);
    return true;
}

void IntentBroker::failWithFloor(const QString& dispatchId, const QString& errorCode,
                                 CompletionPath path)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end())
        return;

    const qint64 elapsed = nowMs() - it->acceptedAtMs;
    const qint64 remaining = static_cast<qint64>(m_errorFloorMs) - elapsed;
    if (remaining <= 0) {
        finish(dispatchId, false, QVariant(), errorCode, path);
        return;
    }

    // Hold it. A caller that gets "no" instantly has learned that nothing is
    // installed without ever being allowed to ask what is.
    QTimer::singleShot(static_cast<int>(remaining), this,
                       [this, dispatchId, errorCode, path]() {
        if (m_pending.contains(dispatchId))
            finish(dispatchId, false, QVariant(), errorCode, path);
    });
}

void IntentBroker::finish(const QString& dispatchId, bool ok,
                          const QVariant& data, const QString& error,
                          CompletionPath path)
{
    auto it = m_pending.find(dispatchId);
    if (it == m_pending.end())
        return;

    const PendingRequest request = it.value();
    m_pending.erase(it);   // erase before delivering: fire-once by construction

    // The provider that took it may be showing something for it.
    if (request.phase == Phase::Dispatched && request.provider
        && path != CompletionPath::ProviderResponse)
        request.provider->dispatchEnded(dispatchId);

    // dismiss() used to be emitted only from chooseProvider(), so the dialog
    // came down when a choice was MADE and never when a request ended any other
    // way — a backstop firing, a requester dying, an abandon. The record went,
    // the dialog stayed.
    if (request.choicePresented) {
        if (m_chooser) m_chooser->dismiss(dispatchId);
        emit chooserDismissed(dispatchId);
    }

    // Drop this request from any activation queue it was still sitting in.
    if (!request.providerName.isEmpty()) {
        auto queueIt = m_activationQueue.find(request.providerName);
        if (queueIt != m_activationQueue.end()) {
            queueIt->removeAll(dispatchId);
            if (queueIt->isEmpty())
                m_activationQueue.erase(queueIt);
        }
    }

    // Before delivering: the result landing in the requester's callback may
    // change what it draws, and it should be drawing into a view the user is
    // on their way back to rather than one behind them.
    maybeReturnToRequester(request, path);

    deliver(request, logos::intent::makeEnvelope(ok, data, error));

    // The dialog may have just come free. Anything queued behind it gets its
    // turn now rather than waiting out the backstop.
    drainChoiceQueue();

    if (m_pending.isEmpty())
        m_sweepTimer->stop();
}

// The return trip. Dispatching already moved the user to the provider; this is
// the same move backwards, and the asymmetry — willing to take someone
// somewhere, unwilling to bring them back — was the actual bug.
//
// Every guard here exists to keep the motion EXPLAINABLE. A shell that moves
// for a reason the user can see reads as consequence; one that moves otherwise
// reads as a fault.
void IntentBroker::maybeReturnToRequester(const PendingRequest& request,
                                          CompletionPath path)
{
    if (!m_presenter)
        return;

    // A tripped breaker re-arms once things have been quiet. Whatever the loop
    // was, it is long over by then, and leaving the feature dead for the rest
    // of a session because of one burst punishes the user for the shell's
    // mistake.
    if (m_returnsDisabled) {
        if (nowMs() - m_returnsDisabledAtMs < m_returnBreakerCooldownMs)
            return;
        m_returnsDisabled = false;
        m_returnTimestamps.clear();
    }

    // Only a provider answering. The other five paths — deadlines, an endpoint
    // dying, an abandon, a rejection — happen for reasons that never reach the
    // screen. Four of them never navigated either, so they are already no-ops;
    // this keeps that explicit rather than incidental.
    if (path != CompletionPath::ProviderResponse)
        return;

    // Nothing to return from.
    if (!request.didNavigate)
        return;

    // A destination, not a transaction. Its `ok` meant "I have taken you
    // there" — bouncing the user out is the opposite of what was asked for.
    if (request.isHandoff)
        return;

    // Already moved on. Their current business outranks a request they left.
    if (!m_presenter->isAppFrontmost(request.providerName))
        return;

    // Self-dispatch: an app servicing its own capability is internal
    // navigation, and provider == requester makes this a no-op anyway.
    if (request.providerName == request.requesterName)
        return;

    if (!m_presenter->isAppLoaded(request.requesterName))
        return;

    // Never out from under a dialog. Close to unreachable — the user answered
    // by clicking in the provider, which a modal shell overlay would have
    // blocked — but a background-triggered gate can raise one at any moment,
    // and if it does we decline rather than retry: the sidebar is the fallback.
    if (m_presenter->anyDialogOpen())
        return;

    // A provider that answers before the user could plausibly have acted turns
    // the round trip into a flicker. Hold the floor so it reads as motion.
    // Not a semantic test — `handoff` above is the semantic test; this is only
    // about what the eye can follow.
    const qint64 dwell = nowMs() - request.navigatedAtMs;
    if (dwell < m_returnDwellFloorMs) {
        const QString requesterName = request.requesterName;
        const QString providerName = request.providerName;
        QTimer::singleShot(static_cast<int>(m_returnDwellFloorMs - dwell), this,
                           [this, requesterName, providerName]() {
            // Re-check on the way out: the user has had the floor's worth of
            // time to go somewhere else, and going somewhere else means they
            // are no longer owed a ride home.
            if (!m_presenter || m_returnsDisabled) return;
            if (!m_presenter->isAppFrontmost(providerName)) return;
            if (!m_presenter->isAppLoaded(requesterName)) return;
            if (m_presenter->anyDialogOpen()) return;
            m_presenter->presentApp(requesterName);
        });
        noteReturn();
        return;
    }

    m_presenter->presentApp(request.requesterName);
    noteReturn();
}

// Circuit breaker. Nested requests legitimately produce a couple of returns in
// a row; a stream of them is a shell navigating on its own, and no guard above
// can rule that out because nothing detects intent cycles and a provider may
// submit while handling one.
void IntentBroker::noteReturn()
{
    const qint64 now = nowMs();
    m_returnTimestamps.append(now);
    while (!m_returnTimestamps.isEmpty()
           && now - m_returnTimestamps.first() > kReturnBreakerWindowMs)
        m_returnTimestamps.removeFirst();

    if (!m_returnsDisabled && m_returnTimestamps.size() > kReturnBreakerLimit) {
        m_returnsDisabled = true;
        m_returnsDisabledAtMs = now;
        qWarning() << "IntentBroker:" << m_returnTimestamps.size()
                   << "auto-returns within" << kReturnBreakerWindowMs
                   << "ms — pausing auto-return for"
                   << (m_returnBreakerCooldownMs / 1000)
                   << "s. Apps can still be reached from the sidebar.";
    }
}

void IntentBroker::deliver(const PendingRequest& request, const QVariantMap& envelope)
{
    if (!request.requester)
        return;
    // R5: the result goes to the requester alone, under the requester's OWN id.
    request.requester->deliverResult(request.requestId, envelope);
}


// ── Lifetime and deadlines ───────────────────────────────────────────────────

void IntentBroker::abandon(IntentEndpoint* from, const QStringList& requestIds)
{
    // The bridge dropped these callbacks (a hot reload rebound its engine), so
    // there is nobody left to answer. Clear our side too rather than leave
    // records that can never complete.
    const QStringList ids = m_pending.keys();
    for (const QString& dispatchId : ids) {
        auto it = m_pending.find(dispatchId);
        if (it == m_pending.end())
            continue;
        if (it->requester != from || !requestIds.contains(it->requestId))
            continue;

        it->requester = nullptr;
        finish(dispatchId, false, QVariant(), logos::intent::errCancelled(),
               CompletionPath::Abandoned);
    }
    if (m_pending.isEmpty())
        m_sweepTimer->stop();
}

void IntentBroker::endpointDestroyed(IntentEndpoint* endpoint)
{
    if (!endpoint)
        return;

    const QString name = m_endpointNames.take(endpoint);
    if (!name.isEmpty() && m_endpointsByName.value(name) == endpoint)
        m_endpointsByName.remove(name);

    const QStringList ids = m_pending.keys();
    for (const QString& dispatchId : ids) {
        auto it = m_pending.find(dispatchId);
        if (it == m_pending.end())
            continue;

        if (it->requester == endpoint) {
            // Nobody to deliver to. There is no cancel symbol in the frozen
            // surface, so a later provider response is simply dropped as an
            // unknown id.
            it->requester = nullptr;
            finish(dispatchId, false, QVariant(), logos::intent::errCancelled(),
                   CompletionPath::EndpointGone);
            continue;
        }

        if (it->provider == endpoint) {
            // Gone: nothing is told the request ended.
            it->provider = nullptr;
            // "unavailable", not "failed": distinguishing "was reached and
            // died" from "was never there" leaks install state.
            failWithFloor(dispatchId, logos::intent::errUnavailable(),
                          CompletionPath::EndpointGone);
        }
    }

    if (m_pending.isEmpty())
        m_sweepTimer->stop();
}

void IntentBroker::sweep()
{
    const qint64 now = nowMs();
    const QStringList ids = m_pending.keys();

    for (const QString& dispatchId : ids) {
        auto it = m_pending.find(dispatchId);
        if (it == m_pending.end())
            continue;

        const qint64 inPhase = now - it->phaseSinceMs;

        switch (it->phase) {
        case Phase::Activating:
            // Sized for the real worst case: the view-host ready deadline alone
            // is 30 s before any QML compile, and some apps add their own
            // readiness gate on top.
            if (inPhase > m_activationTimeoutMs)
                failWithFloor(dispatchId, logos::intent::errUnavailable(),
                              CompletionPath::Deadline);
            break;

        case Phase::Dispatched:
            if (inPhase > (it->providerHadHandler ? kChooserBackstopMs
                                                  : m_responseTimeoutMs))
                finish(dispatchId, false, QVariant(), logos::intent::errTimeout(),
                       CompletionPath::Deadline);
            break;

        case Phase::AwaitingChoice:
            // Effectively no deadline — a human is looking at a dialog and
            // killing that mid-thought is worse than waiting. The backstop is
            // for the case the guard above cannot see: a chooser that WAS
            // mounted and then went away (view torn down, shell reloaded),
            // leaving a request nobody will ever answer.
            if (inPhase > kChooserBackstopMs)
                failWithFloor(dispatchId, logos::intent::errCancelled(),
                              CompletionPath::Deadline);
            break;

        case Phase::Accepted:
            // Queued dispatch runs on the next event-loop turn; if a request is
            // still here after the activation budget, something ate the post.
            if (inPhase > m_activationTimeoutMs)
                failWithFloor(dispatchId, logos::intent::errUnavailable(),
                              CompletionPath::Deadline);
            break;
        }
    }

    if (m_pending.isEmpty())
        m_sweepTimer->stop();
}

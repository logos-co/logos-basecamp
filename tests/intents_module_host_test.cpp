// srcdeps: intents/IntentsModuleHost.cpp utils/ManifestFile.cpp
//
// Basecamp as intents_module's presenter, against a fake module: what it sends,
// when a click opens a request, how work items reach the shell, how an app's
// backend is shown as its app and started when picked, when it takes the person
// back, and how it survives the module restarting.

#include "intents/IntentsModuleHost.h"
#include "intents/PresenterAnswer.h"
#include "interfaces/DefaultApps.h"

#include <QCoreApplication>
#include <QDateTime>
#include <QElapsedTimer>
#include <QFile>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QMouseEvent>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

#include <memory>
#include <optional>

#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif

namespace {

struct Sent {
    QString method;
    QVariantList args;
};

// Answers like intents_module: one claim per instance, presenter calls only
// with that instance's secret, and whatever work the test queued.
class FakeModule {
public:
    QList<Sent> sent;
    QJsonArray work;
    QString secret;   // the current instance's; empty until claimed
    int claims = 0;
    int handles = 0;
    int refuseSetInstalled = 0;   // this many set_installed fail, as a call that times out
    int refuseDeclareShell = 0;   // and declare_shell
    int dropNextWork = 0;         // this many next_work calls get no answer, as a call that times out
    int dropClaims = 0;           // and claims
    bool defer = false;           // replies wait for release(), as over IPC
    // get_intent_result's answers by handle (the LCN module's), once each; pending until set.
    QHash<QString, QJsonObject> results;
    QList<std::function<void()>> waiting;

    // A new instance: unclaimed, and the old secret means nothing to it.
    void restart() { secret.clear(); }

    IntentsModuleHost::Call call()
    {
        return [this](const QString& method, const QVariantList& args, IntentsModuleHost::Reply done) {
            const QString text = answerTo(method, args);
            if (defer) waiting.append([done, text]() { done(text); });
            else done(text);
        };
    }

    // The replies held back, oldest first, and any the calls they cause make.
    void release()
    {
        while (!waiting.isEmpty()) waiting.takeFirst()();
    }

    QString answerTo(const QString& method, const QVariantList& args)
    {
        sent.append({method, args});
        const QJsonObject refused{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("refused")}};
        QJsonObject r{{QStringLiteral("ok"), true}};
        if (method == QStringLiteral("claim") && dropClaims > 0) {
            --dropClaims;
            return QString();
        }
        if (method == QStringLiteral("claim")) {
            if (!secret.isEmpty()) return reply(refused);
            secret = QStringLiteral("s%1").arg(++claims);
            r[QStringLiteral("secret")] = secret;
            r[QStringLiteral("presenter_id")] = QStringLiteral("basecamp_shell");
            return reply(r);
        }
        // A requester's call: by handle and receipt, no secret.
        if (method == QStringLiteral("cancel_request")) {
            r[QStringLiteral("cancelled")] = true;
            return reply(r);
        }
        if (method == QStringLiteral("request_result")) {
            const QString handle = args.value(0).toString();
            if (results.contains(handle)) return reply(results.take(handle));
            r[QStringLiteral("state")] = QStringLiteral("pending");
            return reply(r);
        }
        if (secret.isEmpty() || args.value(0).toString() != secret) return reply(refused);
        if (method == QStringLiteral("set_installed") && refuseSetInstalled > 0) {
            --refuseSetInstalled;
            return QString();
        }
        if (method == QStringLiteral("declare_shell") && refuseDeclareShell > 0) {
            --refuseDeclareShell;
            return QString();
        }
        if (method == QStringLiteral("shell_request")) {
            r[QStringLiteral("handle")] = QStringLiteral("h%1").arg(++handles);
            r[QStringLiteral("receipt")] = QStringLiteral("r%1").arg(handles);
        }
        if (method == QStringLiteral("next_work") && dropNextWork > 0) {
            --dropNextWork;
            return QString();
        }
        if (method == QStringLiteral("next_work")) {
            r[QStringLiteral("items")] = work;
            work = QJsonArray();
        }
        return reply(r);
    }

    QList<Sent> calls(const QString& method) const
    {
        QList<Sent> out;
        for (const Sent& s : sent)
            if (s.method == method) out.append(s);
        return out;
    }

    QStringList methods() const
    {
        QStringList out;
        for (const Sent& s : sent) out << s.method;
        return out;
    }

    QJsonObject lastAnswer() const
    {
        const QList<Sent> a = calls(QStringLiteral("answer"));
        return a.isEmpty() ? QJsonObject()
                           : QJsonDocument::fromJson(a.last().args.value(2).toString().toUtf8()).object();
    }

    // The pending requests the host opened.
    QStringList opened() const
    {
        QStringList out;
        for (const Sent& s : calls(QStringLiteral("answer"))) {
            const QJsonObject a = QJsonDocument::fromJson(s.args.value(2).toString().toUtf8()).object();
            if (a.value(QStringLiteral("action")).toString() == QStringLiteral("open"))
                out << s.args.value(1).toString();
        }
        return out;
    }

private:
    static QString reply(const QJsonObject& o)
    {
        return QString::fromUtf8(QJsonDocument(o).toJson(QJsonDocument::Compact));
    }
};

// basecamp_shell's way to the module: a route that ends with the instance it was opened to, and that
// somebody else opens again. A call without one gets no answer.
class FakeRoute {
public:
    explicit FakeRoute(FakeModule& m) : m_module(m) {}

    bool moduleRuns = true;
    bool open = false;
    int asked = 0;           // how often the host asked for a route
    int withoutRoute = 0;    // calls that had none

    void keepFor(IntentsModuleHost& host)
    {
        m_host = &host;
        host.setConnection([this]() { return open; }, [this]() {
            ++asked;
            opens();
        });
    }
    // Whoever keeps it opens a new one, if the module runs.
    void opens()
    {
        if (open || !moduleRuns) return;
        open = true;
        m_host->restarted();
    }

    IntentsModuleHost::Call call()
    {
        return [this, call = m_module.call()](const QString& method, const QVariantList& args,
                                              IntentsModuleHost::Reply done) {
            if (open) {
                call(method, args, std::move(done));
                return;
            }
            ++withoutRoute;
            done(QString());
        };
    }

    void moduleStops()
    {
        m_module.restart();
        moduleRuns = open = false;
    }

private:
    FakeModule& m_module;
    IntentsModuleHost* m_host = nullptr;
};

class FakePresenter : public IntentPresenter {
public:
    QSet<QString> loaded;
    QString frontmost;
    bool dialog = false;
    QStringList ensured;
    QStringList presented;

    bool isAppLoaded(const QString& app) const override { return loaded.contains(app); }
    void ensureAppLoaded(const QString& app) override { ensured << app; }
    void presentApp(const QString& app) override
    {
        presented << app;
        frontmost = app;
    }
    bool isAppFrontmost(const QString& app) const override { return frontmost == app; }
    bool anyDialogOpen() const override { return dialog; }
};

// What the fake had been sent by the time a line was logged.
class LogWatch {
public:
    explicit LogWatch(const FakeModule& m)
    {
        s_module = &m;
        s_lines.clear();
        m_previous = qInstallMessageHandler(&LogWatch::handler);
    }
    ~LogWatch()
    {
        qInstallMessageHandler(m_previous);
        s_module = nullptr;
    }

    // The delays, in ms, of the host's "<method> not taken; sending it again in N ms" lines, in order.
    QList<int> retryDelays(const QString& method) const
    {
        const QRegularExpression re(QStringLiteral("%1 not taken; sending it again in (\\d+) ms")
                                        .arg(QRegularExpression::escape(method)));
        QList<int> out;
        for (const auto& [line, sent] : s_lines) {
            const auto match = re.match(line);
            if (match.hasMatch()) out << match.captured(1).toInt();
        }
        return out;
    }

    // -1 when no line had `text`.
    qsizetype sentWhenLogged(const QString& text) const
    {
        for (const auto& [line, sent] : s_lines)
            if (line.contains(text)) return sent;
        return -1;
    }

private:
    static void handler(QtMsgType, const QMessageLogContext&, const QString& line)
    {
        s_lines.append({line, s_module ? s_module->sent.size() : -1});
    }

    static inline const FakeModule* s_module = nullptr;
    static inline QList<QPair<QString, qsizetype>> s_lines;
    QtMessageHandler m_previous = nullptr;
};

// UIPluginManager::appOfBackend, for the apps these tests install.
QString appOfBackend(const QString& module)
{
    const QStringList apps{QStringLiteral("wallet"), QStringLiteral("signer"), QStringLiteral("package_manager_ui")};
    if (!module.endsWith(QStringLiteral("_backend"))) return QString();
    const QString app = module.chopped(8);
    return apps.contains(app) ? app : QString();
}

// How the QML inspector clicks: an event sent, not one from the window system.
void sentClick(QWidget* view)
{
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(1, 1), view->mapToGlobal(QPointF(1, 1)),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QCoreApplication::sendEvent(view, &press);
}

QJsonObject item(const char* kind, const char* id, QJsonObject fields = {})
{
    fields[QStringLiteral("kind")] = QLatin1String(kind);
    fields[QStringLiteral("id")] = QLatin1String(id);
    return fields;
}

QJsonObject pending(const char* id, const QString& requester = QStringLiteral("wallet_backend"))
{
    return item("pending", id, {{QStringLiteral("intent"), QStringLiteral("signing.approve")},
                                {QStringLiteral("requester"), requester}});
}

QJsonObject chooseSigner(const char* id)
{
    return item("choose", id, {
        {QStringLiteral("intent"), QStringLiteral("signing.approve")},
        {QStringLiteral("requester"), QStringLiteral("wallet_backend")},
        {QStringLiteral("providers"), QJsonArray{QJsonObject{
             {QStringLiteral("module"), QStringLiteral("signer_backend")},
             {QStringLiteral("displayName"), QStringLiteral("Signer")}}}}});
}

// The signer answered the wallet; both are apps, through their backends.
QJsonObject completed(const char* dispatch, const QJsonObject& fields = {})
{
    QJsonObject done{{QStringLiteral("dispatch"), QLatin1String(dispatch)},
                     {QStringLiteral("requester"), QStringLiteral("wallet_backend")},
                     {QStringLiteral("provider"), QStringLiteral("signer_backend")},
                     {QStringLiteral("handoff"), false},
                     {QStringLiteral("by"), QStringLiteral("provider")}};
    for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) done.insert(it.key(), it.value());
    return item("completed", "wc", done);
}

QJsonObject present(const char* dispatch, const QString& provider = QStringLiteral("signer_backend"))
{
    return item("present", "wp", {{QStringLiteral("provider"), provider},
                                  {QStringLiteral("dispatch"), QLatin1String(dispatch)}});
}

// claim(), from a module that answers at once.
bool claimNow(IntentsModuleHost& host)
{
    bool claimed = false;
    host.claim([&claimed](bool ok) { claimed = ok; });
    return claimed;
}

// Whether shellRequest() was taken: false when it was refused before it
// returned. A result that comes later goes to `done`.
bool asks(IntentsModuleHost& host, const QString& intent, const QVariantMap& params = {},
          IntentsModuleHost::ResultFn done = {})
{
    auto inCall = std::make_shared<bool>(true);
    auto refused = std::make_shared<bool>(false);
    host.shellRequest(intent, params, [inCall, refused, done](const QVariantMap& envelope) {
        if (*inCall) *refused = true;
        else if (done) done(envelope);
    });
    *inCall = false;
    return !*refused;
}

// Claimed, and the module holds the shell and what is installed.
void makeReady(IntentsModuleHost& host)
{
    claimNow(host);
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray());
}

void backendsUp(IntentsModuleHost& host)
{
    host.registerBackend(QStringLiteral("wallet"), QStringLiteral("wallet_backend"));
    host.registerBackend(QStringLiteral("signer"), QStringLiteral("signer_backend"));
}

} // namespace

class TestIntentsModuleHost : public QObject {
    Q_OBJECT

private slots:
    void aModuleConfirmationGoesToTheSheetOnce();
    void aDeliveryIsCarriedOutOnlyWhileStillListed();
    void aConfirmationThatLeavesTheListClosesItsSheet();
    void aConfirmationRecordThatDoesNotMatchItsKindIsRefused();
    void theAnswerCarriesResultOrErrorForRespondIntent();
    void aGeneralRequestForTheShellGoesToItsHandlersOnce();
    void aGeneralRequestThatLeavesTheListClosesItsDelivery();
    void aGeneralRequestWithUnreadableParamsIsRefused();
    void aConfirmationCarriesItsSource();
    void theShellCancelsItsPendingRequestsAsItQuits();
    void basecampsOwnRequestGetsItsOutcomeFromGetIntentResult();
    void aRefusedOwnRequestKeepsItsCode();
    void pendingRecordsAndOutcomesCrossTheWire();
    void claimsWithNoOptionsAndSendsTheSecret();
    void basecampsOwnRequestGoesThroughTheModule();
    void basecampsOwnSingleOptionChoiceIsAnsweredWithoutADialog();
    void basecampsOwnSingleOptionChoiceStartsTheAppFirst();
    void basecampsOwnChoiceGoesToItsDefaultApp();
    void aRestartFailsBasecampsOwnRequestsInFlight();
    void anInstallOfferNamesTheIntent();
    void whichAppABackendIsStaysInBasecamp();
    void nothingIsSentBeforeTheClaim();
    void basecampAsksNothingBeforeTheModuleHoldsItsShell();
    void aRefusedSyncIsSentAgainUntilTaken();
    void anAttemptEndsAtItsFirstFailedCall();
    void aDeclarationWhileARetryIsDueWaitsForIt();
    void retriesBackOff();
    void nothingIsPulledBeforeTheModuleIsReady();
    void aModuleHandingOutWorkIsSyncedAtOnce();
    void workARestartThatWasNotOneFoundWaitsUntilReady();
    void aRestartIsAnnouncedOnceTheModuleIsReady();
    void theSameInstalledPackagesAreSentOnce();
    void anAppUpgradedInPlaceIsSentAgain();
    void aManifestRewrittenWithItsSizeAndTimeIsSentAgain();
    void aManifestThatIsAFifoIsNotRead();

    void immediateOpensEveryRequest();
    void whatShipsWithBasecampOpensAtOnce();
    void anyOtherRequestOpensOnlyOnAClick();
    void interactiveWaitsEvenForWhatShipsWithBasecamp();
    void aDoubleClickOpensOneRequest();
    void aRestartForgetsUnspentClicks();
    void interactiveLeavesARequestWithNoClickPending();
    void aClickInTheAppsScreenOpensItsBackendsNextRequest();
    void oneClickOpensOneRequest();
    void aStaleClickOpensNothing();
    void aClickInAnotherAppOpensNothingHere();
    void aModuleWithNoScreenIsNotOpenedByAClick();
    void synthesizedInputCountsOnlyWhenAllowed();
    void aStoppedBackendLosesItsClick();
    void aRebuiltViewKeepsOpeningRequests();

    void aChoiceReachesTheShellAndItsAnswerTheModule();
    void aChoiceIsAnsweredOnce();
    void aDismissedChoiceCloses();
    void anAppsBackendIsShownAndPickedAsItsApp();
    void aChosenProviderIsStartedBeforeTheAnswer();
    void aPickItDidNotOfferStartsNothing();
    void aChosenAppIsAnsweredOnceItsBackendIsUp();
    void aChosenAppThatCannotProvideIsAnsweredAnyway();
    void aClosedAppIsStartedAgainWhenPicked();
    void picksOfOneAppShareItsStart();
    void aPickStopsWaitingForAnAppThatNeverComes();
    void aRestartDropsPicksWaitingForAnApp();

    void presentRaisesTheBackendsApp();
    void presentForAModuleWithNoScreenRaisesNothing();
    void theShellsOwnIntentGoesToTheShellProvider();
    void aShellIntentNobodyTakesIsUnavailable();
    void aWithdrawnShellDeliveryIsNotAnswered();
    void aDismissedShellDeliveryEndsItsDialog();
    void aRestartEndsTheShellsDeliveries();

    void anAnsweredRequestTakesThePersonBack();
    void autoReturnKeepsItsGuards();
    void autoReturnWaitsOutTheDwellFloor();
    void aBurstOfReturnsPausesThem();
    void aRequestThatTookNobodyAnywhereBringsNobodyBack();
    void aDelayedReturnIsDroppedByARestart();

    void aRestartedModuleIsClaimedAndToldEverythingAgain();
    void aRestartKeepsWhichAppEachBackendIs();
    void aRestartThatWasNotOneKeepsTheClaim();
    void aStoppedModuleIsLoadedAgainAtMostThreeTimes();
    void nothingIsLoadedAgainOnceShutdownBegan();
    void pastTheLastReloadNothingIsAskedOfIt();
    void aFailedReloadLeavesNothingToAsk();
    void aFailedReloadSaysWhetherItIsTriedAgain();
    void aModuleThatCantBeClaimedAgainIsGivenUp();

    void aHostWithARouteDeclaresBeforeItHasTheRole();
    void aStartThatTakesLongUsesNoReload();
    void aReloadOpensItsRouteBeforeItAsks();
    void aClaimWithoutARouteIsNotALostRole();
    void aClaimThatGotNoAnswerIsNotALostRole();
    void aQuestionThatGotNoAnswerKeepsTheRole();
    void aNewRouteFindsTheModuleStartedAgain();
    void aPullWithoutAnAnswerIsAskedAgain();
    void aRefusedClaimIsALostRoleWithARouteToo();
    void theModulesOwnRefusalIsAnAnswer();
    void basecampsOwnRequestNamesItsProvider();
    void theBuiltInAppsAreRegisteredWithEveryInstance();

    void nothingWaitsForTheModule();
    void onePullAtATime();
    void aNewerListWhileOneIsOnItsWayGoesNext();
    void aRequestOnItsWayFailsWhenTheModuleGoes();
    void anAnswerIsHeardOnceTheModuleTakesIt();
    void anAnswerOnItsWayIsNotHeardWhenTheModuleGoes();
    void aRequestWhileTheListIsOnItsWayWaitsForIt();
    void aRequestWaitingForARefusedListFails();
};

// When to interrupt the person is Basecamp's own business: the module is not told.
void TestIntentsModuleHost::claimsWithNoOptionsAndSendsTheSecret()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    QVERIFY(claimNow(host));
    QVERIFY(claimNow(host));
    const QList<Sent> claims = m.calls(QStringLiteral("claim"));
    QCOMPARE(claims.size(), 1);
    QVERIFY(claims[0].args.isEmpty());

    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    QCOMPARE(m.calls(QStringLiteral("declare_shell")).value(0).args.value(0).toString(), QStringLiteral("s1"));
}

void TestIntentsModuleHost::basecampsOwnRequestGoesThroughTheModule()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QVariantMap got;
    QVERIFY(asks(host, QStringLiteral("wallet.send"), {{QStringLiteral("to"), QStringLiteral("x")}},
                              [&](const QVariantMap& envelope) { got = envelope; }));
    const QList<Sent> sent = m.calls(QStringLiteral("shell_request"));
    QCOMPARE(sent.size(), 1);
    QCOMPARE(sent[0].args.value(1).toString(), QStringLiteral("wallet.send"));
    QCOMPARE(QJsonDocument::fromJson(sent[0].args.value(2).toString().toUtf8()).object()
                 .value(QStringLiteral("to")).toString(), QStringLiteral("x"));
    // The shell's own request carries no link flag: no link goes out under the shell's name (F1).
    QCOMPARE(sent[0].args.size(), 3);

    // Its result comes back as a work item, to whoever asked.
    m.work.append(item("result", "w1", {{QStringLiteral("handle"), QStringLiteral("h1")},
                                        {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), false},
                                                                               {QStringLiteral("error"), QStringLiteral("cancelled")}}}}));
    host.pullWork();
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("cancelled"));
}

void TestIntentsModuleHost::basecampsOwnSingleOptionChoiceIsAnsweredWithoutADialog()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    QSignalSpy shown(&host, &IntentsModuleHost::chooserRequested);
    makeReady(host);
    const QJsonObject pm{{QStringLiteral("module"), QStringLiteral("package_manager_ui_backend")}};
    const QJsonArray one{pm};
    const QJsonArray two{pm, QJsonObject{{QStringLiteral("module"), QStringLiteral("other_ui_backend")}}};

    m.work.append(item("choose", "own", {{QStringLiteral("requester"), QStringLiteral("main_ui")},
                                         {QStringLiteral("providers"), one}}));
    host.pullWork();
    QCOMPARE(shown.count(), 0);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("action")).toString(), QStringLiteral("choose"));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("provider")).toString(), QStringLiteral("package_manager_ui_backend"));

    // A link is always shown, and so is a real choice.
    m.work.append(item("choose", "link", {{QStringLiteral("requester"), QStringLiteral("logos_link")},
                                          {QStringLiteral("providers"), one}}));
    m.work.append(item("choose", "both", {{QStringLiteral("requester"), QStringLiteral("main_ui")},
                                          {QStringLiteral("providers"), two}}));
    host.pullWork();
    QCOMPARE(shown.count(), 2);
}

// The welcome page's Install of an app goes to App Manager, with another app
// offering apps.install too; anyone else's request, and another intent, still
// ask.
void TestIntentsModuleHost::basecampsOwnChoiceGoesToItsDefaultApp()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    QSignalSpy shown(&host, &IntentsModuleHost::chooserRequested);
    host.setDefaultProvider([](const QString& intent) {
        return intent == QStringLiteral("apps.install") ? QStringLiteral("app_manager_ui_backend")
                                                        : QString();
    });
    makeReady(host);
    const QJsonArray both{QJsonObject{{QStringLiteral("module"), QStringLiteral("app_store_backend")}},
                          QJsonObject{{QStringLiteral("module"), QStringLiteral("app_manager_ui_backend")}}};
    const auto choose = [&](const char* id, const char* requester, const char* intent) {
        return item("choose", id, {{QStringLiteral("requester"), QLatin1String(requester)},
                                   {QStringLiteral("intent"), QLatin1String(intent)},
                                   {QStringLiteral("providers"), both}});
    };

    m.work.append(choose("own", "main_ui", "apps.install"));
    host.pullWork();
    QCOMPARE(shown.count(), 0);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("action")).toString(), QStringLiteral("choose"));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("provider")).toString(), QStringLiteral("app_manager_ui_backend"));

    m.work.append(choose("wallet", "wallet_backend", "apps.install"));
    m.work.append(choose("link", "logos_link", "apps.install"));
    m.work.append(choose("show", "main_ui", "packages.show"));
    host.pullWork();
    QCOMPARE(shown.count(), 3);
}

// As a pick in the chooser: answered once the app's backend is up.
void TestIntentsModuleHost::basecampsOwnSingleOptionChoiceStartsTheAppFirst()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAppOfModule(appOfBackend);
    makeReady(host);
    m.work.append(item("choose", "own", {
        {QStringLiteral("requester"), QStringLiteral("main_ui")},
        {QStringLiteral("providers"),
         QJsonArray{QJsonObject{{QStringLiteral("module"), QStringLiteral("package_manager_ui_backend")}}}}}));
    host.pullWork();
    QCOMPARE(p.ensured, QStringList{QStringLiteral("package_manager_ui")});
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());

    host.registerBackend(QStringLiteral("package_manager_ui"), QStringLiteral("package_manager_ui_backend"));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("provider")).toString(), QStringLiteral("package_manager_ui_backend"));
}

void TestIntentsModuleHost::aRestartFailsBasecampsOwnRequestsInFlight()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QVariantMap got;
    QVERIFY(asks(host, QStringLiteral("packages.show"), {},
                              [&](const QVariantMap& envelope) { got = envelope; }));
    m.restart();
    host.restarted();
    QCOMPARE(got.value(QStringLiteral("ok")).toBool(), false);
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
}

// The catalogue stays in Basecamp: the module names the intent, the shell finds candidates.
void TestIntentsModuleHost::anInstallOfferNamesTheIntent()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QSignalSpy offered(&host, &IntentsModuleHost::installOffered);
    m.work.append(item("offer_install", "o1", QJsonObject{{QStringLiteral("intent"), QStringLiteral("share.text")}}));
    host.pullWork();
    QCOMPARE(offered.size(), 1);
    QCOMPARE(offered[0].value(0).toString(), QStringLiteral("share.text"));
}

// The module knows modules: an app's backend coming and going is Basecamp's.
void TestIntentsModuleHost::whichAppABackendIsStaysInBasecamp()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    QVERIFY(claimNow(host));
    host.registerBackend(QStringLiteral("wallet"), QStringLiteral("wallet_backend"));
    host.appReady(QStringLiteral("wallet"));
    host.unregisterBackend(QStringLiteral("wallet"));
    QCOMPARE(m.methods(), QStringList{QStringLiteral("claim")});
}

void TestIntentsModuleHost::nothingIsSentBeforeTheClaim()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setInstalled(QJsonArray());
    host.declareShell(QJsonObject());
    host.pullWork();
    QVERIFY(!asks(host, QStringLiteral("packages.show"), {}));
    QVERIFY(m.sent.isEmpty());
}

// For development: every request pops up.
void TestIntentsModuleHost::immediateOpensEveryRequest()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("immediate"));
    makeReady(host);
    m.work.append(pending("w1"));
    m.work.append(pending("w2", QStringLiteral("chain_module")));
    host.pullWork();
    QCOMPARE(m.opened(), (QStringList{QStringLiteral("w1"), QStringLiteral("w2")}));
}

void TestIntentsModuleHost::interactiveLeavesARequestWithNoClickPending()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    backendsUp(host);

    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
}

void TestIntentsModuleHost::aClickInTheAppsScreenOpensItsBackendsNextRequest()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    backendsUp(host);

    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w1"));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});

    QTest::keyClick(&view, Qt::Key_Return);
    m.work.append(pending("w2"));
    host.pullWork();
    QCOMPARE(m.opened(), (QStringList{QStringLiteral("w1"), QStringLiteral("w2")}));
}

void TestIntentsModuleHost::oneClickOpensOneRequest()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    backendsUp(host);

    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w1"));
    m.work.append(pending("w2"));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});

    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w3"));
    host.pullWork();
    QCOMPARE(m.opened(), (QStringList{QStringLiteral("w1"), QStringLiteral("w3")}));
}

void TestIntentsModuleHost::aStaleClickOpensNothing()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    host.setInputWindowMs(20);
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    backendsUp(host);

    QTest::mousePress(&view, Qt::LeftButton);
    QTest::qWait(60);
    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
}

void TestIntentsModuleHost::aClickInAnotherAppOpensNothingHere()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    QWidget wallet, signer;
    host.watchView(QStringLiteral("wallet"), &wallet);
    host.watchView(QStringLiteral("signer"), &signer);
    backendsUp(host);

    QTest::mousePress(&signer, Qt::LeftButton);
    m.work.append(pending("w1"));
    m.work.append(pending("w2", QStringLiteral("signer_backend")));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w2")});
}

void TestIntentsModuleHost::aModuleWithNoScreenIsNotOpenedByAClick()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    host.setAppOfModule(appOfBackend);
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);

    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w1", QStringLiteral("chain_module")));
    m.work.append(pending("w2"));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w2")});
}

void TestIntentsModuleHost::synthesizedInputCountsOnlyWhenAllowed()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    backendsUp(host);

    sentClick(&view);
    m.work.append(pending("w1"));
    host.pullWork();

    // QTest's events are marked spontaneous, like the window system's.
    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w2"));
    host.pullWork();

    host.setAcceptSynthesizedInput(true);
    sentClick(&view);
    m.work.append(pending("w3"));
    host.pullWork();
    QCOMPARE(m.opened(), (QStringList{QStringLiteral("w2"), QStringLiteral("w3")}));
}

// A click from before the backend stopped is not for the one that came up after.
void TestIntentsModuleHost::aStoppedBackendLosesItsClick()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    backendsUp(host);

    QTest::mousePress(&view, Qt::LeftButton);
    host.unregisterBackend(QStringLiteral("wallet"));
    host.registerBackend(QStringLiteral("wallet"), QStringLiteral("wallet_backend"));
    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
}

// A hot reload replaces the widget: the new one counts after the old one goes.
void TestIntentsModuleHost::aRebuiltViewKeepsOpeningRequests()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    auto* first = new QWidget;
    QWidget second;
    host.watchView(QStringLiteral("wallet"), first);
    host.watchView(QStringLiteral("wallet"), &second);
    delete first;
    backendsUp(host);

    QTest::mousePress(&second, Qt::LeftButton);
    m.work.append(pending("w1"));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});
}

void TestIntentsModuleHost::aChoiceReachesTheShellAndItsAnswerTheModule()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QSignalSpy shown(&host, &IntentsModuleHost::chooserRequested);

    m.work.append(item("choose", "w1", {
        {QStringLiteral("intent"), QStringLiteral("signing.approve")},
        {QStringLiteral("requester"), QStringLiteral("wallet")},
        {QStringLiteral("providers"), QJsonArray{QJsonObject{
             {QStringLiteral("module"), QStringLiteral("signer")},
             {QStringLiteral("displayName"), QStringLiteral("Signer")},
             {QStringLiteral("iconSource"), QString()}}}}}));
    host.pullWork();

    QCOMPARE(shown.size(), 1);
    QCOMPARE(shown[0][0].toString(), QStringLiteral("w1"));
    QCOMPARE(shown[0][2].toString(), QStringLiteral("wallet"));
    const QVariantMap provider = shown[0][3].toList().value(0).toMap();
    QCOMPARE(provider.value(QStringLiteral("moduleName")).toString(), QStringLiteral("signer"));
    QCOMPARE(provider.value(QStringLiteral("displayName")).toString(), QStringLiteral("Signer"));
    QVERIFY(host.ownsChoice(QStringLiteral("w1")));

    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    const QList<Sent> answers = m.calls(QStringLiteral("answer"));
    QCOMPARE(answers.size(), 1);
    QCOMPARE(answers[0].args[1].toString(), QStringLiteral("w1"));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("action")).toString(), QStringLiteral("choose"));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("provider")).toString(), QStringLiteral("signer"));
}

void TestIntentsModuleHost::aChoiceIsAnsweredOnce()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    m.work.append(item("choose", "w1"));
    host.pullWork();

    host.cancelChoice(QStringLiteral("w1"));
    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    host.choose(QStringLiteral("unknown"), QStringLiteral("signer"));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("action")).toString(), QStringLiteral("cancel"));
    QVERIFY(!host.ownsChoice(QStringLiteral("w1")));
}

void TestIntentsModuleHost::aDismissedChoiceCloses()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QSignalSpy dismissed(&host, &IntentsModuleHost::chooserDismissed);
    m.work.append(item("choose", "w1"));
    host.pullWork();
    m.work.append(item("dismiss", "w2", {{QStringLiteral("work"), QStringLiteral("w1")}}));
    host.pullWork();

    QCOMPARE(dismissed.size(), 1);
    QCOMPARE(dismissed[0][0].toString(), QStringLiteral("w1"));
    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
}

// The person sees and picks apps; the module hears their backends.
void TestIntentsModuleHost::anAppsBackendIsShownAndPickedAsItsApp()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("wallet"), QStringLiteral("signer")};
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    makeReady(host);
    backendsUp(host);
    QSignalSpy shown(&host, &IntentsModuleHost::chooserRequested);

    m.work.append(item("choose", "w1", {
        {QStringLiteral("intent"), QStringLiteral("signing.approve")},
        {QStringLiteral("requester"), QStringLiteral("wallet_backend")},
        {QStringLiteral("providers"), QJsonArray{
             QJsonObject{{QStringLiteral("module"), QStringLiteral("signer_backend")}},
             QJsonObject{{QStringLiteral("module"), QStringLiteral("cli_signer")}}}}}));
    host.pullWork();

    QCOMPARE(shown.size(), 1);
    QCOMPARE(shown[0][2].toString(), QStringLiteral("wallet"));
    const QVariantList providers = shown[0][3].toList();
    QCOMPARE(providers.value(0).toMap().value(QStringLiteral("moduleName")).toString(), QStringLiteral("signer"));
    QCOMPARE(providers.value(1).toMap().value(QStringLiteral("moduleName")).toString(), QStringLiteral("cli_signer"));

    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("provider")).toString(), QStringLiteral("signer_backend"));
}

// A core module the person chose is started before the module delivers to it.
void TestIntentsModuleHost::aChosenProviderIsStartedBeforeTheAnswer()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QString started;
    std::function<void()> finish;
    host.setProviderStarter([&](const QString& provider, std::function<void()> done) {
        started = provider;
        finish = std::move(done);
    });
    m.work.append(item("choose", "w1", {{QStringLiteral("providers"), QJsonArray{QJsonObject{
                                            {QStringLiteral("module"), QStringLiteral("echo_provider")}}}}}));
    host.pullWork();

    host.choose(QStringLiteral("w1"), QStringLiteral("echo_provider"));
    QCOMPARE(started, QStringLiteral("echo_provider"));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
    finish();
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("provider")).toString(), QStringLiteral("echo_provider"));
}

// A name the chooser didn't offer is no pick: nothing starts, and the request
// is cancelled rather than left waiting for an answer the module would refuse.
void TestIntentsModuleHost::aPickItDidNotOfferStartsNothing()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAppOfModule(&appOfBackend);
    makeReady(host);
    QStringList started;
    host.setProviderStarter([&](const QString& provider, std::function<void()> done) {
        started << provider;
        done();
    });
    m.work.append(chooseSigner("w1"));
    host.pullWork();

    host.choose(QStringLiteral("w1"), QStringLiteral("chain_module"));
    QVERIFY(started.isEmpty());
    QVERIFY(p.ensured.isEmpty());
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("action")).toString(), QStringLiteral("cancel"));
    QVERIFY(!host.ownsChoice(QStringLiteral("w1")));
}

// An app's backend starts with its app: the pick waits for it to register.
void TestIntentsModuleHost::aChosenAppIsAnsweredOnceItsBackendIsUp()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAppOfModule(appOfBackend);
    QStringList starterAsked;
    host.setProviderStarter([&](const QString& provider, std::function<void()> done) {
        starterAsked << provider;
        done();
    });
    makeReady(host);
    QSignalSpy shown(&host, &IntentsModuleHost::chooserRequested);

    m.work.append(chooseSigner("w1"));
    host.pullWork();
    QCOMPARE(shown[0][3].toList().value(0).toMap().value(QStringLiteral("moduleName")).toString(),
             QStringLiteral("signer"));
    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    QCOMPARE(p.ensured, QStringList{QStringLiteral("signer")});
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());

    host.registerBackend(QStringLiteral("signer"), QStringLiteral("signer_backend"));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("provider")).toString(), QStringLiteral("signer_backend"));
    p.loaded.insert(QStringLiteral("signer"));
    host.appReady(QStringLiteral("signer"));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);

    // Running already: answered at once.
    m.work.append(chooseSigner("w2"));
    host.pullWork();
    host.choose(QStringLiteral("w2"), QStringLiteral("signer"));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 2);
    QCOMPARE(p.ensured.size(), 1);
    QVERIFY(starterAsked.isEmpty());
}

// Answered all the same: delivering to a backend that isn't running fails as
// `unavailable` in the module, which is the truth.
void TestIntentsModuleHost::aChosenAppThatCannotProvideIsAnsweredAnyway()
{
    struct Case {
        const char* name;
        bool loaded;
        std::function<void(IntentsModuleHost&)> then;
    };
    const QList<Case> cases = {
        {"up already, with no backend", true, [](IntentsModuleHost&) {}},
        {"came up with no backend", false, [](IntentsModuleHost& h) { h.appReady(QStringLiteral("signer")); }},
        {"did not load", false, [](IntentsModuleHost& h) { h.appLoadFailed(QStringLiteral("signer")); }},
    };
    for (const Case& c : cases) {
        FakeModule m;
        FakePresenter p;
        if (c.loaded) p.loaded = {QStringLiteral("signer")};
        IntentsModuleHost host(m.call());
        host.setPresenter(&p);
        host.setAppOfModule(appOfBackend);
        makeReady(host);
        m.work.append(chooseSigner("w1"));
        host.pullWork();

        host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
        c.then(host);
        QVERIFY2(m.calls(QStringLiteral("answer")).size() == 1, c.name);
        QVERIFY2(m.lastAnswer().value(QStringLiteral("provider")).toString() == QStringLiteral("signer_backend"),
                 c.name);
        QVERIFY2(p.ensured.size() == (c.loaded ? 0 : 1), c.name);
    }
}

// Closing an app takes its backend with it: a pick starts the app again.
void TestIntentsModuleHost::aClosedAppIsStartedAgainWhenPicked()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("signer")};
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAppOfModule(appOfBackend);
    makeReady(host);
    host.registerBackend(QStringLiteral("signer"), QStringLiteral("signer_backend"));
    p.loaded.clear();

    m.work.append(chooseSigner("w1"));
    host.pullWork();
    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    QCOMPARE(p.ensured, QStringList{QStringLiteral("signer")});
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());

    host.registerBackend(QStringLiteral("signer"), QStringLiteral("signer_backend"));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
}

void TestIntentsModuleHost::picksOfOneAppShareItsStart()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAppOfModule(appOfBackend);
    makeReady(host);
    m.work.append(chooseSigner("w1"));
    m.work.append(chooseSigner("w2"));
    host.pullWork();

    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    host.choose(QStringLiteral("w2"), QStringLiteral("signer"));
    QCOMPARE(p.ensured, QStringList{QStringLiteral("signer")});
    host.registerBackend(QStringLiteral("signer"), QStringLiteral("signer_backend"));
    QStringList answered;
    for (const Sent& s : m.calls(QStringLiteral("answer"))) answered << s.args.value(1).toString();
    QCOMPARE(answered, (QStringList{QStringLiteral("w1"), QStringLiteral("w2")}));
}

void TestIntentsModuleHost::aPickStopsWaitingForAnAppThatNeverComes()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAppOfModule(appOfBackend);
    host.setStartTimeoutMs(20);
    makeReady(host);
    m.work.append(chooseSigner("w1"));
    host.pullWork();

    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(m.calls(QStringLiteral("answer")).size(), 1, 1000);
    host.registerBackend(QStringLiteral("signer"), QStringLiteral("signer_backend"));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
}

// The pick was the old instance's: the new one is not answered for it.
void TestIntentsModuleHost::aRestartDropsPicksWaitingForAnApp()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAppOfModule(appOfBackend);
    makeReady(host);
    m.work.append(chooseSigner("w1"));
    host.pullWork();
    host.choose(QStringLiteral("w1"), QStringLiteral("signer"));

    m.restart();
    host.restarted();
    host.registerBackend(QStringLiteral("signer"), QStringLiteral("signer_backend"));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
}

void TestIntentsModuleHost::presentRaisesTheBackendsApp()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    makeReady(host);
    backendsUp(host);
    m.work.append(present("d1"));
    host.pullWork();
    QCOMPARE(p.presented, QStringList{QStringLiteral("signer")});
}

// A terminal or a headless module answered: nobody was taken anywhere, or back.
void TestIntentsModuleHost::presentForAModuleWithNoScreenRaisesNothing()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("wallet")};
    p.frontmost = QStringLiteral("wallet");
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setReturnDwellFloorMs(0);
    makeReady(host);
    backendsUp(host);
    m.work.append(present("d1", QStringLiteral("cli_signer")));
    m.work.append(completed("d1", {{QStringLiteral("provider"), QStringLiteral("cli_signer")}}));
    host.pullWork();
    QVERIFY(p.presented.isEmpty());
}

// PackageCoordinator knows the app, not its backend: the confirmations are Package Manager's.
// intents_module's own `pending_intent` record (list_pending_intents), as next_work maps it.
QJsonObject pendingConfirm(const char* handle, const char* kind = "confirm-install",
                           const char* intent = "basecamp.confirm_install")
{
    return QJsonObject{{QStringLiteral("handle"), QLatin1String(handle)},
                       {QStringLiteral("intent"), QLatin1String(intent)},
                       {QStringLiteral("kind"), QLatin1String(kind)},
                       {QStringLiteral("requester"), QStringLiteral("package_manager_ui_backend")},
                       {QStringLiteral("candidate_providers"), QJsonArray()},
                       {QStringLiteral("created_ms"), 1},
                       {QStringLiteral("package_name"), QStringLiteral("chat_ui")},
                       {QStringLiteral("version"), QStringLiteral("1.2.0")},
                       {QStringLiteral("signer_kid"), QStringLiteral("claimed-by-the-requester")},
                       {QStringLiteral("summary"), QStringLiteral("trust me")}};
}

void TestIntentsModuleHost::aModuleConfirmationGoesToTheSheetOnce()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    host.registerBackend(QStringLiteral("package_manager_ui"), QStringLiteral("package_manager_ui_backend"));
    QList<QStringList> got;
    QVariantMap gotParams;
    host.setShellProvider([&](const QString& id, const QString& intent, const QVariantMap& params,
                              const QString& requester) {
        got.append({id, intent, requester});
        gotParams = params;
        return 1;
    });
    // The module lists it on every pull until it is answered: one sheet.
    for (int i = 0; i < 3; ++i) {
        m.work = QJsonArray{pendingConfirm("h1")};
        host.pullWork();
    }
    QCOMPARE(got.size(), 1);
    QCOMPARE(got.first(), (QStringList{QStringLiteral("h1"), QStringLiteral("basecamp.confirm_install"),
                                       QStringLiteral("package_manager_ui")}));
    QCOMPARE(gotParams.value(QStringLiteral("name")).toString(), QStringLiteral("chat_ui"));
    QCOMPARE(gotParams.value(QStringLiteral("version")).toString(), QStringLiteral("1.2.0"));
    // The requester's own claims about the package never reach the sheet.
    QVERIFY(!gotParams.contains(QStringLiteral("signer_kid")) && !gotParams.contains(QStringLiteral("signerKid")));
    QVERIFY(!gotParams.contains(QStringLiteral("summary")));
    QVERIFY(host.ownsShellDelivery(QStringLiteral("h1")));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());

    QVERIFY(host.respondShell(QStringLiteral("h1"), false, QVariant(), QStringLiteral("cancelled")));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.calls(QStringLiteral("answer")).first().args.value(1).toString(), QStringLiteral("h1"));
    // Answered, and still listed until the module settles it: no second sheet.
    m.work = QJsonArray{pendingConfirm("h1")};
    host.pullWork();
    QCOMPARE(got.size(), 1);
}

// Fable's F5 ruling: right before the shell carries out a delivery it lists the pending requests
// once, and goes on only if the handle is still there. Planted control: still listed, it goes on.
void TestIntentsModuleHost::aDeliveryIsCarriedOutOnlyWhileStillListed()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 1; });
    QStringList ended;
    connect(&host, &IntentsModuleHost::shellDeliveryEnded, this, [&](const QString& id) { ended << id; });
    m.work = QJsonArray{pendingConfirm("h1"), pendingConfirm("h2")};
    host.pullWork();
    QVERIFY(host.ownsShellDelivery(QStringLiteral("h1")) && host.ownsShellDelivery(QStringLiteral("h2")));

    using logos::lcn::PendingCheck;
    auto ask = [&host](const char* id) {
        std::optional<PendingCheck> got;
        host.stillPending(QLatin1String(id), [&got](PendingCheck c) { got = c; });
        return got;
    };
    // Listed: it goes on, and the listing is one call.
    const int before = m.calls(QStringLiteral("next_work")).size();
    m.work = QJsonArray{pendingConfirm("h1"), pendingConfirm("h2")};
    QVERIFY(ask("h1") == std::optional<PendingCheck>(PendingCheck::Listed));
    QCOMPARE(m.calls(QStringLiteral("next_work")).size(), before + 1);
    QVERIFY(ended.isEmpty());
    // A1 on 8d64782: a listing that fails is "could not tell", not "gone", and closes nothing.
    m.dropNextWork = 1;
    QVERIFY(ask("h1") == std::optional<PendingCheck>(PendingCheck::Unknown));
    QVERIFY(host.ownsShellDelivery(QStringLiteral("h1")));
    QVERIFY(ended.isEmpty());
    // Cancelled or expired meanwhile: gone, and its sheet closes.
    m.work = QJsonArray{pendingConfirm("h2")};
    QVERIFY(ask("h1") == std::optional<PendingCheck>(PendingCheck::Gone));
    QCOMPARE(ended, QStringList{QStringLiteral("h1")});
    QVERIFY(!host.ownsShellDelivery(QStringLiteral("h1")));
    // A delivery that ended already is gone, and not asked about.
    const int calls = m.calls(QStringLiteral("next_work")).size();
    QVERIFY(ask("h1") == std::optional<PendingCheck>(PendingCheck::Gone));
    QCOMPARE(m.calls(QStringLiteral("next_work")).size(), calls);
}

void TestIntentsModuleHost::aConfirmationThatLeavesTheListClosesItsSheet()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    int delivered = 0;
    host.setShellProvider([&](const QString&, const QString&, const QVariantMap&, const QString&) {
        ++delivered;
        return 1;
    });
    QSignalSpy ended(&host, &IntentsModuleHost::shellDeliveryEnded);
    m.work = QJsonArray{pendingConfirm("h1"), pendingConfirm("h2", "confirm-uninstall", "basecamp.confirm_uninstall")};
    host.pullWork();
    QCOMPARE(delivered, 2);
    // h1 expired (or its requester cancelled it): gone from the list, its sheet goes; h2 stays.
    m.work = QJsonArray{pendingConfirm("h2", "confirm-uninstall", "basecamp.confirm_uninstall")};
    host.pullWork();
    QCOMPARE(ended.size(), 1);
    QCOMPARE(ended.first().first().toString(), QStringLiteral("h1"));
    QVERIFY(!host.ownsShellDelivery(QStringLiteral("h1")));
    QVERIFY(host.ownsShellDelivery(QStringLiteral("h2")));
    // Too late to answer it: nothing is sent.
    QVERIFY(!host.respondShell(QStringLiteral("h1"), true, QVariant(), QString()));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
    // One answered and then settled leaves quietly.
    QVERIFY(host.respondShell(QStringLiteral("h2"), true, QVariant(), QString()));
    m.work = QJsonArray();
    host.pullWork();
    QCOMPARE(ended.size(), 1);
    QCOMPARE(delivered, 2);
}

void TestIntentsModuleHost::aConfirmationRecordThatDoesNotMatchItsKindIsRefused()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    int delivered = 0;
    host.setShellProvider([&](const QString&, const QString&, const QVariantMap&, const QString&) {
        ++delivered;
        return 1;
    });
    m.work = QJsonArray{pendingConfirm("h1", "confirm-uninstall", "basecamp.confirm_install")};
    host.pullWork();
    QCOMPARE(delivered, 0);
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("ok")).toBool(true), false);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("error")).toString(), QStringLiteral("bad_request"));
}

void TestIntentsModuleHost::theAnswerCarriesResultOrErrorForRespondIntent()
{
    using logos::intents::respondIntentParams;
    // Approved with data: result_cbor, no error.
    const QVariantMap ok = respondIntentParams(
        QStringLiteral("h1"),
        QJsonObject{{QStringLiteral("action"), QStringLiteral("respond")},
                    {QStringLiteral("ok"), true},
                    {QStringLiteral("data"), QJsonObject{{QStringLiteral("instance"), QStringLiteral("m-1")}}}});
    QCOMPARE(ok.value(QStringLiteral("handle")).toString(), QStringLiteral("h1"));
    QCOMPARE(ok.value(QStringLiteral("approved")).toBool(), true);
    QVERIFY(ok.value(QStringLiteral("result_cbor")).typeId() == QMetaType::QByteArray);
    QVERIFY(!ok.value(QStringLiteral("result_cbor")).toByteArray().isEmpty());
    QVERIFY(!ok.contains(QStringLiteral("error_code")));
    // A denial is the module's `cancelled` (recorded as denied), with no message.
    const QVariantMap denied = respondIntentParams(
        QStringLiteral("h2"), QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("cancelled")}});
    QCOMPARE(denied.value(QStringLiteral("approved")).toBool(), false);
    QCOMPARE(denied.value(QStringLiteral("error_code")).toString(), QStringLiteral("cancelled"));
    QVERIFY(!denied.contains(QStringLiteral("error_message")) && !denied.contains(QStringLiteral("result_cbor")));
    // Any other text is a `failed` that says it, clipped to the module's 256.
    const QString longWhy(300, QLatin1Char('x'));
    const QVariantMap failed = respondIntentParams(
        QStringLiteral("h3"), QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), longWhy}});
    QCOMPARE(failed.value(QStringLiteral("error_code")).toString(), QStringLiteral("failed"));
    QCOMPARE(failed.value(QStringLiteral("error_message")).toString().size(), 256);
    QCOMPARE(logos::intents::intentsErrorOf(QStringLiteral("bad_request")).code, QStringLiteral("bad-request"));
    QCOMPARE(logos::intents::intentsErrorOf(QStringLiteral("unavailable")).code, QStringLiteral("unavailable"));
    QCOMPARE(logos::intents::intentsErrorOf(QStringLiteral("busy")).code, QStringLiteral("failed"));
}

// A `general` record as the adapter passes it on (PresenterAnswer.h's pendingItemJson).
QJsonObject pendingGeneral(const char* handle, const QJsonArray& providers,
                           const QJsonObject& params = QJsonObject{{QStringLiteral("app"), QStringLiteral("chat_ui")}})
{
    return QJsonObject{{QStringLiteral("handle"), QLatin1String(handle)},
                       {QStringLiteral("intent"), QStringLiteral("basecamp.apps.launch")},
                       {QStringLiteral("kind"), QStringLiteral("general")},
                       {QStringLiteral("requester"), QStringLiteral("app_manager_ui_backend")},
                       {QStringLiteral("candidate_providers"), providers},
                       {QStringLiteral("created_ms"), 1},
                       {QStringLiteral("params"), params}};
}

void TestIntentsModuleHost::aGeneralRequestForTheShellGoesToItsHandlersOnce()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QCOMPARE(host.presenterId(), QStringLiteral("basecamp_shell"));
    host.registerBackend(QStringLiteral("app_manager_ui"), QStringLiteral("app_manager_ui_backend"));
    QList<QStringList> got;
    QVariantMap gotParams;
    host.setShellProvider([&](const QString& id, const QString& intent, const QVariantMap& params,
                              const QString& requester) {
        got.append({id, intent, requester});
        gotParams = params;
        return 1;
    });
    // Listed until answered: delivered once. One for another provider is that provider's: the
    // shell leaves it alone.
    for (int i = 0; i < 3; ++i) {
        m.work = QJsonArray{pendingGeneral("g1", QJsonArray{QStringLiteral("basecamp_shell")}),
                            pendingGeneral("g2", QJsonArray{QStringLiteral("wallet_backend")})};
        host.pullWork();
    }
    QCOMPARE(got.size(), 1);
    QCOMPARE(got.first(), (QStringList{QStringLiteral("g1"), QStringLiteral("basecamp.apps.launch"),
                                       QStringLiteral("app_manager_ui")}));
    QCOMPARE(gotParams.value(QStringLiteral("app")).toString(), QStringLiteral("chat_ui"));
    QVERIFY(host.ownsShellDelivery(QStringLiteral("g1")));
    QVERIFY(!host.ownsShellDelivery(QStringLiteral("g2")));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
    QVERIFY(host.respondShell(QStringLiteral("g1"), true, QVariantMap{{QStringLiteral("launched"), true}}, QString()));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("ok")).toBool(), true);
}

void TestIntentsModuleHost::aGeneralRequestThatLeavesTheListClosesItsDelivery()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 1; });
    QSignalSpy ended(&host, &IntentsModuleHost::shellDeliveryEnded);
    m.work = QJsonArray{pendingGeneral("g1", QJsonArray{QStringLiteral("basecamp_shell")})};
    host.pullWork();
    QVERIFY(host.ownsShellDelivery(QStringLiteral("g1")));
    // Its requester cancelled it.
    m.work = QJsonArray();
    host.pullWork();
    QCOMPARE(ended.size(), 1);
    QVERIFY(!host.ownsShellDelivery(QStringLiteral("g1")));
    QVERIFY(!host.respondShell(QStringLiteral("g1"), true, QVariant(), QString()));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
}

void TestIntentsModuleHost::aGeneralRequestWithUnreadableParamsIsRefused()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    int delivered = 0;
    host.setShellProvider([&](const QString&, const QString&, const QVariantMap&, const QString&) {
        ++delivered;
        return 1;
    });
    QJsonObject rec = pendingGeneral("g1", QJsonArray{QStringLiteral("basecamp_shell")});
    rec.remove(QStringLiteral("params"));
    rec.insert(QStringLiteral("params_invalid"), true);
    m.work = QJsonArray{rec};
    host.pullWork();
    QCOMPARE(delivered, 0);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("error")).toString(), QStringLiteral("bad_request"));
}

void TestIntentsModuleHost::aConfirmationCarriesItsSource()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QVariantMap gotParams;
    host.setShellProvider([&](const QString&, const QString&, const QVariantMap& params, const QString&) {
        gotParams = params;
        return 1;
    });
    QJsonObject rec = pendingConfirm("h1");
    const QJsonObject source{{QStringLiteral("kind"), QStringLiteral("lgx")},
                             {QStringLiteral("storage"), QStringLiteral("local")},
                             {QStringLiteral("object"), QStringLiteral("00ff10")}};
    rec.insert(QStringLiteral("source"), source);
    m.work = QJsonArray{rec};
    host.pullWork();
    // As the module checked it, for the sheet and the install (StoreOrder's sourceFromJson).
    QCOMPARE(QJsonObject::fromVariantMap(gotParams.value(QStringLiteral("source")).toMap()), source);
}

// Fable's smaller point on 70b4d0a: cancel_intent was granted to the shell and never called. As
// Basecamp quits, its own requests still pending are cancelled in the module, each once, by handle and
// receipt. Planted control: one already resolved is not.
void TestIntentsModuleHost::theShellCancelsItsPendingRequestsAsItQuits()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    int heard = 0;
    QVERIFY(asks(host, QStringLiteral("apps.install"), {{QStringLiteral("name"), QStringLiteral("chat_ui")}},
                 [&](const QVariantMap&) { ++heard; }));
    QVERIFY(asks(host, QStringLiteral("apps.search"), {{QStringLiteral("query"), QStringLiteral("x")}},
                 [&](const QVariantMap&) { ++heard; }));
    m.results.insert(QStringLiteral("h2"),
                     QJsonObject{{QStringLiteral("ok"), true},
                                 {QStringLiteral("state"), QStringLiteral("resolved")},
                                 {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), true}}}});
    host.checkShellRequests();
    QCOMPARE(heard, 1);
    QVERIFY(m.calls(QStringLiteral("cancel_request")).isEmpty());

    host.shutdown();
    const QList<Sent> cancelled = m.calls(QStringLiteral("cancel_request"));
    QCOMPARE(cancelled.size(), 1);
    QCOMPARE(cancelled.first().args, (QVariantList{QStringLiteral("h1"), QStringLiteral("r1")}));
    QCOMPARE(heard, 1);
    host.shutdown();
    QCOMPARE(m.calls(QStringLiteral("cancel_request")).size(), 1);
}

void TestIntentsModuleHost::basecampsOwnRequestGetsItsOutcomeFromGetIntentResult()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    int heard = 0;
    QVariantMap got;
    QVERIFY(asks(host, QStringLiteral("apps.install"), {{QStringLiteral("name"), QStringLiteral("chat_ui")}},
                 [&](const QVariantMap& envelope) {
                     ++heard;
                     got = envelope;
                 }));
    // Still pending: nobody hears anything yet.
    host.checkShellRequests();
    const QList<Sent> asked = m.calls(QStringLiteral("request_result"));
    QCOMPARE(asked.size(), 1);
    QCOMPARE(asked.first().args, (QVariantList{QStringLiteral("h1"), QStringLiteral("r1")}));
    QCOMPARE(heard, 0);
    // Resolved: its outcome, once.
    m.results.insert(QStringLiteral("h1"),
                     QJsonObject{{QStringLiteral("ok"), true},
                                 {QStringLiteral("state"), QStringLiteral("resolved")},
                                 {QStringLiteral("result"), QJsonObject{{QStringLiteral("ok"), false},
                                                                        {QStringLiteral("error"), QStringLiteral("unavailable")}}}});
    host.checkShellRequests();
    QCOMPARE(heard, 1);
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("unavailable"));
    host.checkShellRequests();
    QCOMPARE(m.calls(QStringLiteral("request_result")).size(), 2);
    QCOMPARE(heard, 1);

    // One the module no longer knows fails, once.
    QVERIFY(asks(host, QStringLiteral("apps.search"), {{QStringLiteral("query"), QStringLiteral("x")}},
                 [&](const QVariantMap& envelope) {
                     ++heard;
                     got = envelope;
                 }));
    m.results.insert(QStringLiteral("h2"), QJsonObject{{QStringLiteral("ok"), false},
                                                       {QStringLiteral("error"), QStringLiteral("failed")},
                                                       {QStringLiteral("gone"), true}});
    host.checkShellRequests();
    QCOMPARE(heard, 2);
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
}

void TestIntentsModuleHost::aRefusedOwnRequestKeepsItsCode()
{
    // The adapter's refusal ({ok: false, error}) reaches who asked with its code, so a link that
    // nothing installed publishes can still offer an install.
    IntentsModuleHost host([](const QString& method, const QVariantList& args, IntentsModuleHost::Reply done) {
        Q_UNUSED(args);
        QJsonObject r{{QStringLiteral("ok"), true}};
        if (method == QStringLiteral("claim")) {
            r[QStringLiteral("secret")] = QStringLiteral("s1");
            r[QStringLiteral("presenter_id")] = QStringLiteral("basecamp_shell");
        } else if (method == QStringLiteral("shell_request")) {
            r = QJsonObject{{QStringLiteral("ok"), false}, {QStringLiteral("error"), QStringLiteral("not_declared")}};
        } else if (method == QStringLiteral("next_work")) {
            r[QStringLiteral("items")] = QJsonArray();
        }
        done(QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Compact)));
    });
    makeReady(host);
    QVariantMap got;
    host.shellRequest(QStringLiteral("wallet.send"), {},
                      [&](const QVariantMap& envelope) { got = envelope; });
    QCOMPARE(got.value(QStringLiteral("ok"), true).toBool(), false);
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("not_declared"));
}

void TestIntentsModuleHost::pendingRecordsAndOutcomesCrossTheWire()
{
    using namespace logos::intents;
    const auto bytesOf = [](const QVariant& v) {
        const auto enc = logos::qt::CborVariantCodec::encodeFromVariant(v);
        return enc ? QByteArray(reinterpret_cast<const char*>(enc->data()), static_cast<qsizetype>(enc->size()))
                   : QByteArray();
    };
    // A record's params decode into `params`; the source's bytes become hex.
    QVariantMap rec{{QStringLiteral("handle"), QStringLiteral("h1")},
                    {QStringLiteral("kind"), QStringLiteral("general")},
                    {QStringLiteral("params_cbor"), bytesOf(QVariantMap{{QStringLiteral("app"), QStringLiteral("chat_ui")}})},
                    {QStringLiteral("source"),
                     QVariantMap{{QStringLiteral("kind"), QStringLiteral("lgx")},
                                 {QStringLiteral("storage"), QStringLiteral("local")},
                                 {QStringLiteral("object"), QByteArray::fromHex("00ff10")},
                                 {QStringLiteral("provenance_object"), QByteArray::fromHex("abcd")}}}};
    const QJsonObject j = pendingItemJson(rec);
    QVERIFY(!j.contains(QStringLiteral("params_cbor")));
    QCOMPARE(j.value(QStringLiteral("params")).toObject().value(QStringLiteral("app")).toString(), QStringLiteral("chat_ui"));
    QCOMPARE(j.value(QStringLiteral("source")).toObject().value(QStringLiteral("object")).toString(), QStringLiteral("00ff10"));
    QCOMPARE(j.value(QStringLiteral("source")).toObject().value(QStringLiteral("provenance_object")).toString(),
             QStringLiteral("abcd"));
    QVERIFY(!j.contains(QStringLiteral("params_invalid")));
    // Params that are not a map are not passed on.
    rec.insert(QStringLiteral("params_cbor"), bytesOf(QVariantList{1, 2}));
    QVERIFY(pendingItemJson(rec).value(QStringLiteral("params_invalid")).toBool());
    rec.insert(QStringLiteral("params_cbor"), QByteArray("\xff", 1));
    QVERIFY(pendingItemJson(rec).value(QStringLiteral("params_invalid")).toBool());
    // The module names a built-in by its present instance, the host by the first name. A former instance is not taken
    // for the built-in, and an app's name stays.
    const logos::builtin::InstanceNames names(
        {{"app_manager_ui_backend", "app_manager_ui_backend_g2", {{"app_manager_ui_backend", {}}}}});
    const QJsonArray rows = pendingItemsJson(
        {QVariantMap{{QStringLiteral("requester"), QStringLiteral("app_manager_ui_backend_g2")},
                     {QStringLiteral("provider"), QStringLiteral("wallet_backend")}},
         QVariantMap{{QStringLiteral("requester"), QStringLiteral("wallet_backend")}}}, names);
    QCOMPARE(rows.at(0).toObject().value(QStringLiteral("requester")).toString(), QStringLiteral("app_manager_ui_backend"));
    QCOMPARE(rows.at(0).toObject().value(QStringLiteral("provider")).toString(), QStringLiteral("wallet_backend"));
    QCOMPARE(rows.at(1).toObject().value(QStringLiteral("requester")).toString(), QStringLiteral("wallet_backend"));
    QVERIFY(!rows.at(1).toObject().contains(QStringLiteral("provider")));
    const QJsonObject handler{{QStringLiteral("name"), QStringLiteral("app_manager_ui_backend")}};
    QCOMPARE(registerHandlerParams(QStringLiteral("s"), handler, names).value(QStringLiteral("module_name")).toString(),
             QStringLiteral("app_manager_ui_backend_g2"));
    QCOMPARE(registerHandlerParams(QStringLiteral("s"), handler).value(QStringLiteral("module_name")).toString(),
             QStringLiteral("app_manager_ui_backend"));

    // invoke_intent: the params as CBOR, none when there are none.
    auto p = invokeIntentParams(QStringLiteral("apps.open"), {});
    QVERIFY(p.has_value());
    QVERIFY(!p->contains(QStringLiteral("params_cbor")));
    p = invokeIntentParams(QStringLiteral("apps.install"), {{QStringLiteral("name"), QStringLiteral("chat_ui")}});
    QVERIFY(p.has_value());
    QCOMPARE(p->value(QStringLiteral("intent")).toString(), QStringLiteral("apps.install"));
    QCOMPARE(p->value(QStringLiteral("params_cbor")).toByteArray(),
             bytesOf(QVariantMap{{QStringLiteral("name"), QStringLiteral("chat_ui")}}));
    // K3 (G1039): the shell's own request never carries `from_link`, even when its params name it;
    // a link's always does, and its params are bounded.
    const QVariantMap named{{QStringLiteral("from_link"), true}};
    p = invokeIntentParams(QStringLiteral("apps.install"), named);
    QVERIFY(p.has_value() && !p->contains(QStringLiteral("from_link")));
    p = invokeLinkParams(QStringLiteral("apps.install"), {});
    QVERIFY(p.has_value());
    QCOMPARE(p->value(QStringLiteral("from_link")).toBool(), true);
    QCOMPARE(p->value(QStringLiteral("intent")).toString(), QStringLiteral("apps.install"));
    const QString big(kLinkParamsMaxBytes, QLatin1Char('x'));
    QVERIFY(!invokeLinkParams(QStringLiteral("apps.install"), {{QStringLiteral("q"), big}}).has_value());
    QVERIFY(invokeLinkParams(QStringLiteral("apps.install"), {{QStringLiteral("q"), big.left(1000)}}).has_value());

    // get_intent_result: pending carries no result; a resolution its envelope.
    QVERIFY(!requestResultJson({{QStringLiteral("state"), QStringLiteral("pending")}}).contains(QStringLiteral("result")));
    QJsonObject r = requestResultJson(
        {{QStringLiteral("state"), QStringLiteral("resolved")},
         {QStringLiteral("outcome"),
          QVariantMap{{QStringLiteral("approved"), true},
                      {QStringLiteral("resolution"), QStringLiteral("approved")},
                      {QStringLiteral("result_cbor"), bytesOf(QVariantMap{{QStringLiteral("instance"), QStringLiteral("m-1")}})}}}});
    QCOMPARE(r.value(QStringLiteral("result")).toObject().value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(r.value(QStringLiteral("result")).toObject().value(QStringLiteral("data")).toObject()
                 .value(QStringLiteral("instance")).toString(), QStringLiteral("m-1"));
    r = requestResultJson({{QStringLiteral("state"), QStringLiteral("resolved")},
                           {QStringLiteral("outcome"), QVariantMap{{QStringLiteral("approved"), false},
                                                                   {QStringLiteral("resolution"), QStringLiteral("failed")},
                                                                   {QStringLiteral("error_code"), QStringLiteral("not-declared")}}}});
    QCOMPARE(r.value(QStringLiteral("result")).toObject().value(QStringLiteral("error")).toString(), QStringLiteral("not_declared"));
    QCOMPARE(shellErrorOf(QStringLiteral("cancelled")), QStringLiteral("cancelled"));
    QCOMPARE(shellErrorOf(QStringLiteral("unauthorised")), QStringLiteral("failed"));
    QCOMPARE(shellErrorOf(QStringLiteral("rate-limited")), QStringLiteral("failed"));
}

void TestIntentsModuleHost::theShellsOwnIntentGoesToTheShellProvider()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    host.registerBackend(QStringLiteral("package_manager_ui"), QStringLiteral("package_manager_ui_backend"));
    QStringList got;
    QVariantMap gotParams;
    host.setShellProvider([&](const QString& id, const QString& intent, const QVariantMap& params,
                              const QString& requester) {
        got = {id, intent, requester};
        gotParams = params;
        return 1;
    });
    m.work.append(item("deliver", "w1", {
        {QStringLiteral("intent"), QStringLiteral("basecamp.confirm_install")},
        {QStringLiteral("requester"), QStringLiteral("package_manager_ui_backend")},
        {QStringLiteral("params"), QJsonObject{{QStringLiteral("name"), QStringLiteral("chat_ui")}}}}));
    host.pullWork();

    QCOMPARE(got, (QStringList{QStringLiteral("w1"), QStringLiteral("basecamp.confirm_install"),
                               QStringLiteral("package_manager_ui")}));
    QCOMPARE(gotParams.value(QStringLiteral("name")).toString(), QStringLiteral("chat_ui"));
    QVERIFY(host.ownsShellDelivery(QStringLiteral("w1")));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());

    QVERIFY(host.respondShell(QStringLiteral("w1"), true,
                              QVariantMap{{QStringLiteral("plan"), QStringLiteral("p")}}, QString()));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("action")).toString(), QStringLiteral("respond"));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("ok")).toBool(), true);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("data")).toObject().value(QStringLiteral("plan")).toString(),
             QStringLiteral("p"));
    QVERIFY(!host.respondShell(QStringLiteral("w1"), false, QVariant(), QStringLiteral("cancelled")));
    QCOMPARE(m.calls(QStringLiteral("answer")).size(), 1);
}

void TestIntentsModuleHost::aShellIntentNobodyTakesIsUnavailable()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 0; });
    m.work.append(item("deliver", "w1", {{QStringLiteral("intent"), QStringLiteral("basecamp.settings.open")}}));
    host.pullWork();
    QCOMPARE(m.lastAnswer().value(QStringLiteral("action")).toString(), QStringLiteral("respond"));
    QCOMPARE(m.lastAnswer().value(QStringLiteral("ok")).toBool(), false);
    QCOMPARE(m.lastAnswer().value(QStringLiteral("error")).toString(), QStringLiteral("unavailable"));
    QVERIFY(!host.ownsShellDelivery(QStringLiteral("w1")));
}

// The request ended first (the requester cancelled, a deadline): the answer
// reports that nobody heard it, so a confirmation can fall back.
void TestIntentsModuleHost::aWithdrawnShellDeliveryIsNotAnswered()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 1; });
    m.work.append(item("deliver", "w1", {{QStringLiteral("intent"), QStringLiteral("basecamp.confirm_uninstall")}}));
    host.pullWork();
    m.work.append(item("dismiss", "w2", {{QStringLiteral("work"), QStringLiteral("w1")}}));
    host.pullWork();

    QVERIFY(!host.ownsShellDelivery(QStringLiteral("w1")));
    QVERIFY(!host.respondShell(QStringLiteral("w1"), true, QVariant(), QString()));
    QVERIFY(m.calls(QStringLiteral("answer")).isEmpty());
}

void TestIntentsModuleHost::anAnsweredRequestTakesThePersonBack()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("wallet"), QStringLiteral("signer")};
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setReturnDwellFloorMs(0);
    makeReady(host);
    backendsUp(host);
    m.work.append(present("d1"));
    m.work.append(completed("d1"));
    host.pullWork();
    QCOMPARE(p.presented, (QStringList{QStringLiteral("signer"), QStringLiteral("wallet")}));
}

void TestIntentsModuleHost::autoReturnKeepsItsGuards()
{
    struct Case {
        const char* name;
        std::function<void(FakePresenter&)> setup;
        QJsonObject done;
    };
    const QList<Case> cases = {
        {"a deadline", [](FakePresenter&) {}, completed("d1", {{QStringLiteral("by"), QStringLiteral("deadline")}})},
        {"a hand-off", [](FakePresenter&) {}, completed("d1", {{QStringLiteral("handoff"), true}})},
        {"moved on", [](FakePresenter& p) { p.frontmost = QStringLiteral("other"); }, completed("d1")},
        {"a dialog up", [](FakePresenter& p) { p.dialog = true; }, completed("d1")},
        {"requester gone", [](FakePresenter& p) { p.loaded.remove(QStringLiteral("wallet")); }, completed("d1")},
        {"a requester with no screen", [](FakePresenter&) {},
         completed("d1", {{QStringLiteral("requester"), QStringLiteral("chain_module")}})},
    };
    for (const Case& c : cases) {
        FakeModule m;
        FakePresenter p;
        p.loaded = {QStringLiteral("wallet"), QStringLiteral("signer")};
        IntentsModuleHost host(m.call());
        host.setPresenter(&p);
        host.setReturnDwellFloorMs(0);
        makeReady(host);
        backendsUp(host);
        m.work.append(present("d1"));
        host.pullWork();
        c.setup(p);
        m.work.append(c.done);
        host.pullWork();
        QVERIFY2(p.presented == QStringList{QStringLiteral("signer")}, c.name);
    }
}

void TestIntentsModuleHost::autoReturnWaitsOutTheDwellFloor()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("wallet"), QStringLiteral("signer")};
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setReturnDwellFloorMs(100);
    makeReady(host);
    backendsUp(host);

    m.work.append(present("d1"));
    m.work.append(completed("d1"));
    host.pullWork();
    QVERIFY(!p.presented.contains(QStringLiteral("wallet")));
    QTRY_VERIFY_WITH_TIMEOUT(p.presented.contains(QStringLiteral("wallet")), 1000);

    // Gone elsewhere during the floor: not owed a ride back.
    p.presented.clear();
    m.work.append(present("d2"));
    m.work.append(completed("d2"));
    host.pullWork();
    p.frontmost = QStringLiteral("other");
    QTest::qWait(200);
    QVERIFY(!p.presented.contains(QStringLiteral("wallet")));
}

void TestIntentsModuleHost::aBurstOfReturnsPausesThem()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("wallet"), QStringLiteral("signer")};
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setReturnDwellFloorMs(0);
    makeReady(host);
    backendsUp(host);
    const auto roundTrip = [&]() {
        m.work.append(present("d"));
        m.work.append(completed("d"));
        host.pullWork();
    };

    for (int i = 0; i < 7; ++i) roundTrip();
    QCOMPARE(p.presented.count(QStringLiteral("wallet")), 6);

    // Re-armed once things have been quiet for the cooldown.
    host.setReturnBreakerCooldownMs(0);
    roundTrip();
    QCOMPARE(p.presented.count(QStringLiteral("wallet")), 7);
}

void TestIntentsModuleHost::aRestartedModuleIsClaimedAndToldEverythingAgain()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    QSignalSpy dismissed(&host, &IntentsModuleHost::chooserDismissed);
    claimNow(host);
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")}}});
    backendsUp(host);
    m.work.append(item("choose", "w1"));
    host.pullWork();

    m.restart();
    m.sent.clear();
    qsizetype sentWhenClaimedAgain = -1;
    {
        LogWatch log(m);
        host.restarted();
        sentWhenClaimedAgain = log.sentWhenLogged(QStringLiteral("claimed again"));
    }

    QCOMPARE(m.methods(), (QStringList{QStringLiteral("next_work"), QStringLiteral("claim"),
                                      QStringLiteral("declare_shell"), QStringLiteral("set_installed"),
                                      QStringLiteral("next_work")}));
    QVERIFY(host.isClaimed());
    QCOMPARE(m.calls(QStringLiteral("set_installed"))[0].args.value(0).toString(), QStringLiteral("s2"));
    // Said only once the new instance knows what the old one did: whoever
    // waits for it may ask at once.
    QCOMPARE(sentWhenClaimedAgain, qsizetype(4));
    QCOMPARE(dismissed.size(), 1);
    QVERIFY(!host.ownsChoice(QStringLiteral("w1")));
}

// Apps' backends kept running through it.
void TestIntentsModuleHost::aRestartKeepsWhichAppEachBackendIs()
{
    FakeModule m;
    FakePresenter p;
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setAttention(QStringLiteral("interactive"));
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    backendsUp(host);

    m.restart();
    host.restarted();
    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w1"));
    m.work.append(present("d1"));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});
    QCOMPARE(p.presented, QStringList{QStringLiteral("signer")});
}

void TestIntentsModuleHost::aRestartThatWasNotOneKeepsTheClaim()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    m.work.append(item("choose", "w1"));
    m.sent.clear();
    host.restarted();
    QCOMPARE(m.methods(), QStringList{QStringLiteral("next_work")});
    QVERIFY(host.ownsChoice(QStringLiteral("w1")));
    QCOMPARE(m.claims, 1);
}

void TestIntentsModuleHost::aStoppedModuleIsLoadedAgainAtMostThreeTimes()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    claimNow(host);
    QVERIFY(!host.takeReload(/*moduleRunning=*/true));

    QVERIFY(host.takeReload(false));
    QVERIFY2(!host.takeReload(false), "a second reload while one is under way");
    m.restart();
    host.reloadFinished(true);
    QCOMPARE(m.claims, 2);

    QVERIFY(host.takeReload(false));
    host.reloadFinished(false);
    QVERIFY(host.takeReload(false));
    host.reloadFinished(false);
    QVERIFY2(!host.takeReload(false), "a fourth reload");
}

// Quitting stops every module: none of that is a crash to recover from.
void TestIntentsModuleHost::nothingIsLoadedAgainOnceShutdownBegan()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    claimNow(host);
    QVERIFY(host.takeReload(false));
    host.shutdown();
    m.restart();
    host.reloadFinished(true);
    QCOMPARE(m.claims, 1);
    QVERIFY(!host.takeReload(false));
}

// Past its last reload the module is off: what was open fails, and nothing is
// asked of a module that isn't there, so Basecamp's own requests fall back.
void TestIntentsModuleHost::pastTheLastReloadNothingIsAskedOfIt()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    for (int i = 0; i < 3; ++i) {
        QVERIFY(host.takeReload(false));
        m.restart();
        host.reloadFinished(true);
    }
    QVariantMap got;
    QVERIFY(asks(host, QStringLiteral("packages.show"), {},
                              [&](const QVariantMap& envelope) { got = envelope; }));
    QVERIFY(!host.takeReload(false));
    QVERIFY(!host.isClaimed());
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
    const qsizetype sent = m.sent.size();
    QVERIFY(!asks(host, QStringLiteral("packages.show"), {}));
    host.pullWork();
    QCOMPARE(m.sent.size(), sent);
}

// A reload that fails leaves no module either.
void TestIntentsModuleHost::aFailedReloadLeavesNothingToAsk()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    QVariantMap got;
    QVERIFY(asks(host, QStringLiteral("packages.show"), {},
                              [&](const QVariantMap& envelope) { got = envelope; }));
    QVERIFY(host.takeReload(false));
    m.restart();
    host.reloadFinished(false);
    QVERIFY(!host.isClaimed());
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
    QVERIFY(!asks(host, QStringLiteral("packages.show"), {}));
}

// A failed reload is tried again on the next change to what runs, within the
// three; the log says which.
void TestIntentsModuleHost::aFailedReloadSaysWhetherItIsTriedAgain()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    LogWatch log(m);
    QVERIFY(host.takeReload(false));
    host.reloadFinished(false);
    QVERIFY(log.sentWhenLogged(QStringLiteral("tried again when the modules next change")) >= 0);
    QCOMPARE(log.sentWhenLogged(QStringLiteral("off for this session")), qsizetype(-1));
    for (int i = 0; i < 2; ++i) {
        QVERIFY(host.takeReload(false));
        host.reloadFinished(false);
    }
    QVERIFY(log.sentWhenLogged(QStringLiteral("off for this session")) >= 0);
    QVERIFY(!host.takeReload(false));
}

// The window tells the host what it is while the route is still being opened; the module hears it
// after the claim, and the request that waited there is shown.
void TestIntentsModuleHost::aHostWithARouteDeclaresBeforeItHasTheRole()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    QSignalSpy shown(&host, &IntentsModuleHost::chooserRequested);
    route.keepFor(host);
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray());
    host.pullWork();
    QCOMPARE(route.withoutRoute, 0);
    QVERIFY(m.sent.isEmpty());

    m.work.append(item("choose", "w1"));
    route.opens();
    QCOMPARE(m.methods(), (QStringList{QStringLiteral("claim"), QStringLiteral("declare_shell"),
                                       QStringLiteral("set_installed"), QStringLiteral("next_work")}));
    QVERIFY(host.isReady());
    QCOMPARE(shown.count(), 1);
}

// The list of what runs is looked at every 2 s. A start that takes longer than three of those
// looks is no stop, and all three reloads are left when one comes.
void TestIntentsModuleHost::aStartThatTakesLongUsesNoReload()
{
    FakeModule m;
    FakeRoute route(m);
    route.moduleRuns = false;
    IntentsModuleHost host(route.call());
    route.keepFor(host);
    for (int look = 0; look < 5; ++look) QVERIFY(!host.takeReload(/*moduleRunning=*/false));
    route.opens();
    QVERIFY(!host.isClaimed());

    route.moduleRuns = true;
    route.opens();
    QVERIFY(host.isClaimed());
    QCOMPARE(m.claims, 1);
    for (int stop = 0; stop < 3; ++stop) {
        QVERIFY(host.takeReload(false));
        route.moduleStops();
        route.moduleRuns = true;
        host.reloadFinished(true);
        QVERIFY(host.isClaimed());
    }
    QVERIFY(!host.takeReload(false));
    QCOMPARE(route.asked, 3);
}

void TestIntentsModuleHost::aReloadOpensItsRouteBeforeItAsks()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    QSignalSpy lost(&host, &IntentsModuleHost::presenterRoleLost);
    route.keepFor(host);
    route.opens();
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray());
    QVERIFY(host.isReady());

    QVERIFY(host.takeReload(false));
    route.moduleStops();
    route.moduleRuns = true;
    m.sent.clear();
    host.reloadFinished(true);
    QCOMPARE(route.withoutRoute, 0);
    QCOMPARE(route.asked, 1);
    QCOMPARE(m.methods(), (QStringList{QStringLiteral("next_work"), QStringLiteral("claim"),
                                       QStringLiteral("declare_shell"), QStringLiteral("set_installed"),
                                       QStringLiteral("next_work")}));
    QVERIFY(host.isReady());
    QCOMPARE(lost.count(), 0);
}

// With no route there is only nobody to ask yet. What was open closes once the new instance says
// that it knows no presenter.
void TestIntentsModuleHost::aClaimWithoutARouteIsNotALostRole()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    QSignalSpy lost(&host, &IntentsModuleHost::presenterRoleLost);
    QSignalSpy dismissed(&host, &IntentsModuleHost::chooserDismissed);
    route.keepFor(host);
    host.setSyncRetryMs(1, 4);
    route.opens();
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray());
    m.work.append(item("choose", "w1"));
    host.pullWork();
    QVERIFY(host.ownsChoice(QStringLiteral("w1")));

    QVERIFY(host.takeReload(false));
    route.moduleStops();
    host.reloadFinished(true);   // started, and not ready for a route yet
    QTest::qWait(20);
    QCOMPARE(route.asked, 1);
    QCOMPARE(dismissed.count(), 0);
    QCOMPARE(route.withoutRoute, 0);
    route.moduleRuns = true;
    route.opens();
    QCOMPARE(m.claims, 2);
    QTRY_VERIFY(host.isReady());
    QCOMPARE(dismissed.count(), 1);
    QCOMPARE(lost.count(), 0);
}

// The route went between the question before and this one, or the module was too slow: that says
// nothing about who holds the role, with a route of the host's own or without.
void TestIntentsModuleHost::aClaimThatGotNoAnswerIsNotALostRole()
{
    for (const bool ownRoute : {true, false}) {
        FakeModule m;
        FakeRoute route(m);
        IntentsModuleHost host(ownRoute ? route.call() : m.call());
        QSignalSpy lost(&host, &IntentsModuleHost::presenterRoleLost);
        host.setSyncRetryMs(1, 4);
        if (ownRoute) {
            route.keepFor(host);
            route.opens();
        }
        makeReady(host);

        QVERIFY(host.takeReload(false));
        route.moduleStops();
        route.moduleRuns = true;
        m.dropClaims = 3;
        host.reloadFinished(true);
        QVERIFY(!host.isClaimed());
        QTRY_VERIFY(host.isReady());
        QCOMPARE(m.dropClaims, 0);
        QCOMPARE(m.claims, 2);
        QCOMPARE(lost.count(), 0);
        QVERIFY(host.takeReload(false));   // not given up
    }
}

// A new claim without the secret cancels every request that waits in the module, the sheet the
// person is reading among them. So a question that got no answer is asked again before that.
void TestIntentsModuleHost::aQuestionThatGotNoAnswerKeepsTheRole()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    QSignalSpy dismissed(&host, &IntentsModuleHost::chooserDismissed);
    route.keepFor(host);
    host.setSyncRetryMs(1, 4);
    route.opens();
    makeReady(host);
    m.work.append(item("choose", "w1"));
    host.pullWork();
    m.sent.clear();

    m.dropNextWork = 2;
    host.restarted();
    QTRY_COMPARE(m.calls(QStringLiteral("next_work")).size(), 3);
    QTest::qWait(20);
    QCOMPARE(m.methods(), QStringList(3, QStringLiteral("next_work")));
    QCOMPARE(m.claims, 1);
    QCOMPARE(dismissed.count(), 0);
    QVERIFY(host.ownsChoice(QStringLiteral("w1")));
    QVERIFY(host.isReady());
}

// Another one started the module again before this shell saw it stopped: takeReload() never said so, but the route ended
// with the old instance. Nothing is asked until there is a new one, and then the work that waited is shown.
void TestIntentsModuleHost::aNewRouteFindsTheModuleStartedAgain()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    route.keepFor(host);
    host.setSyncRetryMs(1, 4);
    route.opens();
    makeReady(host);
    QCOMPARE(m.claims, 1);

    route.moduleStops();
    m.work.append(item("choose", "w1"));
    host.pullWork();
    QTest::qWait(20);
    QCOMPARE(m.claims, 1);
    route.moduleRuns = true;
    route.opens();
    QCOMPARE(m.claims, 2);
    QVERIFY(host.isReady());
    QVERIFY(host.ownsChoice(QStringLiteral("w1")));
    QCOMPARE(route.asked, 0);
}

// The answer alone was lost: the same instance is asked again, once however many pulls were wanted.
void TestIntentsModuleHost::aPullWithoutAnAnswerIsAskedAgain()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    route.keepFor(host);
    host.setSyncRetryMs(1, 4);
    route.opens();
    makeReady(host);
    m.sent.clear();

    m.dropNextWork = 1;
    m.work.append(item("choose", "w1"));
    m.defer = true;
    host.pullWork();
    host.pullWork();
    m.defer = false;
    m.release();
    QTRY_VERIFY(host.ownsChoice(QStringLiteral("w1")));
    QTest::qWait(20);
    QCOMPARE(m.methods(), QStringList(2, QStringLiteral("next_work")));
    QCOMPARE(m.claims, 1);
}

void TestIntentsModuleHost::aRefusedClaimIsALostRoleWithARouteToo()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    QSignalSpy lost(&host, &IntentsModuleHost::presenterRoleLost);
    route.keepFor(host);
    host.setSyncRetryMs(1, 4);
    route.opens();
    QVERIFY(host.isClaimed());
    QVERIFY(host.takeReload(false));
    route.moduleStops();
    route.moduleRuns = true;
    m.secret = QStringLiteral("someone-else");
    host.reloadFinished(true);
    QCOMPARE(lost.count(), 1);
    QVERIFY(!host.isClaimed());
    QVERIFY(!host.takeReload(false));
}

void TestIntentsModuleHost::theModulesOwnRefusalIsAnAnswer()
{
    const auto read = [](const char* code) {
        return QJsonDocument::fromJson(logos::intents::refusalJson(
            {{QStringLiteral("code"), QLatin1String(code)}, {QStringLiteral("message"), QStringLiteral("no")}}).toUtf8()).object();
    };
    QCOMPARE(read("unauthorised").value(QStringLiteral("ok")).toBool(true), false);
    QCOMPARE(read("unauthorised").value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
    QVERIFY(!read("unauthorised").value(QStringLiteral("gone")).toBool());
    QCOMPARE(read("not-declared").value(QStringLiteral("error")).toString(), QStringLiteral("not_declared"));
    QVERIFY(read("unknown-handle").value(QStringLiteral("gone")).toBool());
}

// A request that nobody provides would wait in the module until it expires. A link names nobody:
// it is not the shell's own.
void TestIntentsModuleHost::basecampsOwnRequestNamesItsProvider()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setDefaultProvider([](const QString& intent) {
        return intent == QStringLiteral("apps.install") ? QStringLiteral("app_manager_ui_backend") : QString();
    });
    makeReady(host);
    QVERIFY(asks(host, QStringLiteral("apps.install"), {{QStringLiteral("name"), QStringLiteral("wallet")}}));
    QVERIFY(asks(host, QStringLiteral("apps.search"), {}));
    const QList<Sent> sent = m.calls(QStringLiteral("shell_request"));
    QCOMPARE(sent.size(), 2);
    QCOMPARE(sent[0].args.value(3).toString(), QStringLiteral("app_manager_ui_backend"));
    QCOMPARE(sent[1].args.size(), 3);

    const auto named = logos::intents::invokeIntentParams(QStringLiteral("apps.install"), {},
                                                          QStringLiteral("app_manager_ui_backend"));
    QVERIFY(named);
    QCOMPARE(named->value(QStringLiteral("target_provider")).toString(), QStringLiteral("app_manager_ui_backend"));
    const auto open = logos::intents::invokeIntentParams(QStringLiteral("apps.search"), {});
    QVERIFY(open);
    QVERIFY(!open->contains(QStringLiteral("target_provider")));
}

// What ships with Basecamp may ask (G1459); the installed packages' list says nothing here.
void TestIntentsModuleHost::theBuiltInAppsAreRegisteredWithEveryInstance()
{
    FakeModule m;
    FakeRoute route(m);
    IntentsModuleHost host(route.call());
    route.keepFor(host);
    const QString apps = QStringLiteral("app_manager_ui_backend");
    const QString packages = QStringLiteral("package_manager_ui_backend");
    QVERIFY(host.takesInstalled());
    host.registerHandlers(logos::defaultapps::handlersFor({packages, apps}));
    QVERIFY(!host.takesInstalled());
    route.opens();
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")}}});
    QVERIFY(host.isReady());

    const auto registered = [&m]() {
        QMap<QString, QVariantMap> out;
        for (const Sent& s : m.calls(QStringLiteral("register_handler"))) {
            const QVariantMap p = logos::intents::registerHandlerParams(
                s.args.value(0).toString(), QJsonDocument::fromJson(s.args.value(1).toString().toUtf8()).object());
            out.insert(p.value(QStringLiteral("module_name")).toString(), p);
        }
        return out;
    };
    QCOMPARE(registered().keys(), (QStringList{apps, packages}));
    QCOMPARE(m.calls(QStringLiteral("register_handler")).size(), 2);
    QCOMPARE(registered()[apps].value(QStringLiteral("uses")).toList(),
             (QVariantList{QStringLiteral("basecamp.apps.launch"), QStringLiteral("basecamp.repositories.manage")}));
    QCOMPARE(registered()[packages].value(QStringLiteral("uses")).toList(),
             QVariantList{QStringLiteral("basecamp.repositories.manage")});
    for (const QVariantMap& p : registered()) {
        QCOMPARE(p.value(QStringLiteral("secret")).toString(), QStringLiteral("s1"));
        QVERIFY(p.value(QStringLiteral("provides")).toList().isEmpty());
        QVERIFY(!p.value(QStringLiteral("display_name")).toString().isEmpty());
    }

    // A new instance knows none of it: told before the requests that wait there are fetched.
    QVERIFY(host.takeReload(false));
    route.moduleStops();
    route.moduleRuns = true;
    m.sent.clear();
    host.reloadFinished(true);
    QCOMPARE(m.methods(), (QStringList{QStringLiteral("next_work"), QStringLiteral("claim"),
                                       QStringLiteral("declare_shell"), QStringLiteral("register_handler"),
                                       QStringLiteral("register_handler"), QStringLiteral("next_work")}));
    QCOMPARE(registered().keys(), (QStringList{apps, packages}));
    QCOMPARE(registered()[apps].value(QStringLiteral("secret")).toString(), QStringLiteral("s2"));
}

// Basecamp's own requests need the module to know the shell and what is
// installed, or they would find no one who answers.
void TestIntentsModuleHost::basecampAsksNothingBeforeTheModuleHoldsItsShell()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    QVERIFY(claimNow(host));
    QVERIFY(!asks(host, QStringLiteral("packages.show"), {}));
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    QVERIFY(!asks(host, QStringLiteral("packages.show"), {}));
    host.setInstalled(QJsonArray());
    QVERIFY(host.isReady());
    QVERIFY(asks(host, QStringLiteral("packages.show"), {}));
}

// A call that failed leaves the module behind: it is sent again until taken.
void TestIntentsModuleHost::aRefusedSyncIsSentAgainUntilTaken()
{
    FakeModule m;
    m.refuseSetInstalled = 2;
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(10);
    makeReady(host);
    QVERIFY(!host.isReady());
    QTRY_VERIFY_WITH_TIMEOUT(host.isReady(), 2000);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 3);
    QCOMPARE(m.calls(QStringLiteral("declare_shell")).size(), 1);
}

// Each call holds the UI until it times out: one that failed ends the attempt.
void TestIntentsModuleHost::anAttemptEndsAtItsFirstFailedCall()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(10);
    makeReady(host);
    m.restart();
    m.refuseDeclareShell = 1;
    m.sent.clear();
    host.restarted();
    QCOMPARE(m.methods(), (QStringList{QStringLiteral("next_work"), QStringLiteral("claim"),
                                      QStringLiteral("declare_shell")}));
    QTRY_VERIFY_WITH_TIMEOUT(host.isReady(), 2000);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 1);
}

// What changes while a retry is due goes with it, not sooner.
void TestIntentsModuleHost::aDeclarationWhileARetryIsDueWaitsForIt()
{
    FakeModule m;
    m.refuseDeclareShell = 1;
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(50);
    QVERIFY(claimNow(host));
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")}}});
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    QCOMPARE(m.methods(), (QStringList{QStringLiteral("claim"), QStringLiteral("declare_shell")}));
    QTRY_VERIFY_WITH_TIMEOUT(host.isReady(), 2000);
    QCOMPARE(m.calls(QStringLiteral("declare_shell")).size(), 2);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 1);
}

// A module that never answers is asked less and less often, and never given up on.
void TestIntentsModuleHost::retriesBackOff()
{
    FakeModule m;
    m.refuseDeclareShell = 1000;
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(10, 80);
    // The delays the host chose are checked, not how many attempts fit in a given time: a loaded
    // machine fires timers late, and a count after 400 ms found 3 where 7 were due (f547aac).
    QList<int> delays;
    qint64 elapsed = 0;
    {
        LogWatch log(m);
        QElapsedTimer clock;
        clock.start();
        makeReady(host);
        QTRY_VERIFY_WITH_TIMEOUT(m.calls(QStringLiteral("declare_shell")).size() >= 6, 10000);
        elapsed = clock.elapsed();
        delays = log.retryDelays(QStringLiteral("declare_shell"));
    }
    // 10, 20, 40, then every 80 ms.
    QVERIFY2(delays.size() >= 5, qPrintable(QString::number(delays.size())));
    QCOMPARE(delays.mid(0, 5), (QList<int>{10, 20, 40, 80, 80}));
    // And the host waited them: the sixth attempt came no sooner than their sum (230 ms), less a
    // coarse timer's early margin. Load only makes it later.
    QVERIFY2(elapsed >= 200, qPrintable(QString::number(elapsed)));
    QVERIFY(m.calls(QStringLiteral("set_installed")).isEmpty());
    m.refuseDeclareShell = 0;
    QTRY_VERIFY_WITH_TIMEOUT(host.isReady(), 2000);
}

// Until the module holds the shell and what is installed, what it would hand
// out was made without them: it waits there, and is pulled once it does.
void TestIntentsModuleHost::nothingIsPulledBeforeTheModuleIsReady()
{
    FakeModule m;
    m.refuseSetInstalled = 2;   // the retry work_available brings fails too
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(10);
    host.setAttention(QStringLiteral("immediate"));
    makeReady(host);
    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(m.calls(QStringLiteral("next_work")).isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(m.opened(), QStringList{QStringLiteral("w1")}, 2000);
    QCOMPARE(m.methods().indexOf(QStringLiteral("next_work")),
             m.methods().lastIndexOf(QStringLiteral("set_installed")) + 1);
}

// A module that hands out work answers again: what it didn't take goes at
// once, while the click behind that work still counts, not at the backoff's
// next turn, up to a minute later.
void TestIntentsModuleHost::aModuleHandingOutWorkIsSyncedAtOnce()
{
    FakeModule m;
    m.refuseSetInstalled = 1;
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(60 * 1000);
    host.setAttention(QStringLiteral("interactive"));
    host.setAppOfModule(&appOfBackend);
    makeReady(host);
    QVERIFY(!host.isReady());
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(host.isReady());
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 2);
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});
}

// The same instance after all: what its probe pulled waits for readiness too.
void TestIntentsModuleHost::workARestartThatWasNotOneFoundWaitsUntilReady()
{
    FakeModule m;
    m.refuseSetInstalled = 1;
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(50);
    host.setAttention(QStringLiteral("immediate"));
    makeReady(host);
    m.work.append(pending("w1"));
    host.restarted();
    QVERIFY(m.opened().isEmpty());
    QTRY_COMPARE_WITH_TIMEOUT(m.opened(), QStringList{QStringLiteral("w1")}, 2000);
    QCOMPARE(m.claims, 1);
}

void TestIntentsModuleHost::aRestartIsAnnouncedOnceTheModuleIsReady()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setSyncRetryMs(10);
    makeReady(host);
    m.restart();
    m.refuseSetInstalled = 1;
    m.sent.clear();
    LogWatch log(m);
    host.restarted();
    QCOMPARE(log.sentWhenLogged(QStringLiteral("claimed again")), qsizetype(-1));
    QTRY_VERIFY_WITH_TIMEOUT(host.isReady(), 2000);
    // next_work, claim, declare_shell, set_installed (failed), set_installed.
    QCOMPARE(log.sentWhenLogged(QStringLiteral("claimed again")), qsizetype(5));
}

void TestIntentsModuleHost::theSameInstalledPackagesAreSentOnce()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    const QJsonArray installed{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")}}};
    host.setInstalled(installed);
    host.setInstalled(installed);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 2);
    // A new instance holds nothing yet: it is told again.
    m.restart();
    host.restarted();
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 3);
}

// The module reads what a package declares from its metadata.json: an upgrade
// in place changes that and nothing in the package's entry.
void TestIntentsModuleHost::anAppUpgradedInPlaceIsSentAgain()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString manifest = dir.filePath(QStringLiteral("metadata.json"));
    const auto write = [&](const QByteArray& text, const QDateTime& at) {
        QFile f(manifest);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
        QVERIFY(f.flush());
        QVERIFY(f.setFileTime(at, QFileDevice::FileModificationTime));
    };
    const QDateTime installedAt = QDateTime::currentDateTime().addSecs(-60);
    write(R"({"name":"wallet","version":"1.0.0","provides":["wallet.send"]})", installedAt);

    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    const QJsonArray installed{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")},
                                           {QStringLiteral("installDir"), dir.path()}}};
    host.setInstalled(installed);
    host.setInstalled(installed);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 2);

    write(R"({"name":"wallet","version":"1.1.0","provides":["wallet.send","wallet.sign"]})",
          installedAt.addSecs(30));
    host.setInstalled(installed);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 3);
}

// By its bytes, not its stat: a copy that keeps the file's time (every file in
// the nix store is dated 1970) can change what a package declares without
// changing its size.
void TestIntentsModuleHost::aManifestRewrittenWithItsSizeAndTimeIsSentAgain()
{
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    const QString manifest = dir.filePath(QStringLiteral("metadata.json"));
    const QDateTime storeTime = QDateTime::fromSecsSinceEpoch(1);
    const auto write = [&](const QByteArray& text) {
        QFile f(manifest);
        QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
        f.write(text);
        QVERIFY(f.flush());
        QVERIFY(f.setFileTime(storeTime, QFileDevice::FileModificationTime));
    };
    const QByteArray before = R"({"name":"wallet","version":"0.1.0","provides":["wallet.send"]})";
    const QByteArray after = R"({"name":"wallet","version":"0.1.1","provides":["wallet.sign"]})";
    QCOMPARE(before.size(), after.size());
    write(before);

    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    const QJsonArray installed{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")},
                                           {QStringLiteral("installDir"), dir.path()}}};
    host.setInstalled(installed);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 2);
    write(after);
    QCOMPARE(QFileInfo(manifest).lastModified(), storeTime);
    host.setInstalled(installed);
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 3);
}

// A package's metadata.json may be a FIFO: reading it would wait forever for
// a writer, so it isn't read, and the list still goes out.
void TestIntentsModuleHost::aManifestThatIsAFifoIsNotRead()
{
#ifdef Q_OS_WIN
    QSKIP("no FIFOs on Windows");
#else
    QTemporaryDir dir;
    QVERIFY(dir.isValid());
    QCOMPARE(::mkfifo(QFile::encodeName(dir.filePath(QStringLiteral("metadata.json"))).constData(), 0600), 0);
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")},
                                             {QStringLiteral("installDir"), dir.path()}}});
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 2);
#endif
}

// By default what ships with Basecamp opens at once; anything else waits for a
// click in its app's screen, so a core module's request waits for good.
void TestIntentsModuleHost::whatShipsWithBasecampOpensAtOnce()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setRequesterBundled([](const QString& module) { return module == QStringLiteral("wallet_backend"); });
    makeReady(host);
    m.work.append(pending("w1"));
    m.work.append(pending("w2", QStringLiteral("stranger_module")));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});
}

void TestIntentsModuleHost::anyOtherRequestOpensOnlyOnAClick()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setRequesterBundled([](const QString&) { return false; });
    host.setAppOfModule(&appOfBackend);
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(m.opened().isEmpty());
    QTest::mousePress(&view, Qt::LeftButton);
    m.work.append(pending("w2"));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w2")});
}

void TestIntentsModuleHost::interactiveWaitsEvenForWhatShipsWithBasecamp()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    host.setRequesterBundled([](const QString&) { return true; });
    makeReady(host);
    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(m.opened().isEmpty());
}

void TestIntentsModuleHost::aDoubleClickOpensOneRequest()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    host.setAppOfModule(&appOfBackend);
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    QTest::mouseDClick(&view, Qt::LeftButton);
    m.work.append(pending("w1"));
    m.work.append(pending("w2"));
    host.pullWork();
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});
}

// A click before the module restarted is no click for the new one's requests.
void TestIntentsModuleHost::aRestartForgetsUnspentClicks()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("interactive"));
    host.setAppOfModule(&appOfBackend);
    makeReady(host);
    QWidget view;
    host.watchView(QStringLiteral("wallet"), &view);
    QTest::mousePress(&view, Qt::LeftButton);
    m.restart();
    host.restarted();
    m.work.append(pending("w1"));
    host.pullWork();
    QVERIFY(m.opened().isEmpty());
}

QJsonObject deliverConfirm(const char* id)
{
    return item("deliver", id, {{QStringLiteral("intent"), QStringLiteral("basecamp.confirm_install")},
                                {QStringLiteral("requester"), QStringLiteral("package_manager_ui_backend")}});
}

// The request behind a shell dialog ended: the dialog has to go.
void TestIntentsModuleHost::aDismissedShellDeliveryEndsItsDialog()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 1; });
    QSignalSpy ended(&host, &IntentsModuleHost::shellDeliveryEnded);
    makeReady(host);
    m.work.append(deliverConfirm("w1"));
    host.pullWork();
    QCOMPARE(ended.size(), 0);
    m.work.append(item("dismiss", "wd", {{QStringLiteral("work"), QStringLiteral("w1")}}));
    host.pullWork();
    QCOMPARE(ended.size(), 1);
    QCOMPARE(ended[0].value(0).toString(), QStringLiteral("w1"));
    QVERIFY(!host.ownsShellDelivery(QStringLiteral("w1")));
}

void TestIntentsModuleHost::aRestartEndsTheShellsDeliveries()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 1; });
    QSignalSpy ended(&host, &IntentsModuleHost::shellDeliveryEnded);
    makeReady(host);
    m.work.append(deliverConfirm("w1"));
    host.pullWork();
    m.restart();
    host.restarted();
    QCOMPARE(ended.size(), 1);
    QCOMPARE(ended[0].value(0).toString(), QStringLiteral("w1"));
}

// Only a request that took the person somewhere brings them back.
void TestIntentsModuleHost::aRequestThatTookNobodyAnywhereBringsNobodyBack()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("wallet"), QStringLiteral("signer")};
    p.frontmost = QStringLiteral("signer");
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setReturnDwellFloorMs(0);
    makeReady(host);
    backendsUp(host);
    m.work.append(completed("d1"));
    host.pullWork();
    QVERIFY(p.presented.isEmpty());
}

// A return still waiting out its dwell when the module restarts is dropped.
void TestIntentsModuleHost::aDelayedReturnIsDroppedByARestart()
{
    FakeModule m;
    FakePresenter p;
    p.loaded = {QStringLiteral("wallet"), QStringLiteral("signer")};
    IntentsModuleHost host(m.call());
    host.setPresenter(&p);
    host.setReturnDwellFloorMs(100);
    makeReady(host);
    backendsUp(host);
    m.work.append(present("d1"));
    m.work.append(completed("d1"));
    host.pullWork();
    m.restart();
    host.restarted();
    QTest::qWait(250);
    QVERIFY(!p.presented.contains(QStringLiteral("wallet")));
}

// Someone else may hold the new instance: Basecamp says so, and stops
// loading it again.
void TestIntentsModuleHost::aModuleThatCantBeClaimedAgainIsGivenUp()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    QSignalSpy lost(&host, &IntentsModuleHost::presenterRoleLost);
    makeReady(host);
    QVERIFY(host.takeReload(false));
    m.restart();
    m.secret = QStringLiteral("someone-else");
    host.reloadFinished(true);
    QCOMPARE(lost.size(), 1);
    QVERIFY(!host.isClaimed());
    QVERIFY(!host.takeReload(false));
    QVERIFY(!asks(host, QStringLiteral("packages.show"), {}));
}

// Basecamp never waits on the module: a call goes out and Basecamp carries
// on, and what it was for happens when the answer comes back.
void TestIntentsModuleHost::nothingWaitsForTheModule()
{
    FakeModule m;
    m.defer = true;
    IntentsModuleHost host(m.call());
    bool claimed = false;
    host.claim([&claimed](bool ok) { claimed = ok; });
    QVERIFY(!claimed);
    QCOMPARE(m.methods(), QStringList{QStringLiteral("claim")});
    m.release();
    QVERIFY(claimed);
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray());
    QVERIFY(!host.isReady());
    m.release();
    QVERIFY(host.isReady());
}

// One next_work at a time: one asked for meanwhile goes once it is back.
void TestIntentsModuleHost::onePullAtATime()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setAttention(QStringLiteral("immediate"));
    makeReady(host);
    m.defer = true;
    host.pullWork();
    host.pullWork();
    host.pullWork();
    QCOMPARE(m.calls(QStringLiteral("next_work")).size(), 1);
    m.work.append(pending("w1"));
    m.release();
    QCOMPARE(m.calls(QStringLiteral("next_work")).size(), 2);
    QCOMPARE(m.opened(), QStringList{QStringLiteral("w1")});
}

// A list set while the last is on its way goes after it: the older one's
// answer doesn't count for the newer.
void TestIntentsModuleHost::aNewerListWhileOneIsOnItsWayGoesNext()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    m.defer = true;
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")}}});
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("signer")}}});
    QCOMPARE(m.calls(QStringLiteral("set_installed")).size(), 2);
    QVERIFY(!host.isReady());
    m.release();
    const QList<Sent> lists = m.calls(QStringLiteral("set_installed"));
    QCOMPARE(lists.size(), 3);
    QVERIFY(lists.last().args.value(1).toString().contains(QStringLiteral("signer")));
    QVERIFY(host.isReady());
}

// The module goes while Basecamp's own request is on its way: whoever waits
// hears it failed, and the answer that comes late changes nothing.
void TestIntentsModuleHost::aRequestOnItsWayFailsWhenTheModuleGoes()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    m.defer = true;
    QVariantMap got;
    int heard = 0;
    host.shellRequest(QStringLiteral("packages.show"), {}, [&](const QVariantMap& envelope) {
        got = envelope;
        ++heard;
    });
    QCOMPARE(heard, 0);
    QVERIFY(host.takeReload(false));
    host.reloadFinished(false);
    QCOMPARE(heard, 1);
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
    m.release();
    QCOMPARE(heard, 1);
}

void TestIntentsModuleHost::anAnswerIsHeardOnceTheModuleTakesIt()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 1; });
    makeReady(host);
    m.work.append(deliverConfirm("w1"));
    host.pullWork();
    m.defer = true;
    std::optional<bool> heard;
    QVERIFY(host.respondShell(QStringLiteral("w1"), true, QVariant(), QString(),
                              [&heard](bool taken) { heard = taken; }));
    QVERIFY(!heard.has_value());
    m.release();
    QVERIFY(heard.has_value() && *heard);
}

// So that Basecamp finishes the job itself: nobody heard the answer.
void TestIntentsModuleHost::anAnswerOnItsWayIsNotHeardWhenTheModuleGoes()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    host.setShellProvider([](const QString&, const QString&, const QVariantMap&, const QString&) { return 1; });
    makeReady(host);
    m.work.append(deliverConfirm("w1"));
    host.pullWork();
    m.defer = true;
    std::optional<bool> heard;
    QVERIFY(host.respondShell(QStringLiteral("w1"), true, QVariant(), QString(),
                              [&heard](bool taken) { heard = taken; }));
    QVERIFY(host.takeReload(false));
    host.reloadFinished(false);
    QVERIFY(heard.has_value() && !*heard);
    m.release();
    QVERIFY(heard.has_value() && !*heard);
}

// A request made right at start-up goes right after the installed list: while
// the list is on its way, the request waits for it, then goes.
void TestIntentsModuleHost::aRequestWhileTheListIsOnItsWayWaitsForIt()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    m.defer = true;
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")}}});
    QVariantMap got;
    host.shellRequest(QStringLiteral("basecamp.apps.open"), {},
                      [&got](const QVariantMap& envelope) { got = envelope; });
    QVERIFY(got.isEmpty());
    QVERIFY(m.calls(QStringLiteral("shell_request")).isEmpty());
    m.release();
    QCOMPARE(m.calls(QStringLiteral("shell_request")).size(), 1);
    QVERIFY(got.isEmpty());   // asked; its result comes as work
}

// ...and fails, as it always did, when the module refuses the list.
void TestIntentsModuleHost::aRequestWaitingForARefusedListFails()
{
    FakeModule m;
    IntentsModuleHost host(m.call());
    makeReady(host);
    m.defer = true;
    m.refuseSetInstalled = 1;
    host.setInstalled(QJsonArray{QJsonObject{{QStringLiteral("name"), QStringLiteral("wallet")}}});
    QVariantMap got;
    host.shellRequest(QStringLiteral("packages.show"), {},
                      [&got](const QVariantMap& envelope) { got = envelope; });
    QVERIFY(got.isEmpty());
    m.release();
    QCOMPARE(got.value(QStringLiteral("error")).toString(), QStringLiteral("failed"));
    QVERIFY(m.calls(QStringLiteral("shell_request")).isEmpty());
}

QTEST_MAIN(TestIntentsModuleHost)
#include "intents_module_host_test.moc"

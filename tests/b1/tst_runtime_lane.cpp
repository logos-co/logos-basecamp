// No call of the shell holds the window while logosd stands still (shell/RuntimeLane.h), over a Runtime and a logosd that are played [G1512].
#include "../support/PlayedLogosd.h"
#include "../support/PlayedRuntimeControl.h"

#include "SharedWindowOpening.h"
#include "ShellRuntimeAdapter.h"
#include "lcn/WorkerThreads.h"

#include <QAbstractEventDispatcher>
#include <QEventLoop>
#include <QStringList>
#include <QTemporaryDir>
#include <QTimer>

#include <iostream>
#include <memory>

using logos::shell::AdapterLimits;
using logos::shell::ShellRuntimeAdapter;
using std::chrono::milliseconds;
using Module = played::RuntimeControl::Module;

namespace {

int g_wrong = 0;
const char* g_case = "";
#define CHECK(is)                                                                                                       \
    do {                                                                                                                \
        if (!(is)) {                                                                                                    \
            std::cerr << __FILE__ << ":" << __LINE__ << ": " << g_case << ": not so: " #is "\n";                        \
            ++g_wrong;                                                                                                  \
        }                                                                                                               \
    } while (false)

void runFor(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(1);
    }
}
template <class F>
bool comes(F&& is, int ms = 5000) {
    QElapsedTimer t;
    t.start();
    while (!is()) {
        if (t.elapsed() > ms) return false;
        runFor(1);
    }
    return true;
}

const QString kView = QStringLiteral("m-0123-2");
const QString kNoAnswer = QStringLiteral("logosd did not answer");

// The grace is more than a twentieth of both together (RuntimeLane.h).
AdapterLimits within(int answerMs, int graceMs = 100, int leastMs = 1) {
    AdapterLimits limits;
    limits.calls = {milliseconds(answerMs), milliseconds(graceMs), milliseconds(leastMs)};
    limits.quitStopsMs = 1000;
    limits.quitLooksMs = 1500;
    return limits;
}

struct Shell {
    played::RuntimeControl runtime;
    logos::sdk::LazyServiceThread service;
    std::shared_ptr<logos::sdk::ReleaseSet> releases = std::make_shared<logos::sdk::ReleaseSet>();
    std::unique_ptr<ShellRuntimeAdapter> adapter;
    std::thread watch;
    std::atomic<bool> over{false};

    explicit Shell(const char* name, AdapterLimits limits = within(60'000), const std::string& socket = "/nowhere/none.sock", bool oneProgram = true)
        : runtime(running()) {
        g_case = name;
        adapter = std::make_unique<ShellRuntimeAdapter>(logos::sdk::RouteSet::from_raw(&runtime.binding, releases, &service, nullptr),
                                                        socket, "managed", nullptr, oneProgram, limits);
        // The window's thread may hang in what it should never wait for. Then the test goes on and says so.
        watch = std::thread([this] {
            for (int i = 0; i < 1000 && !over; ++i) std::this_thread::sleep_for(milliseconds(10));
            if (!over) runtime.letGo();
        });
    }
    ~Shell() {
        runtime.letGo();
        adapter.reset();
        over = true;
        watch.join();
        CHECK(runtime.called("release") == runtime.called("prepare"));
        CHECK(runtime.called("unsubscribe") == runtime.called("subscribe"));
        assert(logos::lcn::workers::waitAll(20000));
        releases->sweep_all();
        service.close();
    }
    static Module running() {
        Module m;
        m.started();
        return m;
    }
    void stop(QStringList& heard) {
        adapter->stopModuleAsync(kView, [&heard](bool ok, const QString& why) { heard.append(ok ? QStringLiteral("stopped") : why); });
    }
    // What was asked for before has gone through the lane: this was asked for last, and is answered.
    void through() {
        bool is = false;
        adapter->refreshModulesAsync([&is](bool) { is = true; });
        CHECK(comes([&is] { return is; }));
    }
};

// The window's thread sees that the operation is held: so it does not wait in it itself.
void theWindowGoesOn() {
    for (const char* held : {"prepare", "release", "subscribe"}) {
        Shell s(held);
        bool listed = false;
        s.runtime.hold(held);
        if (held == std::string("subscribe")) s.adapter->startAsyncDiscovery();
        else s.adapter->refreshModulesAsync([&listed](bool ok) { listed = ok; });
        CHECK(comes([&s] { return s.runtime.waiting() == 1; }));
        // An answer that is there is heard, whatever its release waits for.
        CHECK(held != std::string("release") || comes([&listed] { return listed; }));
        s.runtime.letGo();
        s.through();
    }
}

// What nobody waits for any more is not done later.
void whatWasNotSentNeverIs() {
    Shell s("not sent", within(1000));
    QStringList heard;
    s.runtime.hold("prepare");
    for (int i = 0; i < 3; ++i) s.stop(heard);
    CHECK(comes([&heard] { return heard.size() == 3; }));
    CHECK(s.runtime.waiting() == 1);
    s.runtime.letGo();
    s.through();
    CHECK(heard == QStringList({kNoAnswer, kNoAnswer, kNoAnswer}));
    CHECK(s.runtime.asked("stop_module") == 0 && s.runtime.called("prepare") == 2);   // the one that was held, and the list
    CHECK(s.runtime.called("submit") == 1);
}

// What was sent is cancelled, and its late answer changes nothing.
void whatWasSentIsCancelled() {
    Shell s("sent", within(1000));
    QStringList heard;
    s.runtime.hold("answers");
    s.stop(heard);
    CHECK(comes([&heard] { return !heard.isEmpty(); }));
    CHECK(comes([&s] { return s.runtime.called("release") == 1; }));
    CHECK(s.runtime.called("submit") == 1 && s.runtime.called("cancel") == 1);
    s.runtime.letGo();
    s.through();
    CHECK(heard == QStringList{kNoAnswer});
}

// An answer in time is the answer, and nothing is cancelled after it.
void anAnswerInTime() {
    Shell s("in time", within(1000));
    QStringList heard;
    s.stop(heard);
    CHECK(comes([&heard] { return !heard.isEmpty(); }));
    runFor(1100);
    CHECK(heard == QStringList{QStringLiteral("stopped")} && s.runtime.called("cancel") == 0);
}

// Windows gives a process 16 precise timers in all, and a sheet's wait before a yes needs one. So no call may hold one.
void noCallHoldsAPreciseTimer() {
    const auto precise = [] {
        auto* all = QAbstractEventDispatcher::instance();
        int n = 0;
        for (QObject* of : all->findChildren<QObject*>())   // a QTimer::singleShot is a child of the dispatcher
            for (const auto& timer : all->timersForObject(of)) n += timer.timerType == Qt::PreciseTimer;
        return n;
    };
    Shell s("no precise timer");
    const int before = precise();
    QObject mine;
    QTimer::singleShot(milliseconds(60'000), Qt::PreciseTimer, &mine, [] {});
    CHECK(precise() == before + 1);   // it would be seen
    QStringList heard;
    for (int i = 0; i < 20; ++i) s.stop(heard);
    CHECK(precise() == before + 1);
    CHECK(comes([&heard] { return heard.size() == 20; }));
    CHECK(precise() == before + 1);
}

// With hardly any of its time left a call is not sent.
void aCallThatCameTooLateInTheLane() {
    Shell s("too late", within(60'000, 100, 58'000));
    QStringList first, second;
    s.runtime.hold("prepare");
    s.stop(first);
    CHECK(comes([&s] { return s.runtime.waiting() == 1; }));
    s.stop(second);
    runFor(2200);
    s.runtime.letGo();
    CHECK(comes([&] { return !first.isEmpty() && !second.isEmpty(); }));
    CHECK(first == QStringList{QStringLiteral("stopped")} && second == QStringList{kNoAnswer});
    CHECK(s.runtime.called("prepare") == 1);
}

// A view that is closed and opened again: its stop comes before its start, also when both have to wait for another call.
void theOrderStays() {
    Shell s("the order");
    s.runtime.hold("prepare");
    QStringList heard;
    s.adapter->refreshModulesAsync([](bool) {});
    CHECK(comes([&s] { return s.runtime.waiting() == 1; }));
    s.stop(heard);
    s.adapter->startModuleAsync(kView, [&heard](bool ok, const QString&) { heard.append(ok ? QStringLiteral("started") : QString()); });
    s.runtime.letGo();
    CHECK(comes([&heard] { return heard.size() == 2; }));
    CHECK(heard == QStringList({QStringLiteral("stopped"), QStringLiteral("started")}));
    auto asked = s.runtime.asked();
    std::erase(asked, "list_modules");
    CHECK(asked == std::vector<std::string>({"stop_module", "start_module"}));
}

// The Runtime's list comes in pages of 100 [G1546]. An app's view behind the first one is there as any other, in each list that the window
// hears of: what closes the tabs of the apps that are gone goes by it.
void aListOfSeveralPages() {
    Shell s("several pages");
    QStringList lists;
    QObject::connect(s.adapter.get(), &ShellRuntimeAdapter::modulesUpdated, s.adapter.get(), [&] {
        lists.append(QStringLiteral("%1%2").arg(s.adapter->cachedModules().size())
                         .arg(s.adapter->findByInstance(kView) ? QString() : QStringLiteral(", without the view")));
    });
    for (const int others : {99, 100, 250}) {
        s.runtime.before("list_modules", [others](Module& m) { m.others = others; });
        s.through();
    }
    CHECK(lists == QStringList({QStringLiteral("100"), QStringLiteral("101"), QStringLiteral("251")}));
    if (g_wrong) std::cerr << qPrintable(lists.join(QStringLiteral("; "))) << "\n";
    CHECK(s.runtime.asked("list_modules") == 1 + 2 + 3);
}

// Without its last page a list says nothing, and the one before stays, as where the first page fails.
void aPageThatFails() {
    Shell s("a page fails");
    s.runtime.before("list_modules", [](Module& m) { m.others = 150; });
    s.through();
    int lists = 0;
    QObject::connect(s.adapter.get(), &ShellRuntimeAdapter::modulesUpdated, s.adapter.get(), [&lists] { ++lists; });
    s.runtime.before("list_modules", [](Module& m) { m.others = 170; m.stopped(); });
    s.runtime.failNext("list_modules", 1);
    QStringList heard;
    s.adapter->refreshModulesAsync([&heard](bool ok) { heard.append(ok ? QStringLiteral("listed") : QStringLiteral("not listed")); });
    CHECK(comes([&heard] { return !heard.isEmpty(); }));
    CHECK(heard == QStringList{QStringLiteral("not listed")} && lists == 0);
    CHECK(s.adapter->cachedModules().size() == 151 && s.adapter->findByInstance(kView)->running);
    s.through();
    CHECK(lists == 1 && s.adapter->cachedModules().size() == 171 && !s.adapter->findByInstance(kView)->running);
}

// Each event of the Runtime asks for a list, and many come at once. The Runtime keeps the further pages of eight lists: so one is read at a
// time, and one more for everybody who has asked meanwhile.
void manyAskAtOnce() {
    Shell s("many ask at once");
    s.runtime.before("list_modules", [](Module& m) { m.others = 150; });
    s.runtime.hold("answers");
    QStringList heard, all;
    for (int i = 0; i < 12; ++i) {
        all.append(QStringLiteral("%1 listed").arg(i));
        s.adapter->refreshModulesAsync([&heard, i](bool ok) { heard.append(QStringLiteral("%1 %2").arg(i).arg(ok ? "listed" : "not listed")); });
    }
    comes([&s] { return s.runtime.called("submit") == 12; }, 500);   // the questions that are sent at once, however many
    s.runtime.letGo();
    std::this_thread::sleep_for(milliseconds(100));   // their first pages are answered before any second one is asked for
    CHECK(comes([&] { return heard.size() == all.size(); }));
    if (heard != all) std::cerr << qPrintable(heard.join(QStringLiteral("; "))) << "\n";
    CHECK(heard == all);
    CHECK(s.runtime.asked("list_modules") == 2 + 2);
    CHECK(s.adapter->cachedModules().size() == 151);
}

// A list says how it was after the question for it: who asks while one is read gets the next one, also where the one that is read fails.
void theListIsFromAfterTheQuestion() {
    for (const bool fails : {false, true}) {
        Shell s(fails ? "the list that is read fails" : "the list that is read is older");
        s.runtime.before("list_modules", [](Module& m) { m.others = 150; });
        s.runtime.before("list_modules", [](Module& m) { m.stopped(); });   // between its two pages
        if (fails) s.runtime.failNext("list_modules", 1);
        int lists = 0;
        QObject::connect(s.adapter.get(), &ShellRuntimeAdapter::modulesUpdated, s.adapter.get(), [&lists] { ++lists; });
        QStringList heard;
        const auto hears = [&](const char* who) {
            return [&, who](bool ok) {
                const auto view = s.adapter->findByInstance(kView);
                heard.append(QStringLiteral("%1: %2").arg(who, !ok ? "no list" : !view ? "no view" : view->running ? "runs" : "stopped"));
            };
        };
        s.adapter->refreshModulesAsync([&, first = hears("the first")](bool ok) {
            first(ok);
            s.adapter->refreshModulesAsync(hears("one in an answer"));
        });
        s.adapter->refreshModulesAsync(hears("one meanwhile"));
        CHECK(comes([&heard] { return heard.size() == 3; }));
        const QStringList as{fails ? QStringLiteral("the first: no list") : QStringLiteral("the first: runs"),
                             QStringLiteral("one meanwhile: stopped"), QStringLiteral("one in an answer: stopped")};
        if (heard != as) std::cerr << qPrintable(heard.join(QStringLiteral("; "))) << "\n";
        CHECK(heard == as && lists == (fails ? 2 : 3));
    }
}

// Everybody who is told of a list has a turn of the window's loop: who waits for a person in theirs holds up nobody, and after the shell's
// end nobody is told any more.
void eachIsToldByItself() {
    for (const QString who : {QStringLiteral("one who asked"), QStringLiteral("the window"), QStringLiteral("the end")}) {
        const std::string name = "each by itself, " + who.toStdString();
        Shell s(name.c_str());
        QStringList heard;
        const auto waits = [&heard] {
            heard.append(QStringLiteral("waits"));
            runFor(500);
            heard.append(QStringLiteral("has waited"));
        };
        s.adapter->refreshModulesAsync([&](bool) {   // the next list is for both below
            if (who != QLatin1String("the window")) return;
            QObject::connect(s.adapter.get(), &ShellRuntimeAdapter::modulesUpdated, s.adapter.get(), waits, Qt::SingleShotConnection);
        });
        s.adapter->refreshModulesAsync([&](bool) {
            if (who == QLatin1String("one who asked")) return waits();
            if (who == QLatin1String("the end")) s.adapter->shutdown();
            heard.append(QStringLiteral("the first"));
        });
        s.adapter->refreshModulesAsync([&heard](bool) { heard.append(QStringLiteral("the second")); });
        const QStringList as = who == QLatin1String("one who asked") ? QStringList{"waits", "the second", "has waited"}
                               : who == QLatin1String("the window")  ? QStringList{"waits", "the first", "the second", "has waited"}
                                                                     : QStringList{"the first"};
        CHECK(comes([&] { return heard.size() >= as.size(); }));
        runFor(50);
        if (heard != as) std::cerr << qPrintable(heard.join(QStringLiteral("; "))) << "\n";
        CHECK(heard == as);
    }
}

// An app's start was refused as out of date, and then logosd stands still. Once it goes on the app is not started any more: its tab has
// given up by then, and would not be there for it.
void aStartThatComesTooLateIsNone() {
    for (const bool behind : {false, true}) {
        Shell s(behind ? "a late start, behind another list" : "a late start", within(1000));
        s.through();
        s.runtime.hold("answers");
        s.runtime.before("recover_module", [](Module& m) { m.stopped(); });
        QStringList heard;
        s.adapter->recoverModuleAsync(kView, [&heard](bool ok, const QString& why) { heard.append(ok ? QStringLiteral("started") : why); });
        CHECK(comes([&s] { return s.runtime.called("submit") == 2; }));
        s.runtime.hold("prepare");
        if (behind) s.adapter->refreshModulesAsync();
        s.runtime.letGo("answers");
        runFor(1300);
        s.runtime.letGo();
        CHECK(comes([&heard] { return !heard.isEmpty(); }));
        s.through();
        CHECK(heard == QStringList{kNoAnswer} && s.runtime.asked("start_module") == 0);
    }
}

// A view that still ends is not started, and the opening waits for its end [G1515]. It knows that by core's words, and with words of another
// core by the code and by what the list says.
void aStartWhileAViewEnds() {
    constexpr const char* kOthersWords = "come back later";
    struct Case {
        const char* name;
        std::string view, viewThen, others;   // the states: when it is asked, in the list after that, and of the other modules
        bool oneProgram, isRecovery, answers, waits;
    };
    for (const Case& c : std::initializer_list<Case>{
             {"it ends", "stopping", "stopping", "ready", false, false, true, true},
             {"it has ended by the time of the list", "stopping", "unloaded", "ready", false, false, true, true},
             {"another app leaves the one program", "unloaded", "unloaded", "stopping", true, false, true, true},
             {"another app ends in a program of its own", "unloaded", "unloaded", "stopping", false, false, true, false},
             {"nobody ends", "unloaded", "unloaded", "ready", true, false, true, false},
             {"a failed one is recovered while it ends", "stopping", "error", "ready", false, true, true, true},
             {"no answer", "stopping", "stopping", "ready", false, false, false, false},
         }) {
        Shell s(c.name, within(60'000), "/nowhere/none.sock", c.oneProgram);
        s.runtime.before("list_modules", [&c](Module& m) {
            m.wish.reset();
            m.comesTo(c.view);
            m.others = 3;
            m.othersAre = c.others;
            m.refuses = "come back later";
        });
        s.through();
        const char* method = c.isRecovery ? "recover_module" : "start_module";
        if (!c.answers) s.runtime.failNext(method);
        s.runtime.before("list_modules", [&c](Module& m) { m.state = c.viewThen; });
        QStringList heard;
        const auto hears = [&heard](bool ok, const QString& why) { heard.append(ok ? QStringLiteral("started") : why); };
        if (c.isRecovery) s.adapter->recoverModuleAsync(kView, hears);
        else s.adapter->startModuleAsync(kView, hears);
        CHECK(comes([&heard] { return !heard.isEmpty(); }));
        s.through();
        if (heard.size() != 1) std::cerr << qPrintable(heard.join(QStringLiteral("; "))) << "\n";
        CHECK(heard.size() == 1 && logos::shell::passesByItself(heard.value(0).toStdString()) == c.waits);
        CHECK(c.waits || !c.answers || heard == QStringList{QString::fromLatin1(kOthersWords)});
        CHECK(s.runtime.asked(method) == 1);
    }
}

// The Runtime Control events are subscribed on the lane too, and a list that is asked for afterwards comes after them.
void theEventsComeFirst() {
    Shell s("the events");
    s.adapter->startAsyncDiscovery();
    s.through();
    CHECK(s.runtime.called("subscribe") == 3);
}

struct Quit {
    // A short name: the socket's path has 107 bytes at the most, and on Windows the person's name is in it.
    QTemporaryDir tmp{QDir::tempPath() + QStringLiteral("/rl-XXXXXX")};
    QString socket;
    std::unique_ptr<played::Logosd> logosd;
    std::unique_ptr<Shell> shell;
    int failed = 0;

    explicit Quit(const char* name, AdapterLimits limits = within(60'000)) {
#if !defined(_WIN32)
        ::chmod(tmp.path().toUtf8().constData(), 0700);
#endif
        socket = tmp.path() + QStringLiteral("/ctl.sock");
        logosd = std::make_unique<played::Logosd>(socket);
        shell = std::make_unique<Shell>(name, limits, QDir::toNativeSeparators(socket).toStdString());
        QObject::connect(shell->adapter.get(), &ShellRuntimeAdapter::quitFailed, [this] { ++failed; });
    }
    ~Quit() {
        logosd->letAnswer();
        shell.reset();
    }
    bool isSent() { return logosd->asked("shutdown_runtime") > 0; }
};

// logosd stands still right after it has answered the Quit's first question: the Quit is given up and nothing of it is done later, and the
// next one works.
void aQuitWhileLogosdStandsStill() {
    for (const bool sent : {false, true}) {
        Quit q(sent ? "a Quit, its stop sent" : "a Quit, its stops not sent");
        auto& runtime = q.shell->runtime;
        runtime.hold(sent ? "answers" : "prepare");
        q.shell->adapter->requestQuit({kView, kView});
        CHECK(comes([&] { return sent ? runtime.called("submit") == 2 : runtime.waiting() == 1; }));
        q.logosd->holdEach("daemon-info");
        CHECK(comes([&q] { return q.failed == 1; }));
        CHECK(!q.shell->adapter->quitRequested() && !q.isSent());
        CHECK(comes([&] { return runtime.called("cancel") == (sent ? 2 : 0); }));
        q.logosd->letAnswer();
        runtime.letGo();
        q.shell->through();
        CHECK(runtime.asked("stop_module") == 0 && !q.isSent() && q.failed == 1);

        q.shell->adapter->requestQuit({kView});
        CHECK(comes([&q] { return q.isSent() || q.failed > 1; }));
        CHECK(q.failed == 1 && runtime.asked("stop_module") == 1);
    }
}

// One app stops slowly while logosd answers: the Quit goes on without it, once. The end of logosd ends the app. (That the real logosd
// answers `daemon-info` during a slow stop is not shown here.)
void aQuitDoesNotWaitForASlowStop() {
    Quit q("a slow stop");
    auto& runtime = q.shell->runtime;
    runtime.hold("answers");
    q.shell->adapter->requestQuit({kView});
    CHECK(comes([&q] { return q.isSent(); }));
    CHECK(q.logosd->asked("daemon-info") == 2 && runtime.called("cancel") == 0);
    runtime.letGo();
    q.shell->through();
    runFor(300);
    CHECK(q.logosd->asked("shutdown_runtime") == 1 && q.failed == 0);
}

// The apps stop in time: the Quit goes on at once, and once only.
void aQuitWhoseAppsStopInTime() {
    AdapterLimits limits = within(60'000);
    limits.quitStopsMs = 3000;
    Quit q("a quick stop", limits);
    q.shell->adapter->requestQuit({kView, kView});
    CHECK(comes([&q] { return q.isSent(); }));
    runFor(3300);   // past the limit for the stops: one that had waited for it would have asked `daemon-info` a second time
    CHECK(q.logosd->asked("shutdown_runtime") == 1 && q.logosd->asked("daemon-info") == 1 && q.failed == 0);
}

// The modules of the open apps are asked for once logosd has answered, and are stopped right behind the views.
void aQuitEndsTheAppsModulesToo() {
    Quit q("the apps' modules");
    int named = 0;
    q.logosd->holdEach("daemon-info");
    q.shell->adapter->requestQuit({kView}, [&named] {
        ++named;
        return QStringList{QStringLiteral("notes_ui_backend"), QStringLiteral("notes_index")};
    });
    runFor(300);
    CHECK(named == 0);
    q.logosd->letAnswer();
    CHECK(comes([&q] { return q.isSent(); }));
    CHECK(named == 1 && q.failed == 0);
    CHECK(q.shell->runtime.stopped() == std::vector<std::string>({kView.toStdString(), "notes_ui_backend", "notes_index"}));
}

// The shell ends while an operation is held, and while a release waits behind one. Shell's own end checks that nothing is left at the Runtime.
void theShellEnds() {
    for (const char* held : {"prepare", "release", "subscribe", "unsubscribe", "a release behind a prepare"}) {
        Shell s(held);
        const std::string what = held;
        const bool behind = what == "a release behind a prepare";
        int heard = 0;
        if (behind) {
            s.runtime.hold("answers");
            s.adapter->stopModuleAsync(kView, [&heard](bool, const QString&) { ++heard; });
            CHECK(comes([&s] { return s.runtime.called("submit") == 1; }));
            s.runtime.hold("prepare");
            s.adapter->refreshModulesAsync([&heard](bool) { ++heard; });
            CHECK(comes([&s] { return s.runtime.waiting() == 1; }));
            s.runtime.letGo("answers");
            CHECK(comes([&heard] { return heard == 1; }));
            CHECK(s.runtime.called("release") == 0);
        } else {
            s.runtime.hold(what);
            s.adapter->startAsyncDiscovery();
            CHECK(comes([&] { return what == "unsubscribe" ? s.runtime.called("subscribe") == 3 : s.runtime.waiting() == 1; }));
        }
        // What waits behind the one that is held is not done any more, and a call that is being prepared is not sent.
        const bool isHeld = s.runtime.waiting() == 1;
        if (isHeld) s.adapter->startModuleAsync(kView, [&heard](bool, const QString&) { ++heard; });
        const auto done = [&s] { return std::vector<int>{s.runtime.called("prepare"), s.runtime.called("submit"), s.runtime.called("subscribe")}; };
        const std::vector<int> doneBefore = done();
        const int before = heard;
        std::thread later([&s] {
            std::this_thread::sleep_for(milliseconds(200));
            s.runtime.letGo();
        });
        s.adapter.reset();
        CHECK(!isHeld || done() == doneBefore);
        CHECK(heard == before);
        later.join();
        runFor(20);
        CHECK(heard == before);   // no word after the end
    }
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
#if defined(_WIN32)
    WSADATA wsa{};
    assert(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);   // the played logosd opens its socket before the shell asks for one
#endif
    theWindowGoesOn();
    whatWasNotSentNeverIs();
    whatWasSentIsCancelled();
    anAnswerInTime();
    noCallHoldsAPreciseTimer();
    aCallThatCameTooLateInTheLane();
    theOrderStays();
    aListOfSeveralPages();
    aPageThatFails();
    manyAskAtOnce();
    theListIsFromAfterTheQuestion();
    eachIsToldByItself();
    aStartThatComesTooLateIsNone();
    aStartWhileAViewEnds();
    theEventsComeFirst();
    aQuitWhileLogosdStandsStill();
    aQuitDoesNotWaitForASlowStop();
    aQuitWhoseAppsStopInTime();
    aQuitEndsTheAppsModulesToo();
    theShellEnds();
    if (g_wrong > 0) {
        std::cerr << "tst_runtime_lane: " << g_wrong << " WRONG\n";
        return 1;
    }
    std::cout << "tst_runtime_lane: ALL PASSED\n";
    return 0;
}

// What Basecamp stops when an app's view has ended (shell/ViewRun.h), and how an app opens again whose view stands in `error`: over a
// Runtime that is played, with somebody who starts the view meanwhile [G1501].
#undef NDEBUG
#include "../support/PlayedRuntimeControl.h"

#include "ShellRuntimeAdapter.h"
#include "ViewRun.h"
#include "lcn/WorkerThreads.h"

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QStringList>
#include <QThread>

#include <cassert>
#include <iostream>
#include <memory>
#include <optional>

using logos::lcn::lateStop;
using logos::lcn::LateStop;
using logos::shell::ShellRuntimeAdapter;
using logos::shell::ViewRun;
using Module = played::RuntimeControl::Module;

namespace {

constexpr int kPauseMs = 20;
QStringList g_log;
const char* g_case = "";

#define CHECK(is)                                                                                                             \
    do {                                                                                                                      \
        if (!(is)) {                                                                                                          \
            std::cerr << __FILE__ << ":" << __LINE__ << ": " << g_case << ": not so: " #is "\n" << qPrintable(g_log.join('\n')) << "\n"; \
            ++g_wrong;                                                                                                        \
        }                                                                                                                     \
    } while (false)
int g_wrong = 0;

void runFor(int ms) {
    QElapsedTimer t;
    t.start();
    while (t.elapsed() < ms) {
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(1);
    }
}
template <class F>
bool comes(F&& is, int ms = 20000) {
    QElapsedTimer t;
    t.start();
    while (!is()) {
        if (t.elapsed() > ms) return false;
        runFor(1);
    }
    return true;
}

// The shell, with one app whose view ran and was shown.
struct Shell {
    played::RuntimeControl runtime;
    logos::sdk::LazyServiceThread service;
    std::shared_ptr<logos::sdk::ReleaseSet> releases = std::make_shared<logos::sdk::ReleaseSet>();
    std::unique_ptr<ShellRuntimeAdapter> adapter;
    std::unique_ptr<ViewRun> view;
    int channelsClosed = 0;
    int ownLists = 0;
    const QString instance;

    explicit Shell(const char* name, Module at) : runtime(at), instance(QString::fromStdString(at.instance)) {
        g_case = name;
        g_log.clear();
        adapter = std::make_unique<ShellRuntimeAdapter>(logos::sdk::RouteSet::from_raw(&runtime.binding, releases, &service, nullptr),
                                                        "/nowhere/none.sock", "external", nullptr, true);
        view = std::make_unique<ViewRun>(adapter.get(), nullptr, kPauseMs);
    }
    ~Shell() {
        view.reset();
        adapter.reset();
        assert(logos::lcn::workers::waitAll(20000));
        releases->sweep_all();
        service.close();
    }
    // Every answer to what was asked before has come: they come in the order of the questions, and this is one more.
    void answered() {
        bool is = false;
        ++ownLists;
        adapter->refreshModulesAsync([&is](bool) { is = true; });
        CHECK(comes([&is] { return is; }));
    }
    int lists() { return runtime.asked("list_modules") - ownLists; }   // without the test's own
    void shown() {
        view->shown(instance);
        answered();
    }
    // Until the late stop has ended: it was taken, left out or given up. After that nothing more comes.
    void ends() {
        const int before = channelsClosed;
        view->stopEnded([this]() { ++channelsClosed; });
        const auto said = [](const char* what) { return !g_log.filter(QLatin1String(what)).isEmpty(); };
        CHECK(comes([&] { return channelsClosed > before || said("it is left as it is") || said("and is not stopped:"); }));
        staysSo();
    }
    void staysSo() {
        runFor(kPauseMs * 4);
        answered();
    }
};

Module running() {
    Module m;
    m.started();
    return m;
}

void theRule() {
    g_case = "the rule";
    CHECK(lateStop({}, false, 7u) == LateStop::Leave);        // stopped already, or not there
    CHECK(lateStop({}, true, {}) == LateStop::Leave);
    CHECK(lateStop(7u, true, 7u) == LateStop::Send);
    CHECK(lateStop(7u, false, 7u) == LateStop::Send);         // a try of logosd's own
    CHECK(lateStop(9u, false, 7u) == LateStop::Leave);        // somebody's start
    CHECK(lateStop(9u, true, 7u) == LateStop::Leave);
    CHECK(lateStop(9u, true, {}) == LateStop::Send);
    CHECK(lateStop(9u, false, {}) == LateStop::LookAgain);
}

void aViewThatFailedIsStopped() {
    Shell s("a view that failed", running());
    s.shown();
    s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); });
    s.view->gone();
    s.ends();
    CHECK(s.runtime.stops() == 1 && !s.runtime.now().wish);
    CHECK(s.channelsClosed == 1);
    CHECK(g_log.filter(QStringLiteral("it is stopped (state error, wish 2, ended 2, revision 4)")).size() == 1);
}

void logosdsOwnTryIsStoppedToo() {
    Shell s("logosd tries on", running());
    s.shown();
    s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); m.comesTo("loaded"); });
    // It goes on while Basecamp's stop is under way: twice too old, then right.
    for (const char* next : {"ready", "error"}) s.runtime.before("stop_module", [next](Module& m) { m.comesTo(next); });
    s.view->gone();
    s.ends();
    CHECK(s.runtime.asked("stop_module") == 3 && s.runtime.stops() == 1 && !s.runtime.now().wish && s.channelsClosed == 1);
    CHECK(g_log.filter(QStringLiteral("it is stopped (state loaded")).size() == 1);
}

// Nobody knows then whether it was carried out. The next look tells.
void aStopWithoutAnAnswerIsLookedAtAgain() {
    struct Row { const char* name; std::function<void(Module&)> meanwhile; int asked, stops; bool runs; };
    const Row rows[] = {
        {"no answer, and not carried out", [](Module&) {}, 2, 1, false},
        {"no answer, and carried out", [](Module& m) { m.stopped(); }, 1, 0, false},
        {"no answer, and started again", [](Module& m) { m.stopped(); m.started(); }, 1, 0, true},
    };
    for (const Row& row : rows) {
        Shell s(row.name, running());
        s.shown();
        s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); });
        s.runtime.before("stop_module", row.meanwhile);
        s.runtime.failNext("stop_module");
        s.view->gone();
        s.ends();
        CHECK(s.runtime.asked("stop_module") == row.asked && s.runtime.stops() == row.stops);
        CHECK(s.lists() == 3);
        CHECK(s.runtime.now().wish.has_value() == row.runs && s.channelsClosed == row.stops);
    }
}

// The module changes before each stop comes. Basecamp gives up then, and says how it stood; it never sends a stop that names no revision.
void sixRefusalsAreTheEnd() {
    Shell s("always too late", running());
    s.shown();
    s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); });
    for (int i = 0; i < logos::lcn::kMostLooks; ++i) s.runtime.before("stop_module", [](Module& m) { m.comesTo("error"); });
    s.view->gone();
    s.ends();
    CHECK(s.runtime.asked("stop_module") == logos::lcn::kMostLooks && s.runtime.stops() == 0 && s.runtime.now().wish);
    CHECK(s.channelsClosed == 0);
    CHECK(g_log.filter(QStringLiteral("is not stopped: it has changed meanwhile (state error, wish 2, ended 2, revision 9)")).size() == 1);
}

void somebodysStartStays(const char* name, const char* rightBefore) {
    Shell s(name, running());
    s.shown();
    s.runtime.before(rightBefore, [](Module& m) { m.stopped(); m.started(); });
    s.view->gone();
    s.ends();
    CHECK(s.runtime.now().state == "ready" && s.runtime.now().wish);
    CHECK(s.runtime.stops() == 0 && s.channelsClosed == 0);
    CHECK(g_log.filter(QStringLiteral("it is left as it is")).size() == 1);
}

void aStoppedViewIsLeft() {
    Shell s("stopped by command", running());
    s.shown();
    s.runtime.before("list_modules", [](Module& m) { m.stopped(); });
    s.view->gone();
    s.ends();
    CHECK(s.runtime.asked("stop_module") == 0 && s.channelsClosed == 0);
}

// The view ended before the first list came, or that list never came.
void anUnknownWishGoesByTheState() {
    for (const bool failed : {true, false}) {
        Shell s(failed ? "unknown, failed" : "unknown, runs", running());
        s.runtime.failNext("list_modules");
        s.shown();
        if (failed) s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); });
        s.view->gone();
        s.ends();
        CHECK(s.runtime.stops() == (failed ? 1 : 0));
        CHECK(s.lists() == 1 + (failed ? 1 : logos::lcn::kMostLooks));
        CHECK(g_log.filter(QStringLiteral("is not stopped: it runs, and by whose wish the ended view ran is not known (state ready, wish 2, ended unknown, revision 3)")).size() == (failed ? 0 : 1));
    }
    // It fails a moment later, and logosd makes no try before Basecamp looks again.
    Shell s("unknown, fails later", running());
    s.runtime.failNext("list_modules");
    s.shown();
    s.runtime.before("list_modules", [](Module&) {});
    s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); });
    s.view->gone();
    s.ends();
    CHECK(s.runtime.stops() == 1 && s.lists() == 3);
}

// The number of a later run is never taken for that of the view that ended.
void onlyTheListForItsOwnViewCounts() {
    Shell s("ended before the first list", running());
    s.runtime.before("list_modules", [](Module& m) { m.stopped(); m.started(); });
    s.view->shown(s.instance);
    s.view->gone();
    s.ends();
    CHECK(s.runtime.stops() == 0 && s.runtime.now().wish);
}

void nothingAfterTheNextViewOrTheEnd() {
    for (const bool closed : {false, true}) {
        Shell s(closed ? "closed meanwhile" : "shown again meanwhile", running());
        s.shown();
        s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); });
        s.view->gone();
        s.view->stopEnded([&s]() { ++s.channelsClosed; });
        if (closed) s.view->close();
        else s.view->shown(s.instance);
        s.staysSo();
        CHECK(s.runtime.asked("stop_module") == (closed ? 1 : 0) && s.channelsClosed == 0);
    }
    Shell s("there again already", running());
    s.shown();
    s.view->gone();
    s.shown();
    s.view->stopEnded([&s]() { ++s.channelsClosed; });
    s.staysSo();
    CHECK(s.runtime.asked("stop_module") == 0 && s.channelsClosed == 0);
}

// The person closes the app. Its surface is told so, and once more when it is deleted, which a nested event loop can hold up for long:
// somebody has opened the view again by then.
void aClosedAppIsStoppedOnce() {
    Shell s("closed, and opened again", running());
    s.shown();
    const auto closes = [&s]() { s.view->close([&s]() { ++s.channelsClosed; }); s.answered(); };
    closes();
    CHECK(s.runtime.stops() == 1 && !s.runtime.now().wish && s.channelsClosed == 1);
    bool started = false;
    s.adapter->startModuleAsync(s.instance, [&](bool ok, const QString&) { started = ok; });
    assert(comes([&] { return started; }));
    closes();
    CHECK(s.runtime.now().state == "ready" && s.runtime.now().wish);
    CHECK(s.runtime.stops() == 1 && s.channelsClosed == 1);
    // One that was never shown, since its start failed or took too long, is stopped as well.
    Shell never("closed before it was shown", running());
    never.view->is(never.instance);
    never.view->close();
    never.answered();
    CHECK(never.runtime.stops() == 1);
}

void anUnreadableListIsReadAgain() {
    Shell s("no list at first", running());
    s.shown();
    s.runtime.failNext("list_modules");
    s.runtime.before("list_modules", [](Module& m) { m.comesTo("error"); });
    s.view->gone();
    s.ends();
    CHECK(s.runtime.stops() == 1);
}

// The person restarts an app whose view stands in `error`. Its old surface sends a stop, and the new one reads the list before that has
// been carried out: the recovery names a revision that is gone.
void aRecoveryThatComesTooLateIsAStart() {
    struct Row { const char* name; std::function<void(Module&)> meanwhile; int recoveries, starts; };
    const Row rows[] = {
        {"nothing came between", [](Module&) {}, 1, 0},
        {"its stop came between", [](Module& m) { m.stopped(); }, 1, 1},
        {"a try of logosd's failed between", [](Module& m) { m.comesTo("loaded"); m.comesTo("error"); }, 2, 0},
        {"somebody started it between", [](Module& m) { m.stopped(); m.started(); }, 1, 1},
    };
    for (const Row& row : rows) {
        Module failed = running();
        failed.comesTo("error");
        Shell s(row.name, failed);
        bool listed = false, answered = false, runs = false;
        s.adapter->refreshModulesAsync([&](bool) { listed = true; });
        assert(comes([&] { return listed; }));
        s.runtime.before("recover_module", row.meanwhile);
        s.adapter->recoverModuleAsync(s.instance, [&](bool ok, const QString&) { answered = true; runs = ok; });
        CHECK(comes([&] { return answered; }) && runs);
        CHECK(s.runtime.now().state == "ready");
        CHECK(s.runtime.asked("recover_module") == row.recoveries && s.runtime.asked("start_module") == row.starts);
    }
    // How it stands now cannot be read at first, or not at all. The old row says nothing about that, so it decides nothing.
    for (const int fail : {1, 2}) {
        Module failed = running();
        failed.comesTo("error");
        Shell s(fail == 1 ? "one list fails after it came too late" : "no list after it came too late", failed);
        bool listed = false, runs = false;
        std::optional<QString> why;
        s.adapter->refreshModulesAsync([&](bool) { listed = true; });
        assert(comes([&] { return listed; }));
        s.runtime.before("recover_module", [](Module& m) { m.stopped(); });
        for (int i = 0; i < fail; ++i) s.runtime.failNext("list_modules");
        s.adapter->recoverModuleAsync(s.instance, [&](bool ok, const QString& error) { runs = ok; why = error; });
        CHECK(comes([&] { return why.has_value(); }) && runs == (fail == 1) && *why == QLatin1String(runs ? "" : "logosd did not answer"));
        CHECK(s.runtime.asked("recover_module") == 1 && s.runtime.asked("start_module") == (runs ? 1 : 0));
        CHECK(s.lists() == 3);
    }
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
    qInstallMessageHandler([](QtMsgType, const QMessageLogContext&, const QString& line) { g_log << line; });
    theRule();
    aViewThatFailedIsStopped();
    logosdsOwnTryIsStoppedToo();
    aStopWithoutAnAnswerIsLookedAtAgain();
    sixRefusalsAreTheEnd();
    somebodysStartStays("started again before the look", "list_modules");
    somebodysStartStays("started again before the stop", "stop_module");
    aStoppedViewIsLeft();
    anUnknownWishGoesByTheState();
    onlyTheListForItsOwnViewCounts();
    nothingAfterTheNextViewOrTheEnd();
    aClosedAppIsStoppedOnce();
    anUnreadableListIsReadAgain();
    aRecoveryThatComesTooLateIsAStart();
    if (g_wrong > 0) {
        std::cerr << "tst_late_stop: " << g_wrong << " WRONG\n";
        return 1;
    }
    std::cout << "tst_late_stop: ALL PASSED\n";
    return 0;
}

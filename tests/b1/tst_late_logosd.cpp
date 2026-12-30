// A logosd whose first answer comes late (LcnCoreRuntime::start): while it writes its state to a slow disk it answers nobody.
// The shell's start waits a moment for it and goes on, and the answer counts whenever it comes. The logosd here is played, and
// answers when the test lets it.

#include "../support/PlayedLogosd.h"

#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"

#include <QTemporaryDir>

#include <memory>
#include <utility>

namespace {

using logos::lcn::LcnCoreRuntime;
using played::letRun;
using played::until;

struct Session {
    QTemporaryDir dir{QDir::tempPath() + QStringLiteral("/ll-XXXXXX")};
    QString socket = dir.path() + QStringLiteral("/run/logosctl.sock");
    int lateAnswers = 0;
    std::unique_ptr<LcnCoreRuntime> runtime;

    Session() {
        assert(dir.isValid());
        played::makeSession(dir.path(), /*packageManager=*/true);
        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = dir.path();
        c.firstAnswerMs = 200;
        c.askAgainMs = 10;
        runtime = std::make_unique<LcnCoreRuntime>(std::move(c));
        runtime->setOnLateAnswer([this]() {
            assert(QThread::currentThread() == QCoreApplication::instance()->thread());
            ++lateAnswers;
        });
    }
    ~Session() {
        runtime.reset();
        assert(logos::lcn::workers::waitAll(10000));
    }

    void isKnown() const {
        assert(runtime->hasAnswered() && runtime->nodeStatus().value(QStringLiteral("connected")).toBool());
        assert(runtime->runtimeInstanceId() == QStringLiteral("the-runtime") && runtime->startedAtMs() == 4711u);
        assert(runtime->moduleRuns(QStringLiteral("basecamp_view")));
        assert(runtime->lastError().isEmpty());
        assert(!runtime->isWaiting() && !runtime->nodeStatus().value(QStringLiteral("waiting")).toBool());
    }
    // What a window without the answer can do, and what it does not say.
    void isWaiting() const {
        assert(runtime->isWaiting() && !runtime->hasAnswered() && !runtime->isConnected() && runtime->startedAtMs() == 0u);
        assert(runtime->nodeStatus().value(QStringLiteral("waiting")).toBool());
        // What the session's own files say is there: with it, the installed apps can be read once logosd answers.
        assert(runtime->ctlSocketPath() == socket && runtime->activeSessionDir() == dir.path() && runtime->hasPackageManager());
        // lcn_call runs from an earlier moment of the session. It cannot be asked either: without logosd it does not answer.
        const played::Silent lcnCall(runtime->cliSocketPath());
        QElapsedTimer took;
        took.start();
        for (const auto& read : {&LcnCoreRuntime::listInstalledPackages, &LcnCoreRuntime::listAvailablePackages}) {
            QString why;
            assert((runtime.get()->*read)(&why).isEmpty() && !why.isEmpty());   // not "there are none"
        }
        QString why;
        assert(runtime->listGrants({}, &why).isEmpty() && !why.isEmpty());
        why.clear();
        assert(!runtime->uninstallPackage(QStringLiteral("app"), QStringLiteral("1.0.0"), &why) && !why.isEmpty());
        why.clear();
        assert(!runtime->recoverModule(QStringLiteral("app_view"), &why) && !why.isEmpty());
        why.clear();
        assert(!runtime->ensureInstanceRunning(QStringLiteral("app"), QStringLiteral("app"), 10000, &why) && !why.isEmpty());
        assert(!runtime->loadModule(QStringLiteral("app")) && !runtime->lastStartError(QStringLiteral("app")).isEmpty());
        assert(!runtime->unloadModule(QStringLiteral("app")) && !runtime->moduleRuns(QStringLiteral("basecamp_view")));
        assert(runtime->allStats().isEmpty() && !runtime->daemonInfo());
        assert(took.elapsed() < 2000);   // the window's own thread does not wait with it
    }
};

void anAnswerInTime() {
    Session s;
    played::Logosd logosd(s.socket);
    s.runtime->start();
    s.isKnown();
    assert(logosd.asked("stop_module") == 1);   // the view that a former Basecamp left running
    letRun(200);
    assert(s.lateAnswers == 0 && logosd.asked("daemon-info") == 1);
}

void anAnswerThatComesLate() {
    Session s;
    played::Logosd logosd(s.socket);
    logosd.hold();
    s.runtime->start();
    s.isWaiting();
    until("asked again", [&] { return logosd.asked("daemon-info") == 2; });
    letRun(500);   // longer than the start waited
    s.isWaiting();
    // One question stays open, and nothing else takes one of logosd's connections.
    assert(logosd.asked("daemon-info") == 2 && logosd.asked() == 2 && s.lateAnswers == 0);
    logosd.letAnswer();
    until("the late answer", [&] { return s.lateAnswers == 1; });
    s.isKnown();
    assert(logosd.asked("stop_module") == 0);   // the person may have opened that view meanwhile
    letRun(200);
    assert(s.lateAnswers == 1 && logosd.asked("daemon-info") == 2);
}

void aLogosdThatRefusesFirst() {
    Session s;
    played::Logosd logosd(s.socket);
    logosd.refusals = 3;
    s.runtime->start();
    s.isWaiting();
    until("the late answer", [&] { return s.lateAnswers == 1; });
    s.isKnown();
    assert(logosd.asked("daemon-info") == 4);
}

void aSocketThatComesLate() {
    Session s;
    s.runtime->start();
    s.isWaiting();
    letRun(100);
    played::Logosd logosd(s.socket);
    until("the late answer", [&] { return s.lateAnswers == 1; });
    s.isKnown();
}

void anAnswerThatNobodyWaitsForAnyMore() {
    for (const bool freed : {false, true}) {
        Session s;
        played::Logosd logosd(s.socket);
        logosd.hold();
        s.runtime->start();
        until("asked again", [&] { return logosd.asked("daemon-info") == 2; });
        if (freed) s.runtime.reset();
        else s.runtime->endAsking();
        logosd.letAnswer();
        assert(logos::lcn::workers::waitAll(10000));
        letRun(200);
        assert(s.lateAnswers == 0 && logosd.asked("daemon-info") == 2);
        assert(freed || !s.runtime->hasAnswered());
    }
}

// The lists of modules are read on several threads: an answer that comes late is from before the one that is there.
void anOlderListThatComesLast() {
    Session s;
    played::Logosd logosd(s.socket);
    s.runtime->start();
    s.isKnown();
    const auto asked = logosd.asked("list_modules");
    logosd.holdNext();
    logos::lcn::workers::start([&] { s.runtime->refreshModules(); });
    until("the first question", [&] { return logosd.asked("list_modules") == asked + 1; });
    logosd.setModules({"new_module"});
    s.runtime->refreshModules();
    const QStringList now{QStringLiteral("new_module")};
    assert(s.runtime->knownModulesAsRead() == now && s.runtime->moduleRunsAsRead(QStringLiteral("new_module")));
    logosd.letAnswer();
    assert(logos::lcn::workers::waitAll(10000));
    assert(s.runtime->knownModulesAsRead() == now && s.runtime->moduleRunsAsRead(QStringLiteral("new_module")));
    // What was read is told without another question.
    assert(logosd.asked("list_modules") == asked + 2);
}

// The window went over to another logosd: the list that the first one still owes is not the second one's.
void aListOfTheLogosdBefore() {
    Session s, other;
    played::Logosd logosd(s.socket), second(other.socket);
    second.setModules({"other_module"});
    s.runtime->start();
    s.isKnown();
    const auto asked = logosd.asked("list_modules");
    logosd.holdNext();
    logos::lcn::workers::start([&] { s.runtime->refreshModules(); });
    until("the question", [&] { return logosd.asked("list_modules") == asked + 1; });
    logos::lcn::NodeConnectionConfig c;
    c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
    c.sessionDir = other.dir.path();
    c.firstAnswerMs = 200;
    c.askAgainMs = 10;
    second.hold();
    assert(!s.runtime->switchNodeMode(c) && s.runtime->isWaiting());
    logosd.letAnswer();
    assert(logos::lcn::workers::waitAll(10000));
    assert(!s.runtime->hasModules());
    second.letAnswer();
    until("the second one's answer", [&] { return s.lateAnswers == 1; });
    s.runtime->refreshModules();
    assert(s.runtime->moduleRunsAsRead(QStringLiteral("other_module")) && !s.runtime->moduleRunsAsRead(QStringLiteral("basecamp_view")));
}

// The window left its logosd for one of its own, which cannot start. The one that it left still answers, and is not asked any more.
void aLogosdOfItsOwnThatCannotStart() {
    Session s;
    played::Logosd logosd(s.socket);
    s.runtime->start();
    s.isKnown();
    QFile inTheWay(s.dir.path() + QStringLiteral("/f"));   // where its folder would be: it ends before any program starts
    const bool made = inTheWay.open(QIODevice::WriteOnly);
    assert(made);
    logos::lcn::NodeConnectionConfig c;
    c.mode = logos::lcn::NodeConnectionMode::ManagedLocal;
    c.sessionDir = inTheWay.fileName();
    const int asked = logosd.asked();
    QString why;
    assert(!s.runtime->switchNodeMode(c, &why) && !why.isEmpty() && !s.runtime->isWaiting());
    s.runtime->refreshModules();   // as the window does every two seconds
    assert(s.runtime->allStats().isEmpty());
    assert(!s.runtime->hasModules() && s.runtime->knownModulesAsRead().isEmpty());
    assert(logosd.asked() == asked);
}

}  // namespace

int main(int argc, char** argv) {
    QCoreApplication app(argc, argv);
#if defined(_WIN32)
    WSADATA wsa{};
    assert(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
#endif
    for (const auto& [name, test] : std::initializer_list<std::pair<const char*, void (*)()>>{
             {"an answer in time", anAnswerInTime}, {"an answer that comes late", anAnswerThatComesLate},
             {"a logosd that refuses first", aLogosdThatRefusesFirst}, {"a socket that comes late", aSocketThatComesLate},
             {"an answer that nobody waits for any more", anAnswerThatNobodyWaitsForAnyMore}, {"an older list that comes last", anOlderListThatComesLast},
             {"a list of the logosd before", aListOfTheLogosdBefore}, {"a logosd of its own that cannot start", aLogosdOfItsOwnThatCannotStart}}) {
        std::cout << "== " << name << std::endl;
        test();
    }
    std::cout << "tst_late_logosd: ALL PASSED\n";
    return 0;
}

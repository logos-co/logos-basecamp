// tst_form_b_trusted_dialog.cpp: Stage `B1-B` unit & security tests (`G1263`, `G1266`, `Q4`,
// `O15`, `NC-B1-9`, `G1109`, `G1476`):
//   1. `WindowRestartDialog`: window-modal, "Not now" default, its words whole and as plain text, each
//      answer once, fail-closed when `trust_dialog` returns nullptr. And what the answers of logosd and
//      core mean for an app's opening (`SharedWindowOpening.h`).
//   2. Form B trusted-dialog keyboard/shortcut isolation (`O15`, Fable §7, `NC-B1-9`):
//      with real `LcnQt::guard_widgets` (`lcn::qt::trustDialog`), opening `WindowRestartDialog`
//      sets `anyTrustedDialogOpen() == true` and blocks view `QShortcut`s; closing restores state;
//      planted control proves an untrusted dialog leaves `anyTrustedDialogOpen() == false` and lets
//      the view shortcut fire.
//   3. `FormBViewManager` over mock `lcn_form_b_host_v1_t`: synchronous `register_embedder`,
//      already-live view replay + `acquire_surface`, `setActiveView`/`clearActiveView`/`setDensity`,
//      synchronous `G1109` `on_surface_withdraw` releasing surface holds BEFORE returning,
//      `on_quit_requested` -> `quitRequested()`, and `teardownWindow` -> `teardown_embedder`.

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#endif

#include "../support/PlayedLogosd.h"
#include "dialogs/TrustedDialogUtil.h"
#include "dialogs/WindowRestartDialog.h"
#include "views/FormBViewManager.h"
#include "SharedWindowOpening.h"
#include "ShellRuntimeAdapter.h"

#include <lcn/form_b_host.h>
#include <lcn/qt/TrustedDialog.h>
#include <lcn/trusted_qt_host.h>
#include <logos/sdk/cbor.hpp>

#include <QApplication>
#include <QDir>
#include <QKeyEvent>
#include <QLabel>
#include <QPushButton>
#include <QShortcut>
#include <QTemporaryDir>
#include <QVBoxLayout>
#include <QWidget>

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstring>
#include <iostream>
#include <array>
#include <map>
#include <string>
#if !defined(_WIN32)
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif
#include <thread>
#include <vector>

namespace {

void* realTrustDialogAdapter(void*, void* rawDlg) {
    return lcn::qt::trustDialog(static_cast<QDialog*>(rawDlg));
}

void testWindowRestartDialog() {
    QWidget parentWin;
    parentWin.resize(640, 480);

    lcn_trusted_qt_host_v1_t host{};
    host.size = sizeof(host);
    host.version = LCN_TRUSTED_QT_HOST_VERSION;
    host.trust_dialog = &realTrustDialogAdapter;

    using logos::dialogs::WindowRestartDialog;
    WindowRestartDialog dlg(QStringLiteral("<b>storage</b>"), &parentWin, &host);
    assert(dlg.isTrusted());
    assert(dlg.windowModality() == Qt::WindowModal);
    assert(!dlg.testAttribute(Qt::WA_DeleteOnClose));
    assert(dlg.notNowButton()->isDefault() && dlg.notNowButton()->text() == QStringLiteral("Not now"));
    assert(!dlg.restartButton()->isDefault() && dlg.restartButton()->text() == QStringLiteral("Restart window"));
    auto* heading = dlg.findChild<QLabel*>(QStringLiteral("windowRestartHeading"));
    auto* body = dlg.findChild<QLabel*>(QStringLiteral("windowRestartBody"));
    assert(heading && heading->textFormat() == Qt::PlainText && body && body->textFormat() == Qt::PlainText);
    assert(heading->text() == QStringLiteral("Restart the window to open \"<b>storage</b>\"?"));
    assert(body->text() == QStringLiteral(
        "Logos Basecamp's window cannot take in another app until it has restarted. The window closes with all open apps, then comes back "
        "and opens this app. If it is not back within a minute, start Logos Basecamp again."));
    // It asks for no trust: the install did.
    for (const QLabel* label : dlg.findChildren<QLabel*>()) assert(!label->text().contains(QStringLiteral("trust"), Qt::CaseInsensitive));

    // Each answer once, and no second one after it.
    int restarts = 0, postponed = 0;
    const auto count = [&](WindowRestartDialog& d) {
        QObject::connect(&d, &WindowRestartDialog::restartChosen, [&]() { ++restarts; });
        QObject::connect(&d, &WindowRestartDialog::postponed, [&]() { ++postponed; });
        d.open();
    };
    count(dlg);
    dlg.restartButton()->click();
    dlg.reject();
    assert(restarts == 1 && postponed == 0 && dlg.result() == QDialog::Rejected);
    WindowRestartDialog closed(QStringLiteral("storage"), &parentWin, &host);
    count(closed);
    closed.close();   // as by its title bar
    closed.reject();
    assert(restarts == 1 && postponed == 1);

    // Fail-closed when trust_dialog hook is missing/returns null.
    logos::dialogs::setDefaultTrustDialogHook({});
    lcn_trusted_qt_host_v1_t badHost{};
    badHost.size = sizeof(badHost);
    badHost.version = LCN_TRUSTED_QT_HOST_VERSION;
    badHost.trust_dialog = nullptr;
    WindowRestartDialog untrustedDlg(QStringLiteral("storage"), &parentWin, &badHost);
    assert(!untrustedDlg.isTrusted());

    std::cout << "[PASS] testWindowRestartDialog\n";
}

// [G1476] An installed app opens without a question of trust, and the shell only follows the answers.
void testOpeningInTheSharedWindow() {
    using logos::shell::OpeningStep;
    using logos::shell::SharedWindowOpening;
    const std::string older = "running Module Host for host group ui predates the group's current definition";

    // Let in just now: the running program takes it, or no program runs. If it cannot, only a restart helps.
    assert(SharedWindowOpening().admitted(false, false) == OpeningStep::Start);
    assert(SharedWindowOpening().admitted(false, true) == OpeningStep::NeedsRestart);
    // A member before: core says at the start whether the program can take it. An older logosd says `restart_required` whenever the
    // window runs, and a restart for that would never end.
    assert(SharedWindowOpening().admitted(true, true) == OpeningStep::Start);

    // Core decides at the start.
    SharedWindowOpening plain;
    assert(plain.started(true, "") == OpeningStep::Wait);
    assert(plain.started(false, older) == OpeningStep::NeedsRestart);
    assert(plain.started(false, "execution in host group ui is not authorised") == OpeningStep::Failed);
    assert(plain.started(false, "") == OpeningStep::Failed);

    // The Module Loader ended the start: once more, and only once.
    SharedWindowOpening again;
    assert(again.started(false, "loader-realization-failed") == OpeningStep::StartAgain);
    assert(again.started(false, "loader-realization-failed") == OpeningStep::Failed);
    assert(SharedWindowOpening().started(false, "initialization-failed") == OpeningStep::Failed);
    SharedWindowOpening olderThen;
    assert(olderThen.started(false, "loader-realization-failed") == OpeningStep::StartAgain);
    assert(olderThen.started(false, older) == OpeningStep::NeedsRestart);

    // Core takes nobody new in while another app is just leaving [G1477], nor starts a view whose last run has not ended [G1515]: the same
    // start again, longer than an app may take to leave.
    using logos::shell::passesByItself;
    const std::string leaving = "a member of host group ui is stopping";
    const std::string noAnswer = "the authorization of a member of host group ui could not be asked for again";
    const std::string stale = "the decisions on the members of its host group kept going stale";
    const std::string itself = "the module instance is stopping", cleanup = "cleanup of the previous realization is pending";
    static_assert(logos::shell::kTryEveryMs * logos::shell::kMostTries > 10'000 && logos::shell::kTryEveryMs * logos::shell::kMostTries < 20'000);
    SharedWindowOpening busy;
    for (int i = 0; i < logos::shell::kMostTries; ++i)
        assert(busy.started(false, std::array{leaving, noAnswer, stale, itself, cleanup}[i % 5]) == OpeningStep::TryAgainSoon);
    assert(busy.started(false, leaving) == OpeningStep::Failed && busy.started(false, itself) == OpeningStep::Failed);
    // Each answer counts for itself: it opens, it could not leave after all, or something else is wrong.
    const std::map<std::string, OpeningStep> next{{"", OpeningStep::Wait}, {older, OpeningStep::NeedsRestart}, {"initialization-failed", OpeningStep::Failed}};
    for (const auto& [why, step] : next) {
        for (const std::string& first : {leaving, itself, cleanup}) {
            SharedWindowOpening then;
            assert(then.started(false, first) == OpeningStep::TryAgainSoon && then.started(why.empty(), why) == step);
        }
    }
    // Not these: an app that cannot leave, and what core says about the app itself.
    for (const char* why : {"running Module Host for host group ui predates the group's current definition, and its member x cannot leave it",
                            "execution in host group ui is not authorised", "the Runtime is shutting down", ""})
        assert(!passesByItself(why));

    // The window has just restarted for this app, so nobody is asked for the same again.
    SharedWindowOpening after(true);
    assert(after.admitted(false, true) == OpeningStep::RestartInVain);
    assert(after.started(false, older) == OpeningStep::RestartInVain);
    assert(after.admitted(true, true) == OpeningStep::Start && after.started(true, "") == OpeningStep::Wait);
    // That holds until the app starts or fails for another reason. Another try or the same refusal does not end it.
    using logos::shell::endsTheRestart;
    assert(endsTheRestart(OpeningStep::Wait) && endsTheRestart(OpeningStep::Failed));
    for (const OpeningStep step : {OpeningStep::Start, OpeningStep::StartAgain, OpeningStep::TryAgainSoon, OpeningStep::NeedsRestart,
                                   OpeningStep::RestartInVain})
        assert(!endsTheRestart(step));

    // How a start that failed is told from one that went well: by the state in its answer.
    const auto answer = [](std::vector<logos::sdk::cbor::Entry> entries) {
        return logos::shell::readStartAnswer(logos::sdk::cbor::encode(logos::sdk::cbor::Value::map(std::move(entries))));
    };
    using logos::sdk::cbor::Entry;
    using logos::sdk::cbor::Value;
    assert(!answer({Entry{Value::text("state"), Value::text("ready")}}).endedInError);
    assert(answer({Entry{Value::text("state"), Value::text("error")}}).endedInError);
    const auto refused = answer({Entry{Value::text("error"), Value::map({Entry{Value::text("code"), Value::text("stale-revision")}})}});
    assert(!refused.endedInError && refused.refusal == QStringLiteral("stale-revision"));
    const auto nothing = logos::shell::readStartAnswer({});
    assert(!nothing.endedInError && nothing.refusal.isEmpty());

    std::cout << "[PASS] testOpeningInTheSharedWindow\n";
}

void testFormBTrustedDialogKeyboardIsolation() {
    QWidget mainWin;
    mainWin.resize(640, 480);
    auto* layout = new QVBoxLayout(&mainWin);
    auto* fakeView = new QWidget(&mainWin);
    fakeView->setObjectName(QStringLiteral("simulatedFormBView"));
    layout->addWidget(fakeView);

    // Simulated hostile Form B view shortcut in the shared host window.
    int viewShortcutFired = 0;
    auto* viewShortcut = new QShortcut(QKeySequence(Qt::CTRL | Qt::Key_K), fakeView);
    viewShortcut->setContext(Qt::ApplicationShortcut);
    QObject::connect(viewShortcut, &QShortcut::activated, [&]() { ++viewShortcutFired; });

    mainWin.show();
    QCoreApplication::processEvents();

    lcn_trusted_qt_host_v1_t host{};
    host.size = sizeof(host);
    host.version = LCN_TRUSTED_QT_HOST_VERSION;
    host.trust_dialog = &realTrustDialogAdapter;

    assert(!lcn::qt::anyTrustedDialogOpen());
    logos::dialogs::WindowRestartDialog dlg(QStringLiteral("evil-app"), &mainWin, &host);
    assert(dlg.isTrusted());
    dlg.open();
    QCoreApplication::processEvents();

    // While trusted dialog is open, single-image `LcnQt::guard_widgets` MUST report open
    // and intercept application-wide shortcuts aimed at the shared view!
    assert(lcn::qt::anyTrustedDialogOpen());
    {
        QKeyEvent press(QEvent::ShortcutOverride, Qt::Key_K, Qt::ControlModifier);
        QCoreApplication::sendEvent(&dlg, &press);
        QKeyEvent key(QEvent::KeyPress, Qt::Key_K, Qt::ControlModifier);
        QCoreApplication::sendEvent(&dlg, &key);
        QCoreApplication::processEvents();
    }
    assert(viewShortcutFired == 0);

    dlg.reject();
    QCoreApplication::processEvents();
    assert(!lcn::qt::anyTrustedDialogOpen());

    // Planted control (NC-B1-9): a raw dialog WITHOUT `lcn::qt::trustDialog` leaves
    // `anyTrustedDialogOpen() == false` (proving `trustDialog` is what enforces isolation).
    QDialog rawDlg(&mainWin);
    rawDlg.setWindowModality(Qt::WindowModal);
    rawDlg.open();
    QCoreApplication::processEvents();
    assert(!lcn::qt::anyTrustedDialogOpen());
    rawDlg.reject();
    QCoreApplication::processEvents();

    std::cout << "[PASS] testFormBTrustedDialogKeyboardIsolation\n";
}

struct MockFormBHostState {
    lcn_form_b_embedder_callbacks_t cbs{};
    void* user = nullptr;
    bool registered = false;
    std::map<std::uint64_t, QWidget*> widgets;
    std::map<std::uint64_t, int> holds;
    std::uint64_t activeSurface = 0;
    std::string lastDensity;
    bool teardownCalled = false;
    void* teardownWin = nullptr;
};

void testFormBViewManagerLifecycleAndG1109() {
    MockFormBHostState state;
    QWidget viewWidget1;
    viewWidget1.setObjectName(QStringLiteral("mockFormBQuickWidget1"));
    state.widgets[101] = &viewWidget1;

    lcn_form_b_host_v1_t host{};
    host.size = sizeof(host);
    host.version = LCN_FORM_B_HOST_VERSION;
    host.host_ctx = &state;
    host.register_embedder = [](void* ctx, const lcn_form_b_embedder_callbacks_t* cbs, void* user) -> int {
        auto* s = static_cast<MockFormBHostState*>(ctx);
        if (cbs == nullptr) {
            s->registered = false;
            s->cbs = {};
            s->user = nullptr;
            return 0;
        }
        s->registered = true;
        s->cbs = *cbs;
        s->user = user;
        // Replay already-live view surface synchronously during register_embedder (`form_b_host.h:68`).
        lcn_form_b_surface_info_t info{};
        info.size = sizeof(info);
        info.surface_id = 101;
        info.member_seq = 2;
        info.module_name = "storage_ui_view";
        info.instance_id = "storage_ui_view";
        info.title = "Storage";
        if (s->cbs.on_surface_registered) {
            s->cbs.on_surface_registered(s->user, &info);
        }
        return 0;
    };
    host.acquire_surface = [](void* ctx, uint64_t sid) -> void* {
        auto* s = static_cast<MockFormBHostState*>(ctx);
        auto it = s->widgets.find(sid);
        if (it == s->widgets.end()) return nullptr;
        s->holds[sid] += 1;
        return it->second;
    };
    host.release_surface = [](void* ctx, uint64_t sid) -> int {
        auto* s = static_cast<MockFormBHostState*>(ctx);
        if (s->holds[sid] <= 0) return -1;
        s->holds[sid] -= 1;
        return 0;
    };
    host.set_surface_active = [](void* ctx, uint64_t sid, int active) -> int {
        auto* s = static_cast<MockFormBHostState*>(ctx);
        s->activeSurface = active ? sid : 0;
        return 0;
    };
    host.set_density = [](void* ctx, const char* density) -> int {
        auto* s = static_cast<MockFormBHostState*>(ctx);
        s->lastDensity = density ? density : "";
        return 0;
    };
    host.teardown_embedder = [](void* ctx, void* win, void*) {
        auto* s = static_cast<MockFormBHostState*>(ctx);
        s->teardownCalled = true;
        s->teardownWin = win;
        s->registered = false;
    };

    lcn_trusted_qt_host_v1_t trustedHost{};
    trustedHost.size = sizeof(trustedHost);
    trustedHost.version = LCN_TRUSTED_QT_HOST_VERSION;
    trustedHost.trust_dialog = &realTrustDialogAdapter;

    QTemporaryDir tmp;
    assert(tmp.isValid());
    QWidget mainWin;

    logos::views::FormBViewManager mgr(
        &host, &trustedHost, &mainWin, tmp.path() + QStringLiteral("/form-b-saves.cbor"), true);

    QString mountedMod;
    QWidget* mountedW = nullptr;
    QObject::connect(&mgr, &logos::views::FormBViewManager::viewSurfaceMounted,
                     [&](const QString& mod, const QString&, QWidget* w) {
                         mountedMod = mod;
                         mountedW = w;
                     });

    bool unmountedSync = false;
    int holdCountDuringUnmountSignal = -1;
    QObject::connect(&mgr, &logos::views::FormBViewManager::viewSurfaceUnmounted,
                     [&](const QString& mod, const QString&) {
                         unmountedSync = (mod == QLatin1String("storage_ui_view"));
                         holdCountDuringUnmountSignal = state.holds[101];
                     });

    bool quitSignalled = false;
    QObject::connect(&mgr, &logos::views::FormBViewManager::quitRequested,
                     [&]() { quitSignalled = true; });

    QString err;
    assert(mgr.start(&err));
    assert(mgr.isRunning());
    assert(state.registered);
    assert(mountedMod == QLatin1String("storage_ui_view"));
    assert(mountedW == &viewWidget1);
    assert(state.holds[101] == 1);
    assert(mgr.openViewCount() == 1);
    assert(mgr.surfaceWidget(QStringLiteral("storage_ui_view"), QStringLiteral("storage_ui_view")) == &viewWidget1);

    assert(mgr.setActiveView(QStringLiteral("storage_ui_view"), QStringLiteral("storage_ui_view")));
    assert(state.activeSurface == 101);
    mgr.clearActiveView();
    assert(state.activeSurface == 0);
    assert(mgr.setDensity(QStringLiteral("compact")));
    assert(state.lastDensity == "compact");

    // Simulate macOS Cmd-Q / Dock Quit callback from `lcn-qt-host`!
    assert(state.cbs.on_quit_requested != nullptr);
    state.cbs.on_quit_requested(state.user);
    assert(quitSignalled);

    // Simulate G1109 synchronous withdraw: MUST emit `viewSurfaceUnmounted` AND release hold
    // BEFORE `on_surface_withdraw` returns (zero dangling holds!).
    lcn_form_b_surface_info_t wInfo{};
    wInfo.size = sizeof(wInfo);
    wInfo.surface_id = 101;
    wInfo.module_name = "storage_ui_view";
    wInfo.instance_id = "storage_ui_view";
    state.cbs.on_surface_withdraw(state.user, &wInfo);
    assert(unmountedSync);
    assert(holdCountDuringUnmountSignal == 1);
    assert(state.holds[101] == 0);
    assert(mgr.openViewCount() == 0);

    mgr.teardownWindow(&mainWin, nullptr);
    assert(state.teardownCalled);
    assert(state.teardownWin == &mainWin);
    assert(!mgr.isRunning());

    std::cout << "[PASS] testFormBViewManagerLifecycleAndG1109\n";
}

// [B1B-R1] Verify Managed Form B Quit sends `shutdown_runtime` directly (NEVER `stop-group("ui")`
// first, which would kill `lcn-qt-host` before `shutdown_runtime` executes and orphan `logosd`),
// while External Form B Quit sends `stop-group("ui")` (with `force: true` escalation fallback) and
// NEVER `shutdown_runtime`, and External Form A Quit sends `stop_module("shell")`.
void testFormBManagedVsExternalQuitWire() {
    using logos::sdk::cbor::Entry;
    using logos::sdk::cbor::Kind;
    using logos::sdk::cbor::Value;
    using logos::shell::QuitAction;

    assert(logos::shell::selectQuitAction(/*managed=*/true, /*formB=*/true) == QuitAction::ShutdownRuntime);
    assert(logos::shell::selectQuitAction(/*managed=*/true, /*formB=*/false) == QuitAction::ShutdownRuntime);
    assert(logos::shell::selectQuitAction(/*managed=*/false, /*formB=*/true) == QuitAction::StopUiGroup);
    assert(logos::shell::selectQuitAction(/*managed=*/false, /*formB=*/false) == QuitAction::StopShellModule);

    QTemporaryDir tmp;
    assert(tmp.isValid());
#if !defined(_WIN32)
    ::chmod(tmp.path().toUtf8().constData(), 0700);
#endif
    const std::string sockPath = QDir::toNativeSeparators(tmp.path() + QStringLiteral("/ctl.sock")).toStdString();

    struct RecordedCmd {
        std::string op;
        std::string rcMethod;
        std::string group;
        std::string instance;
        bool force = false;
    };
    std::vector<RecordedCmd> recorded;
    std::atomic<bool> failFirstStopGroup{false};
    std::atomic<bool> refuseDaemonInfo{true};
    std::atomic<int> expectedConns{8};

#if defined(_WIN32)
    WSADATA wsa{};
    assert(::WSAStartup(MAKEWORD(2, 2), &wsa) == 0);
    const SOCKET listenFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listenFd != INVALID_SOCKET);
    SOCKADDR_UN addr{};
    addr.sun_family = AF_UNIX;
    assert(sockPath.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);
    assert(::bind(listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    assert(::listen(listenFd, 8) == 0);
    auto closeSock = [](SOCKET s) { ::closesocket(s); };
    auto isBadSock = [](SOCKET s) { return s == INVALID_SOCKET; };
#else
    const int listenFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(listenFd >= 0);
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    assert(sockPath.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, sockPath.c_str(), sockPath.size() + 1);
    assert(::bind(listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
    assert(::chmod(sockPath.c_str(), 0600) == 0);
    assert(::listen(listenFd, 8) == 0);
    auto closeSock = [](int s) { ::close(s); };
    auto isBadSock = [](int s) { return s < 0; };
#endif

    std::thread server([&]() {
        int handled = 0;
        while (handled < expectedConns.load()) {
            const auto cfd = ::accept(listenFd, nullptr, nullptr);
            if (isBadSock(cfd)) break;
            ++handled;
            std::uint8_t hdr[4]{};
            int got = 0;
            while (got < 4) {
                const int n = static_cast<int>(::recv(cfd, reinterpret_cast<char*>(hdr + got), 4 - got, 0));
                if (n <= 0) break;
                got += n;
            }
            const auto lenOpt = logos::lcn::decodeFrameLength(hdr);
            assert(lenOpt.has_value());
            std::vector<std::uint8_t> body(*lenOpt);
            std::size_t off = 0;
            while (off < body.size()) {
                const int n = static_cast<int>(
                    ::recv(cfd, reinterpret_cast<char*>(body.data() + off), static_cast<int>(body.size() - off), 0));
                if (n <= 0) break;
                off += static_cast<std::size_t>(n);
            }
            const auto env = logos::sdk::cbor::decode(body);
            assert(env && env->is(Kind::Map));
            const Value* cmd = env->find("command");
            assert(cmd && cmd->is(Kind::Map));

            RecordedCmd rc;
            if (const Value* op = cmd->find("op"); op && op->is(Kind::Text)) {
                rc.op = std::string(op->text_view());
            }
            if (const Value* m = cmd->find("method"); m && m->is(Kind::Text)) {
                rc.rcMethod = std::string(m->text_view());
            }
            if (const Value* p = cmd->find("params"); p && p->is(Kind::Bytes)) {
                if (const auto params = logos::sdk::cbor::decode(p->data()); params && params->find("instance"))
                    rc.instance = std::string(params->find("instance")->text_view());
            }
            if (const Value* g = cmd->find("group"); g && g->is(Kind::Text)) {
                rc.group = std::string(g->text_view());
            }
            if (const Value* f = cmd->find("force"); f && f->is(Kind::Bool)) {
                rc.force = f->as_bool();
            }
            recorded.push_back(rc);

            std::vector<std::uint8_t> resultCbor;
            if (rc.op == "stop-group") {
                const bool ended = !(failFirstStopGroup.exchange(false) && !rc.force);
                resultCbor = logos::sdk::cbor::encode(Value::map({
                    Entry{Value::text("forced"), Value::boolean(rc.force)},
                    Entry{Value::text("group"), Value::text(rc.group)},
                    Entry{Value::text("host_ended"), Value::boolean(ended)},
                    Entry{Value::text("stopped"), Value::array({Value::text("shell")})},
                }));
            } else {
                resultCbor = logos::sdk::cbor::encode(Value::map({}));
            }

            const auto replyBody = logos::sdk::cbor::encode(Value::map({
                Entry{Value::text("deployment"), Value::text("production")},
                Entry{Value::text("outcome"),
                      Value::map({
                          Entry{Value::text("result"), Value::bytes(resultCbor)},
                          Entry{Value::text("status"),
                                Value::text(rc.op == "daemon-info" && refuseDaemonInfo ? "error" : "ok")},
                      })},
                Entry{Value::text("protocol"), Value::text(logos::lcn::kCtlProtocol)},
            }));
            const auto frame = logos::lcn::encodeFramedMessage(replyBody);
            std::size_t sent = 0;
            while (sent < frame.size()) {
                const int n = static_cast<int>(::send(
                    cfd, reinterpret_cast<const char*>(frame.data() + sent), static_cast<int>(frame.size() - sent), 0));
                if (n <= 0) break;
                sent += static_cast<std::size_t>(n);
            }
            closeSock(cfd);
        }
        closeSock(listenFd);
    });

    logos::lcn::DaemonCtlClient ctl(sockPath);

    // 1. Managed Form B quit: MUST send `shutdown_runtime` directly (1 call, ZERO `stop-group`!)
    assert(logos::shell::executeQuitAction(logos::shell::selectQuitAction(true, true), ctl));

    // 2. External Form B quit with graceful `host_ended=false` -> escalates to `force=true` (2 calls, ZERO `shutdown_runtime`!)
    failFirstStopGroup.store(true);
    assert(logos::shell::executeQuitAction(logos::shell::selectQuitAction(false, true), ctl));

    // 3. External Form A quit: MUST send `stop_module` (1 call, ZERO `stop-group` / `shutdown_runtime`)
    assert(logos::shell::executeQuitAction(logos::shell::selectQuitAction(false, false), ctl));

    // 4. The same after an update of Basecamp: the shell is another instance.
    assert(logos::shell::executeQuitAction(logos::shell::selectQuitAction(false, false), ctl, "shell_g2"));

    // 5. The shell's Quit asks first, and sends nothing else to a `logosd` that does not answer that [G1483].
    logos::shell::ShellRuntimeAdapter adapter({}, sockPath, "managed");
    int failed = 0;
    QObject::connect(&adapter, &logos::shell::ShellRuntimeAdapter::quitFailed, [&failed] { ++failed; });
    const auto quits = [&](const auto& through) {
        adapter.requestQuit({});
        for (int i = 0; !through() && i < 2000; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(through());
    };
    quits([&] { return failed == 1; });
    assert(!adapter.quitRequested());
    refuseDaemonInfo = false;
    std::atomic<bool> served{false};
    std::thread waits([&] { server.join(); served = true; });
    quits([&] { return served.load(); });
    waits.join();
    assert(failed == 1 && recorded.size() == 8);
    assert(recorded[5].op == "daemon-info" && recorded[6].op == "daemon-info" && recorded[7].rcMethod == "shutdown_runtime");
    assert(recorded[3].instance == "shell" && recorded[4].rcMethod == "stop_module" && recorded[4].instance == "shell_g2");
    assert(recorded[0].op == "rc" && recorded[0].rcMethod == "shutdown_runtime");
    assert(recorded[1].op == "stop-group" && recorded[1].group == "ui" && !recorded[1].force);
    assert(recorded[2].op == "stop-group" && recorded[2].group == "ui" && recorded[2].force);
    assert(recorded[3].op == "rc" && recorded[3].rcMethod == "stop_module");

    std::cout << "[PASS] testFormBManagedVsExternalQuitWire\n";
}

// One Quit at a time, and the next one once logosd has not done it. Nobody is on this socket.
void testAQuitThatFailedCanBeAskedAgain() {
    logos::shell::ShellRuntimeAdapter adapter({}, "/nowhere/logosctl.sock", "managed");
    int failed = 0;
    int stopped = 0;   // a view that goes meanwhile is told of once Basecamp goes on
    QObject::connect(&adapter, &logos::shell::ShellRuntimeAdapter::quitFailed, [&failed] { ++failed; });
    for (int n = 1; n <= 2; ++n) {
        adapter.requestQuit({});
        adapter.requestQuit({});
        adapter.whenNotQuitting(&adapter, [&stopped] { ++stopped; });
        assert(adapter.quitRequested() && failed == n - 1 && stopped == 2 * (n - 1));
        for (int i = 0; failed < n && i < 2000; ++i) {
            QCoreApplication::processEvents();
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }
        assert(failed == n && !adapter.quitRequested() && stopped == 2 * n - 1);
        adapter.whenNotQuitting(&adapter, [&stopped] { ++stopped; });
        assert(stopped == 2 * n);
    }
    std::cout << "[PASS] testAQuitThatFailedCanBeAskedAgain\n";
}

// All of logosd's connections are in use: the Quit asks again, for its question and for the end itself [G1483].
void testAQuitWaitsForAFreeConnection() {
    QTemporaryDir tmp;
    assert(tmp.isValid());
#if !defined(_WIN32)
    ::chmod(tmp.path().toUtf8().constData(), 0700);
#endif
    const QString sock = tmp.path() + QStringLiteral("/ctl.sock");
    const std::string path = QDir::toNativeSeparators(sock).toStdString();
    played::Logosd logosd(sock);
    logos::shell::ShellRuntimeAdapter adapter({}, path, "managed");
    int failed = 0;
    QObject::connect(&adapter, &logos::shell::ShellRuntimeAdapter::quitFailed, [&failed] { ++failed; });
    logosd.refusals = 3;
    adapter.requestQuit({});
    played::until("the Quit", [&] { return failed > 0 || logosd.asked("shutdown_runtime") > 0; });
    assert(failed == 0 && logosd.asked("daemon-info") == 4 && logosd.asked("shutdown_runtime") == 1);

    logosd.refusals = 2;
    logos::lcn::DaemonCtlClient ctl(path);
    assert(logos::shell::executeQuitAction(logos::shell::selectQuitAction(true, true), ctl));
    assert(logosd.asked("shutdown_runtime") == 4);
    std::cout << "[PASS] testAQuitWaitsForAFreeConnection\n";
}

}  // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);

    testWindowRestartDialog();
    testOpeningInTheSharedWindow();
    testFormBTrustedDialogKeyboardIsolation();
    testFormBViewManagerLifecycleAndG1109();
    testFormBManagedVsExternalQuitWire();
    testAQuitThatFailedCanBeAskedAgain();
    testAQuitWaitsForAFreeConnection();

    std::cout << "tst_form_b_trusted_dialog: ALL PASSED\n";
    return 0;
}

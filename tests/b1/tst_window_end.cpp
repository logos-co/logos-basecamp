// The end of the shell's window (shell/WindowEnd.h): every part the window was given is freed once,
// and only when the window no longer uses it.
//
// The window here has the shape of the real one: its backend takes the intents host as its child,
// and its end still calls the host and the core, as Window::~Window does through beginShutdown().
// The Form B host here ends the window as FormBSurfaceRegistry::teardownEmbedder does: at once, or
// from a timer when a nested event loop is open.
#include "WindowEnd.h"

#include <QApplication>
#include <QEventLoop>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <cassert>
#include <iostream>

namespace {

struct Counts {
    int coreAlive = 0, coreFreed = 0;
    int hostAlive = 0, hostFreed = 0;
    int windowFreed = 0;
    bool partsAliveAtWindowEnd = false;
} counts;

struct Core {
    Core() { ++counts.coreAlive; }
    ~Core() { --counts.coreAlive; ++counts.coreFreed; }
};

struct IntentsHost : QObject {
    IntentsHost() { ++counts.hostAlive; }
    ~IntentsHost() override { --counts.hostAlive; ++counts.hostFreed; }
};

struct ShellWindow : QWidget {
    explicit ShellWindow(IntentsHost* host) : backend(new QObject) { host->setParent(backend); }
    ~ShellWindow() override {
        counts.partsAliveAtWindowEnd = counts.coreAlive == 1 && counts.hostAlive == 1;
        delete backend;
        ++counts.windowFreed;
    }
    QObject* backend;
};

void endAsQtHost(void*, void* window, void*) {
    QPointer<QWidget> w(static_cast<QWidget*>(window));
    if (!w) return;
    if (QThread::currentThread()->loopLevel() <= 1) {
        delete w.data();
        return;
    }
    auto* timer = new QTimer(qApp);
    timer->setInterval(5);
    QObject::connect(timer, &QTimer::timeout, qApp, [timer, w] {
        if (QThread::currentThread()->loopLevel() > 1) return;
        delete w.data();
        timer->deleteLater();
    });
    timer->start();
}

struct Shell {
    std::unique_ptr<Core> core = std::make_unique<Core>();
    QPointer<IntentsHost> host = new IntentsHost;
    std::unique_ptr<ShellWindow> window;

    // The order of ShellWindowController::teardown().
    bool end(logos::views::FormBViewManager* formB) {
        const QPointer<ShellWindow> late = logos::shell::endWindow(window, formB);
        logos::shell::freeIfUntaken(host);
        logos::shell::freeAfterWindow(late, std::move(core));
        return !late.isNull();
    }
};

struct FormB {
    lcn_form_b_host_v1_t host{};
    lcn_trusted_qt_host_v1_t trusted{};
    QTemporaryDir dir;
    std::unique_ptr<logos::views::FormBViewManager> views;

    explicit FormB(QWidget* window) {
        host.size = sizeof(host);
        host.version = LCN_FORM_B_HOST_VERSION;
        host.register_embedder = [](void*, const lcn_form_b_embedder_callbacks_t*, void*) -> int { return 0; };
        host.acquire_surface = [](void*, uint64_t) -> void* { return nullptr; };
        host.release_surface = [](void*, uint64_t) -> int { return 0; };
        host.set_surface_active = [](void*, uint64_t, int) -> int { return 0; };
        host.set_density = [](void*, const char*) -> int { return 0; };
        host.teardown_embedder = &endAsQtHost;
        trusted.size = sizeof(trusted);
        trusted.version = LCN_TRUSTED_QT_HOST_VERSION;
        trusted.trust_dialog = [](void*, void*) -> void* { return nullptr; };
        views = std::make_unique<logos::views::FormBViewManager>(
            &host, &trusted, window, dir.filePath(QStringLiteral("saves.cbor")), true);
        QString error;
        const bool started = views->start(&error);
        if (!started) std::cerr << error.toStdString() << "\n";
        assert(started && views->isRunning());
    }
};

void expectFreedOnce(const char* name) {
    assert(counts.windowFreed == 1);
    assert(counts.partsAliveAtWindowEnd);
    assert(counts.hostFreed == 1 && counts.hostAlive == 0);
    assert(counts.coreFreed == 1 && counts.coreAlive == 0);
    std::cout << "[PASS] " << name << "\n";
}

void testFormA() {
    counts = {};
    Shell shell;
    shell.window = std::make_unique<ShellWindow>(shell.host);
    assert(!shell.end(nullptr));
    expectFreedOnce("Form A: the window ends at once");
}

void testFormB() {
    counts = {};
    Shell shell;
    shell.window = std::make_unique<ShellWindow>(shell.host);
    FormB formB(shell.window.get());
    assert(!shell.end(formB.views.get()));
    expectFreedOnce("Form B: the Qt host ends the window at once");
}

// A stop that arrives while a dialog, a menu or a drag runs an event loop of its own.
void testFormBInNestedLoop() {
    counts = {};
    QTimer::singleShot(0, qApp, [] {
        QEventLoop nested;
        QTimer::singleShot(0, &nested, [&nested] {
            {
                Shell shell;
                shell.window = std::make_unique<ShellWindow>(shell.host);
                FormB formB(shell.window.get());
                assert(shell.end(formB.views.get()));
                // The window waits for the loop, and so do the parts it uses.
                assert(counts.windowFreed == 0);
                assert(counts.hostFreed == 0);
                assert(counts.coreFreed == 0);
            }  // the shell itself is gone here, before its window
            QTimer::singleShot(50, &nested, &QEventLoop::quit);
        });
        nested.exec();
        assert(counts.windowFreed == 0);
        QTimer::singleShot(100, qApp, &QCoreApplication::quit);
    });
    QCoreApplication::exec();
    expectFreedOnce("Form B: the window ends after a nested event loop");
}

// A thread still calls the core after the wait: the core stays, at once and with a late window.
void testCoreInUse() {
    counts = {};
    std::atomic<bool> go{false};
    logos::lcn::workers::start([&go] { while (!go) QThread::msleep(1); });
    {
        Shell shell;
        shell.window = std::make_unique<ShellWindow>(shell.host);
        assert(!shell.end(nullptr));
    }
    assert(counts.windowFreed == 1 && counts.hostFreed == 1);
    assert(counts.coreFreed == 0);
    {
        QWidget late;
        logos::shell::freeAfterWindow(&late, std::make_unique<Core>());
    }
    assert(counts.coreFreed == 0 && counts.coreAlive == 2);
    go = true;
    assert(logos::lcn::workers::waitAll(5000));
    std::cout << "[PASS] The core stays while a thread calls it\n";
}

// A start that ends before there is a window: nobody took the intents host.
void testNoWindow() {
    counts = {};
    Shell shell;
    assert(!shell.end(nullptr));
    assert(counts.windowFreed == 0);
    assert(counts.hostFreed == 1 && counts.hostAlive == 0);
    assert(counts.coreFreed == 1 && counts.coreAlive == 0);
    std::cout << "[PASS] No window: the shell frees the parts itself\n";
}

}  // namespace

int main(int argc, char** argv) {
    qputenv("QT_QPA_PLATFORM", "offscreen");
    QApplication app(argc, argv);
    app.setQuitOnLastWindowClosed(false);

    testFormA();
    testFormB();
    testFormBInNestedLoop();
    testNoWindow();
    testCoreInUse();

    std::cout << "tst_window_end: ALL PASSED\n";
    return 0;
}

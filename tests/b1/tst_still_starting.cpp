// tst_still_starting: what a start that waits goes by, and the window in which it says so (pure C++, no logosd).
// The window is the system's own on macOS and Windows, and opens for a moment; on Linux a script stands for `basecamp-notice`.
#undef NDEBUG   // the rows are asserts, and some of them do the work

#include "FileLock.h"
#include "LinkDelivery.h"
#include "OwnDaemon.h"
#include "Progress.h"
#include "StartupNotice.h"
#include "StillStarting.h"

#include <atomic>
#include <cassert>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <functional>
#include <iostream>
#include <iterator>
#include <string>
#include <thread>
#include <vector>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <commctrl.h>
#else
#include <signal.h>
#include <unistd.h>
#endif
#if defined(__APPLE__)
#include "macos_launcher.h"
#include "tst_still_starting_mac.h"
#endif

using namespace logos::launcher;
using namespace std::chrono_literals;
namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

std::string self;   // this program
fs::path work;      // a folder for the rows

void write(const fs::path& file, const std::string& text) {
    std::ofstream(file, std::ios::binary) << text;
    assert(fs::file_size(file) == text.size());
}

void until(const char* what, const std::function<bool()>& there, Clock::duration most = 20s) {
    for (const auto end = Clock::now() + most; !there(); std::this_thread::sleep_for(10ms)) {
        if (Clock::now() < end) continue;
        std::cerr << "not in time: " << what << "\n";
        std::abort();
    }
}

fs::path session(const std::string& name) {
    const fs::path s = work / name;
    fs::create_directories(s / "state" / "store");
    fs::create_directories(s / "logs");
    write(s / "state" / "store" / "runtime-state.cbor", "a");
    return s;
}

// The clock of these rows is given to it, a second at a time as a start looks more often than that.
void test_progress() {
    const fs::path s = session("progress"), store = s / "state" / "store";
    Clock::time_point now{};
    Progress p(s, 10s, now);
    const auto over = [&](int seconds) {
        bool so = false;
        for (int i = 0; i < seconds; ++i) so = p.over(now += 1s);
        return so;
    };
    assert(!over(10) && over(1) && over(1));

    // A step: a file more, one less, another size, another time, in the store or in the session's folder.
    write(store / "runtime-state.cbor.tmp", "b");
    assert(!over(11) && over(1));
    fs::remove(store / "runtime-state.cbor.tmp");
    assert(!over(11) && over(1));
    write(store / "runtime-state.cbor", "ab");
    assert(!over(11) && over(1));
    fs::last_write_time(store / "runtime-state.cbor", fs::last_write_time(store / "runtime-state.cbor") + 1s);
    assert(!over(11) && over(1));
    write(s / "daemon-config.cbor", "c");
    assert(!over(11) && over(1));

    // None: what a logosd at rest writes, and what an app writes into its own state.
    write(s / "logs" / "logosd.log", "a line");
    fs::create_directories(s / "state" / "modules" / "app");
    write(s / "state" / "modules" / "app" / "data", "d");
    assert(over(1));

    p.again(now);
    assert(!over(10) && over(1));

    // As after a step just now, although the last look was a while before.
    p.again(now += 900ms);
    assert(!p.over(now) && !over(10) && over(1));

    // The computer slept for a day: that is no day without a step.
    p.again(now);
    assert(!over(5) && !p.over(now += 24h) && !over(4) && over(1));

    // No session yet, and one that goes away.
    Progress none(work / "nowhere", 1s, now);
    assert(!none.over(now += 1s) && none.over(now += 1s));
    fs::remove_all(s);
    assert(!p.over(now += 1s) && !over(10) && over(1));
    assert(kLongestStepMs == 180000u);   // logosd's own longest is 120 s
    std::cout << "[PASS] test_progress\n";
}

void test_file_lock() {
    const fs::path file = work / "one.lock";
    FileLock a, b;
    assert(a.lock(file) && a.lock(file) && !b.lock(file) && fs::file_size(file) == 0u);
    b.grow();   // it holds none
    a.grow();
    a.grow();
    assert(fs::file_size(file) == 2u);
    a.unlock();
    assert(b.lock(file) && !a.lock(file) && fs::file_size(file) == 2u);
    b.grow();
    b.unlock();
    assert(fs::file_size(file) == 3u);
    assert(!a.lock(work / "no folder" / "one.lock"));
    std::cout << "[PASS] test_file_lock\n";
}

ProcessCommand me(std::vector<std::string> args) {
    ProcessCommand c;
    c.program = self;
    c.args = std::move(args);
    return c;
}

void test_commands() {
    // One that nobody needs any more is ended, also one that a request to stop would not end.
    for (const bool finish : {false, true}) {
        ProcessCommand c = me({"--stay"});
        c.finish = finish;
        const auto end = Clock::now() + 300ms;
        c.over = [end] { return Clock::now() > end; };
        const auto began = Clock::now();
        const ProcessResult r = runPosixProcess(c);
        assert(r.exitCode != 0 && Clock::now() - began < 20s);
    }
    ProcessCommand c = me({"--say", "words"});
    c.over = [] { return false; };
    const ProcessResult r = runPosixProcess(c);
    assert(r.exitCode == 0 && r.stdOut == "words");

#if !defined(_WIN32)
    // As with `logosctl call` and a logosd that hangs: the command ends, and what it gave its output to does not.
    c = me({"--leave-one"});
    const auto end = Clock::now() + 2s;
    c.over = [end] { return Clock::now() > end; };
    const auto began = Clock::now();
    const std::string left = runPosixProcess(c).stdOut;
    assert(!left.empty() && ::kill(std::stoi(left), SIGKILL) == 0 && Clock::now() - began < 20s);

    // One that takes no notice is ended for good after a while, also when it has closed its output long before.
    for (const std::string closed : {"", "closed"}) {
        const fs::path s = session("deaf" + closed);
        c = me({"--hang", s.string(), closed});
        c.over = [s] { return fs::exists(s / "up"); };
        const auto start = Clock::now();
        const int ended = runPosixProcess(c).exitCode;
        assert(ended == 128 + SIGKILL && Clock::now() - start > 4s && Clock::now() - start < 20s);
    }
#endif

    // Two threads begin programs. None gets the other's end of a pipe: else a short one would last as long as a long one.
    std::atomic<bool> enough{false};
    std::thread other([&] {
        while (!enough) {
            ProcessCommand stay = me({"--stay"});
            const auto end = Clock::now() + 700ms;
            stay.over = [&enough, end] { return enough || Clock::now() > end; };
            (void)runPosixProcess(stay);
        }
    });
    auto longest = 0ns;
    for (int i = 0; i < 60; ++i) {
        const auto began = Clock::now();
        assert(runPosixProcess(me({"--say", "x"})).stdOut == "x");
        longest = std::max(longest, std::chrono::nanoseconds(Clock::now() - began));
    }
    enough = true;
    other.join();
    std::cout << "[PASS] test_commands (longest " << longest / 1ms << " ms)\n";
}

// The logosd of a start that ends: `--hang` takes no notice of a request to stop, and writes a step each 100 ms while the file
// `steps` is there.
void test_stop() {
    const fs::path s = session("stop");
    const auto begin = [&](OwnDaemon& d, std::vector<std::string> args) {
        std::string why;
        fs::remove(s / "up");
        args.push_back(s.string());
#if defined(_WIN32)
        const std::vector<std::string> env = {"SYSTEMROOT", "TEMP", "TMP", "PATH"};
#else
        const std::vector<std::string> env;
#endif
        assert(d.start(self, args, s.string(), (s / "logs" / "log").string(), env, &why));
        until("the program runs", [&] { return fs::exists(s / "up"); });
    };
#if defined(_WIN32)
    // It answers nobody, so nothing can ask it to stop: 15 s without a step, and it is killed.
    const auto least = 14s;
#else
    const auto least = 900ms;
    {
        OwnDaemon d;   // never killed: it may take its time
        begin(d, {"--hang"});
        assert(!d.stop("", s.string(), 0ms, 2500u) && d.running());
        assert(d.stop("", s.string(), 1ms) && d.ended() == "signal 9");
    }
#endif
    {
        OwnDaemon d;
        begin(d, {"--hang"});
        const auto began = Clock::now();
        assert(d.stop("", s.string(), 1000ms) && !d.ended().empty());
        assert(Clock::now() - began > least);
    }
    {
        // As long as it gets on it is let alone.
        write(s / "steps", "");
        OwnDaemon d;
        begin(d, {"--hang"});
        const auto began = Clock::now();
        std::thread later([&] {
            std::this_thread::sleep_for(3s);
            fs::remove(s / "steps");
        });
        assert(d.stop("", s.string(), 1000ms) && Clock::now() - began > 3s + least);
        later.join();
    }
    std::cout << "[PASS] test_stop\n";
}

void noAlert(bool on) {
#if defined(_WIN32)
    ::SetEnvironmentVariableW(L"LOGOS_LAUNCHER_NO_ALERT", on ? L"1" : nullptr);
#else
    if (on) ::setenv("LOGOS_LAUNCHER_NO_ALERT", "1", 1); else ::unsetenv("LOGOS_LAUNCHER_NO_ALERT");
#endif
}

// --- the window ----------------------------------------------------------------------------------------------------

#if defined(_WIN32)
HWND window() { return ::FindWindowW(L"#32770", L"Logos Basecamp"); }
int windows() { return window() == nullptr ? 0 : ::FindWindowExW(nullptr, window(), L"#32770", L"Logos Basecamp") != nullptr ? 2 : 1; }
void press(const std::string& button) { ::PostMessageW(window(), TDM_CLICK_BUTTON, button == "Quit" ? 100 : IDOK, 0); }
#elif defined(__APPLE__)
int windows() { return macWindows(); }
void press(const std::string& button) { assert(pressMac(button)); }
#else
// Each script has a file with its number and its words, and takes one away that has its answer.
fs::path shown() { return work / "shown"; }
int windows() { return static_cast<int>(std::distance(fs::directory_iterator(shown()), fs::directory_iterator())); }
void press(const std::string& button) {
    const fs::path one = fs::directory_iterator(shown())->path();
    write(work / ("answer-" + one.filename().string()), button == "Quit" ? "2" : "0");
}
#endif

void test_window() {
    const fs::path programs = work / "bin";
#if !defined(_WIN32) && !defined(__APPLE__)
    fs::create_directories(shown());
    fs::create_directories(programs);
    write(programs / "basecamp-notice",
          "#!/bin/sh\n"
          "me='" + shown().string() + "'/$$; answer='" + work.string() + "'/answer-$$\n"
          "trap 'rm -f \"$me\"; exit 1' TERM\n"
          "{ echo \"$*\"; cat; } > '" + work.string() + "/words'\n"
          ": > \"$me\"\n"
          "while [ ! -s \"$answer\" ]; do sleep 0.05; done\n"
          "rm -f \"$me\"; exit \"$(cat \"$answer\")\"\n");
    fs::permissions(programs / "basecamp-notice", fs::perms::owner_all);
#endif
    const auto now = [] { return Clock::now(); };
    const auto none = [](const char* what) { until(what, [] { return windows() == 0; }); };
    const auto asked = [] { return static_cast<int>(stopRequest().times); };
    const fs::path file = work / "starting.lock";
    assert(windows() == 0 && asked() == 0 && StillStarting::kAfter == 10s);

    // A start that is quick shows none.
    {
        StillStarting quick(programs, file, now() + 1h);
        std::this_thread::sleep_for(500ms);
        assert(windows() == 0 && !fs::exists(file));
    }
    // One that is slow has it until Basecamp's own is there.
    {
        StillStarting slow(programs, file, now());
        until("the window", [] { return windows() == 1; });
#if !defined(_WIN32) && !defined(__APPLE__)
        std::ifstream words(work / "words");
        assert(std::string(std::istreambuf_iterator<char>(words), {}) ==
               std::string("--still-starting ") + kStillStartingTitle + "\n" + kStillStartingText);
#endif
        slow.end();
        none("it went with the start");
        slow.end();
    }
    assert(asked() == 0 && fs::file_size(file) == 0u);

    // Several starts have one window. "OK" takes it away, no other one comes, and all go on.
    {
        StillStarting a(programs, file, now()), b(programs, file, now()), c(programs, file, now());
        until("the window", [] { return windows() > 0; });
        std::this_thread::sleep_for(700ms);
        assert(windows() == 1);
        press("OK");
        none("OK");
        std::this_thread::sleep_for(700ms);
        assert(windows() == 0 && asked() == 0);
    }
    // A start in a terminal, or without a screen, has none, and leaves it to the others.
    {
        noAlert(true);
        StillStarting quiet(programs, file, now());
        std::this_thread::sleep_for(700ms);
        assert(windows() == 0);
        noAlert(false);
        StillStarting shows(programs, file, now());
        until("the window", [] { return windows() == 1; });
    }
    none("both ended");
#if !defined(_WIN32) && !defined(__APPLE__)
    // Nor has one whose window cannot open: its program is not there, or has no display.
    write(work / "basecamp-notice", "#!/bin/sh\nkill -ABRT $$\n");
    fs::permissions(work / "basecamp-notice", fs::perms::owner_all);
    for (const fs::path& broken : {work / "nowhere", work}) {
        StillStarting quiet(broken, file, now());
        std::this_thread::sleep_for(700ms);
        assert(windows() == 0);
        StillStarting shows(programs, file, now());
        until("the window of the one that can", [] { return windows() == 1; });
    }
    none("both ended again");
#endif
    // The start that has it is through: another one that still waits has it then.
    {
        auto a = std::make_unique<StillStarting>(programs, file, now());
        until("the window", [] { return windows() == 1; });
        StillStarting b(programs, file, now());
        std::this_thread::sleep_for(300ms);
        a.reset();
        until("the window of the other one", [] { return windows() == 1; });
    }
    none("both are through");
    // "Quit" ends them all, also one that comes to its time later, and none that begins afterwards.
    {
        StillStarting a(programs, file, now()), b(programs, file, now()), later(programs, file, now() + 1h);
        until("the window", [] { return windows() == 1; });
        press("Quit");
        until("all three were asked to stop", [&] { return asked() == 3; });
        assert(stopRequest().signal == SIGINT && fs::file_size(file) == 1u);
        StillStarting after(programs, file, now() + 1h);
        std::this_thread::sleep_for(500ms);
        assert(asked() == 3);
    }
    none("Quit");
    // The start of another session is let alone.
    {
        StillStarting a(programs, file, now()), others(programs, work / "another.lock", now() + 1h);
        until("the window", [] { return windows() == 1; });
        press("Quit");
        until("asked to stop", [&] { return asked() == 4; });
        std::this_thread::sleep_for(500ms);
        assert(asked() == 4);
    }
    none("the last one");
    std::cout << "[PASS] test_window\n";
}

#if defined(__APPLE__)
// What macOS sends to Basecamp while the launcher runs. `test_window` has left requests to stop behind.
void test_mac_events() {
    assert(takeMacLinks(50).empty());
    sendMacLink("basecamp://app/one");
    sendMacLink("basecamp://app/two");
    std::vector<std::string> links;
    until("both links", [&] {
        for (const std::string& link : takeMacLinks(100)) links.push_back(link);
        return links.size() >= 2u;
    });
    assert((links == std::vector<std::string>{"basecamp://app/one", "basecamp://app/two"}));
    const int before = stopRequest().times;
    sendMacQuit();
    until("asked to stop", [before] { return stopRequest().times == before + 1; });
    std::cout << "[PASS] test_mac_events\n";
}
#endif

int hang(const fs::path& s, bool closed) {
#if !defined(_WIN32)
    ::signal(SIGTERM, SIG_IGN);
    if (closed) {
        ::close(STDOUT_FILENO);
        ::close(STDERR_FILENO);
    }
#else
    (void)closed;
#endif
    write(s / "up", "1");
    for (int i = 0; i < 3000; ++i) {
        if (fs::exists(s / "steps")) write(s / "state" / "store" / "step", std::string(static_cast<std::size_t>(i % 7 + 1), 'x'));
        std::this_thread::sleep_for(100ms);
    }
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string what = argc > 1 ? argv[1] : "";
    if (what == "--hang") return hang(argv[2], argc > 3 && std::string(argv[3]) == "closed");
    if (what == "--stay") std::this_thread::sleep_for(60s);
    if (what == "--say") std::cout << argv[2] << std::flush;
#if !defined(_WIN32)
    if (what == "--leave-one") {   // another program has its output too, and stays when it is ended
        const pid_t left = ::fork();
        if (left != 0) std::cout << left << std::flush;
        std::this_thread::sleep_for(60s);
    }
#endif
    if (!what.empty()) return 0;

    self = fs::absolute(argv[0]).string();
#if defined(_WIN32)
    if (!self.ends_with(".exe")) self += ".exe";
#else
    if (isatty(STDERR_FILENO) != 0) {   // a terminal gets no window
        std::cerr << "run it with 2>&1 | cat\n";
        return 2;
    }
    ::unsetenv("QT_QPA_PLATFORM");
    ::unsetenv("LOGOS_LAUNCHER_NO_ALERT");
    ::setenv("DISPLAY", ":0", 1);
#endif
#if defined(_WIN32)
    ::SetEnvironmentVariableW(L"QT_QPA_PLATFORM", nullptr);
    noAlert(false);
#endif
    work = fs::temp_directory_path() / ("tst_still_starting-" + std::to_string(Clock::now().time_since_epoch().count()));
    fs::create_directories(work);
    test_progress();
    test_file_lock();
    test_commands();
    test_stop();
#if defined(__APPLE__)
    if (!macHasScreen()) {
        std::cout << "[SKIP] test_window, test_mac_events: nobody is logged in at a screen here\n";
    } else {
        assert(runMacStart([] {
            test_window();
            test_mac_events();
            return 7;
        }) == 7);
        assert(takeMacLinks(1000).empty());   // nobody takes them now, or shows a window: that is left to another start
        {
            const fs::path file = work / "nobody-shows.lock";
            StillStarting quiet(work, file, Clock::now());
            std::this_thread::sleep_for(700ms);
            FileLock another;
            assert(another.lock(file));
        }
    }
#else
    test_window();
#endif
    fs::remove_all(work);
    std::cout << "all passed\n";
    return 0;
}

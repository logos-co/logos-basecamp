// What the Nim libraries register for the end of a thread (`base/thread_exit.c` of logos-sdk-common, linked in here) runs once,
// and while the thread still has its thread-local data, however the thread began. With GCC 16's thread runtime, mcfgthread 2.5.1,
// that data goes at another moment for a `std::thread` than for a thread of Windows: a process whose C++ code called a library
// from a `std::thread` ended with an access violation.
//
// A failure is a non-zero end of this program. An access violation is one too.

#include <windows.h>

#include <atomic>
#include <cstdio>
#include <thread>

extern "C" int lcn_on_thread_exit(void (*fn)());

namespace {

constexpr int kThreads = 200;
constexpr int kMine = 42;

thread_local int t_mine = 0;
std::atomic<int> g_seen{0};
std::atomic<int> g_runs{0};

void atEnd() {
    if (t_mine == kMine) ++g_seen;
    ++g_runs;
}

void use() {
    t_mine = kMine;
    if (lcn_on_thread_exit(atEnd) != 0) std::puts("not registered");
}

struct UsesAtItsEnd {
    bool here = false;
    ~UsesAtItsEnd() { use(); }
};
thread_local UsesAtItsEnd t_late;

DWORD WINAPI windowsThread(LPVOID) {
    use();
    return 0;
}

DWORD WINAPI lateThread(LPVOID) {
    t_late.here = true;
    return 0;
}

void ofWindows(LPTHREAD_START_ROUTINE routine) {
    HANDLE t = CreateThread(nullptr, 0, routine, nullptr, 0, nullptr);
    if (!t) return;
    WaitForSingleObject(t, INFINITE);
    CloseHandle(t);
}

template <typename F> bool check(const char* what, F thread) {
    std::printf("%s: ", what);
    std::fflush(stdout);
    g_seen = 0;
    g_runs = 0;
    for (int i = 0; i < kThreads; ++i) thread();
    // join() may answer before Windows has ended the thread; a second run would come in this time too.
    Sleep(300);
    const bool ok = g_seen == kThreads && g_runs == kThreads;
    std::printf("%d runs, %d with the thread's own data, of %d%s\n", g_runs.load(), g_seen.load(), kThreads, ok ? "" : "  FAILED");
    return ok;
}

}  // namespace

int main() {
    bool ok = check("a thread of Windows", [] { ofWindows(windowsThread); });
    ok &= check("the first call in the destructor of a thread_local", [] { ofWindows(lateThread); });
    ok &= check("a std::thread", [] { std::thread(use).join(); });
    std::puts(ok ? "tst_thread_end: ALL PASSED" : "tst_thread_end: FAILED");
    return ok ? 0 : 1;
}

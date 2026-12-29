#include "OwnDaemon.h"

#include "LinkDelivery.h"
#include "Progress.h"
#include "lcn/DaemonCtlClient.h"

#include <cerrno>
#include <chrono>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <signal.h>
#include <sys/wait.h>
#endif

namespace logos::launcher {

using std::chrono::milliseconds;
using std::chrono::steady_clock;

StopRequest& stopRequest() {
    static StopRequest request;
    return request;
}

namespace {

StopRequest& kRequest = stopRequest();   // made before a handler can run

void note(int signal) {
#if !defined(_WIN32)
    if (signal == SIGHUP && kRequest.times > 0) return;
#endif
    kRequest.signal = signal;
    kRequest.times += 1;
}

}  // namespace

void watchStopRequests() {
    kRequest.watched = true;
    std::signal(SIGINT, note);
    std::signal(SIGTERM, note);
#if !defined(_WIN32)
    if (std::signal(SIGHUP, note) == SIG_IGN) std::signal(SIGHUP, SIG_IGN);
#endif
}

void askToStop() { note(SIGINT); }

void leaveHangupAlone() {
#if !defined(_WIN32)
    if (std::signal(SIGHUP, SIG_DFL) == SIG_IGN) std::signal(SIGHUP, SIG_IGN);
#endif
}

OwnDaemon::~OwnDaemon() {
#if defined(_WIN32)
    if (process_ != 0) ::CloseHandle(reinterpret_cast<HANDLE>(process_));
#endif
}

bool OwnDaemon::start(const std::string& program,
                      const std::vector<std::string>& args,
                      const std::string& workDir,
                      const std::string& logPath,
                      const std::vector<std::string>& envAllowlist,
                      std::string* errorOut) {
#if defined(_WIN32)
    if (process_ != 0) ::CloseHandle(reinterpret_cast<HANDLE>(process_));
#endif
    process_ = 0;
    ended_.clear();
    return spawnDetachedDaemon(program, args, workDir, logPath, envAllowlist, errorOut, &process_);
}

bool OwnDaemon::answers(const std::string& sessionDir) {
    if (!running()) return false;
#if defined(_WIN32)
    const std::uint64_t pid = ::GetProcessId(reinterpret_cast<HANDLE>(process_));
#else
    const std::uint64_t pid = static_cast<std::uint64_t>(process_);
#endif
    const auto stats = logos::lcn::DaemonCtlClient(sessionDir + "/run/logosctl.sock").hostStats();
    return stats && stats->daemon_pid == pid;
}

bool OwnDaemon::running() {
    if (process_ == 0 || !ended_.empty()) return false;
#if defined(_WIN32)
    const HANDLE process = reinterpret_cast<HANDLE>(process_);
    if (::WaitForSingleObject(process, 0) == WAIT_TIMEOUT) return true;
    DWORD code = 0;
    ::GetExitCodeProcess(process, &code);
    ended_ = "exit status " + std::to_string(code);
#else
    int status = 0;
    pid_t got;
    do {
        got = ::waitpid(static_cast<pid_t>(process_), &status, WNOHANG);
    } while (got < 0 && errno == EINTR);
    if (got == 0) return true;
    if (got < 0) ended_ = "unknown";
    else if (WIFSIGNALED(status)) ended_ = "signal " + std::to_string(WTERMSIG(status));
    else ended_ = "exit status " + std::to_string(WEXITSTATUS(status));
#endif
    return false;
}

bool OwnDaemon::stop(const std::string& logosctlPath, const std::string& sessionDir, milliseconds patience, std::uint32_t limitMs) {
    const auto deadline = steady_clock::now() + milliseconds(limitMs);
#if defined(_WIN32)
    // Windows has no signal for a process without a console: logosctl stops it, once it is this one
    // that answers in the session. One that never answers can only be ended.
    const HANDLE process = reinterpret_cast<HANDLE>(process_);
    Progress steps(sessionDir, milliseconds(15000));
    bool asked = false;
    while (running() && steady_clock::now() < deadline) {
        if (!asked && answers(sessionDir)) {
            ProcessCommand cmd;
            cmd.program = logosctlPath;
            cmd.args = {"--session-dir", sessionDir, "daemon", "stop"};
            cmd.finish = true;
            cmd.over = [&steps] { return steps.over(); };
            asked = runPosixProcess(cmd).exitCode == 0;
            if (asked) steps = Progress(sessionDir, patience);
        }
        if ((!asked || patience.count() > 0) && steps.over()) ::TerminateProcess(process, 1);
        ::WaitForSingleObject(process, 100);
    }
#else
    (void)logosctlPath;
    Progress steps(sessionDir, patience);
    int told = stopRequest().times;   // what came before is why it stops, not a further request
    if (running()) ::kill(static_cast<pid_t>(process_), SIGTERM);
    while (running() && steady_clock::now() < deadline) {
        if (stopRequest().times > told) {
            told = stopRequest().times;
            ::kill(static_cast<pid_t>(process_), SIGTERM);
        }
        if (patience.count() > 0 && steps.over()) ::kill(static_cast<pid_t>(process_), SIGKILL);
        std::this_thread::sleep_for(milliseconds(50));
    }
#endif
    return !running();
}

}  // namespace logos::launcher

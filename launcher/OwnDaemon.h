#pragma once
// OwnDaemon.h: the logosd that this start of Basecamp began, and what asks the launcher to end.
//
// A start that a person ends (Ctrl+C), or that fails, takes the logosd it began with it, and only
// that one: a logosd that ran before, or that another start began, stays.

#include <csignal>
#include <cstdint>
#include <string>
#include <vector>

namespace logos::launcher {

// What asked this process to end: the last signal, and how often one came. A closed terminal is one
// request and never a further one, since it can send two hangups. `runPosixProcess` ends its command when
// a request comes, unless the command has `finish`.
struct StopRequest {
    volatile std::sig_atomic_t signal = 0;
    volatile std::sig_atomic_t times = 0;
    bool watched = false;
};
StopRequest& stopRequest();

// From here on SIGINT, SIGTERM and SIGHUP (not one that is ignored, as under nohup) are only noted.
void watchStopRequests();
// A closed terminal ends the launcher again: for a launcher that only waits.
void leaveHangupAlone();

class OwnDaemon {
public:
    OwnDaemon() = default;
    ~OwnDaemon();
    OwnDaemon(const OwnDaemon&) = delete;
    OwnDaemon& operator=(const OwnDaemon&) = delete;

    // As `spawnDetachedDaemon`, and again after one that has ended. The process stays this launcher's child,
    // so its number names no other process until its end was seen here.
    bool start(const std::string& program,
               const std::vector<std::string>& args,
               const std::string& workDir,
               const std::string& logPath,
               const std::vector<std::string>& envAllowlist,
               std::string* errorOut = nullptr);

    // Whether this start began one, and it has not ended.
    bool running();
    // Whether it is the one that answers in the session.
    bool answers(const std::string& sessionDir);
    // How it ended ("exit status 1"); empty while it runs, or when none was started.
    const std::string& ended() const { return ended_; }

    // Ends it as a person's Ctrl+C would, and waits until it has ended, at most `limitMs`. A stop
    // request that comes meanwhile is passed on: logosd then waits no longer for its modules'
    // preparations. On Windows no request reaches the launcher, so this runs after a failure alone:
    // `logosctl` asks logosd, and one that has not answered for 15 s is ended. False when it still runs.
    bool stop(const std::string& logosctlPath, const std::string& sessionDir, std::uint32_t limitMs = 180000u);

private:
    std::intptr_t process_ = 0;   // POSIX: the pid. Windows: the process's handle.
    std::string ended_;
};

}  // namespace logos::launcher

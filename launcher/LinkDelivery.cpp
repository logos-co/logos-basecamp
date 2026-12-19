#include "LinkDelivery.h"

#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

namespace logos::launcher {

namespace {

bool isHex64(const std::string& s) {
    if (s.size() != 64) return false;
    for (unsigned char c : s) {
        const bool ok = (c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F');
        if (!ok) return false;
    }
    return true;
}

bool hasControlBytes(const std::string& s) {
    for (unsigned char c : s) {
        if (c < 0x20u || c == 0x7fu) return true;
    }
    return false;
}

void setCloseOnExec(int fd) {
    int flags = ::fcntl(fd, F_GETFD, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

void setNonBlocking(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}

}  // namespace

ProcessCommand buildOpenLinkCommand(const std::string& logosctlPath,
                                    const std::string& sessionDir,
                                    const std::string& linkContractRootHex,
                                    const std::string& url) {
    ProcessCommand cmd;
    cmd.program = logosctlPath;
    cmd.args = {
        "--session-dir",
        sessionDir,
        "call",
        "basecamp_shell",
        "--instance",
        "shell",
        "--contract",
        linkContractRootHex,
        "open_link",
        "url=@-",
    };
    cmd.stdinBytes = url;
    return cmd;
}

ProcessCommand buildWaitWindowCommand(const std::string& logosctlPath,
                                      const std::string& sessionDir,
                                      const std::string& linkContractRootHex,
                                      std::uint32_t timeoutMs) {
    ProcessCommand cmd;
    cmd.program = logosctlPath;
    cmd.args = {
        "--session-dir",
        sessionDir,
        "call",
        "basecamp_shell",
        "--instance",
        "shell",
        "--contract",
        linkContractRootHex,
        "wait_window",
        "timeout_ms=" + std::to_string(timeoutMs),
    };
    return cmd;
}

ProcessResult runPosixProcess(const ProcessCommand& cmd) {
    ProcessResult res;
    int inPipe[2] = {-1, -1};
    int outPipe[2] = {-1, -1};
    int errPipe[2] = {-1, -1};

    auto closePipes = [&]() {
        for (int fd : {inPipe[0], inPipe[1], outPipe[0], outPipe[1], errPipe[0], errPipe[1]}) {
            if (fd >= 0) ::close(fd);
        }
    };

    if (::pipe(inPipe) != 0 || ::pipe(outPipe) != 0 || ::pipe(errPipe) != 0) {
        res.stdErr = std::string("pipe() failed: ") + std::strerror(errno);
        closePipes();
        return res;
    }

    setCloseOnExec(inPipe[1]);
    setCloseOnExec(outPipe[0]);
    setCloseOnExec(errPipe[0]);

    const pid_t pid = ::fork();
    if (pid < 0) {
        res.stdErr = std::string("fork() failed: ") + std::strerror(errno);
        closePipes();
        return res;
    }

    if (pid == 0) {
        ::dup2(inPipe[0], STDIN_FILENO);
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        closePipes();

        std::vector<char*> argv;
        argv.reserve(cmd.args.size() + 2);
        argv.push_back(const_cast<char*>(cmd.program.c_str()));
        for (const auto& a : cmd.args) {
            argv.push_back(const_cast<char*>(a.c_str()));
        }
        argv.push_back(nullptr);

        ::execv(cmd.program.c_str(), argv.data());
        _exit(127);
    }

    ::close(inPipe[0]);
    inPipe[0] = -1;
    ::close(outPipe[1]);
    outPipe[1] = -1;
    ::close(errPipe[1]);
    errPipe[1] = -1;

    setNonBlocking(inPipe[1]);
    setNonBlocking(outPipe[0]);
    setNonBlocking(errPipe[0]);

    std::size_t inOffset = 0;
    if (cmd.stdinBytes.empty()) {
        ::close(inPipe[1]);
        inPipe[1] = -1;
    }

    // Pump stdin write + stdout/stderr reads without deadlocking on full pipes.
    while (inPipe[1] >= 0 || outPipe[0] >= 0 || errPipe[0] >= 0) {
        struct pollfd fds[3];
        int nfds = 0;
        int idxIn = -1, idxOut = -1, idxErr = -1;
        if (inPipe[1] >= 0) {
            idxIn = nfds;
            fds[nfds++] = {inPipe[1], POLLOUT, 0};
        }
        if (outPipe[0] >= 0) {
            idxOut = nfds;
            fds[nfds++] = {outPipe[0], POLLIN, 0};
        }
        if (errPipe[0] >= 0) {
            idxErr = nfds;
            fds[nfds++] = {errPipe[0], POLLIN, 0};
        }

        const int pr = ::poll(fds, static_cast<nfds_t>(nfds), 5000);
        if (pr < 0) {
            if (errno == EINTR) continue;
            break;
        }
        if (idxIn >= 0 && (fds[idxIn].revents & (POLLOUT | POLLERR | POLLHUP))) {
            const std::size_t rem = cmd.stdinBytes.size() - inOffset;
            const ssize_t n = ::write(inPipe[1], cmd.stdinBytes.data() + inOffset, rem);
            if (n > 0) {
                inOffset += static_cast<std::size_t>(n);
                if (inOffset >= cmd.stdinBytes.size()) {
                    ::close(inPipe[1]);
                    inPipe[1] = -1;
                }
            } else if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
                // Retry next poll.
            } else {
                ::close(inPipe[1]);
                inPipe[1] = -1;
            }
        }
        auto drain = [](int& fd, std::string& dst) {
            char buf[4096];
            for (;;) {
                const ssize_t n = ::read(fd, buf, sizeof(buf));
                if (n > 0) {
                    dst.append(buf, static_cast<std::size_t>(n));
                } else if (n == 0) {
                    ::close(fd);
                    fd = -1;
                    break;
                } else if (errno == EAGAIN || errno == EWOULDBLOCK) {
                    break;
                } else if (errno == EINTR) {
                    continue;
                } else {
                    ::close(fd);
                    fd = -1;
                    break;
                }
            }
        };
        if (idxOut >= 0 && (fds[idxOut].revents & (POLLIN | POLLHUP | POLLERR))) {
            drain(outPipe[0], res.stdOut);
        }
        if (idxErr >= 0 && (fds[idxErr].revents & (POLLIN | POLLHUP | POLLERR))) {
            drain(errPipe[0], res.stdErr);
        }
    }

    int status = 0;
    while (::waitpid(pid, &status, 0) < 0 && errno == EINTR) {}
    if (WIFEXITED(status)) {
        res.exitCode = WEXITSTATUS(status);
    } else if (WIFSIGNALED(status)) {
        res.exitCode = 128 + WTERMSIG(status);
    } else {
        res.exitCode = -1;
    }
    return res;
}

bool spawnDetachedDaemon(const std::string& program,
                         const std::vector<std::string>& args,
                         const std::string& workDir,
                         const std::string& logPath,
                         const std::vector<std::string>& envAllowlist,
                         std::string* errorOut) {
    // Build filtered environment before fork (strictly allowlisted vars, no ambient leakage).
    std::vector<std::string> envStrings;
    envStrings.reserve(envAllowlist.size());
    for (const auto& key : envAllowlist) {
        if (key.empty() || key.find('=') != std::string::npos) continue;
        if (const char* val = std::getenv(key.c_str()); val != nullptr) {
            envStrings.push_back(key + "=" + val);
        }
    }

    int errPipe[2] = {-1, -1};
    if (::pipe(errPipe) != 0) {
        if (errorOut) *errorOut = std::string("pipe() failed: ") + std::strerror(errno);
        return false;
    }
    setCloseOnExec(errPipe[0]);
    setCloseOnExec(errPipe[1]);

    const pid_t mid = ::fork();
    if (mid < 0) {
        if (errorOut) *errorOut = std::string("fork() failed: ") + std::strerror(errno);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        return false;
    }
    if (mid == 0) {
        ::close(errPipe[0]);
        (void)::setsid();
        const pid_t grand = ::fork();
        if (grand < 0) {
            const int e = errno;
            if (::write(errPipe[1], &e, sizeof(e)) < 0) {}
            _exit(127);
        }
        if (grand > 0) {
            _exit(0);
        }
        // Detached daemon process:
        ::umask(0077);
        if (!workDir.empty()) {
            if (::chdir(workDir.c_str()) != 0) {}
        }
        const int nullFd = ::open("/dev/null", O_RDONLY);
        if (nullFd >= 0) {
            ::dup2(nullFd, STDIN_FILENO);
            if (nullFd > STDERR_FILENO) ::close(nullFd);
        }
        const int logFd = ::open(logPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_NOFOLLOW, 0600);
        if (logFd < 0) {
            const int e = errno;
            if (::write(errPipe[1], &e, sizeof(e)) < 0) {}
            _exit(127);
        }
        ::dup2(logFd, STDOUT_FILENO);
        ::dup2(logFd, STDERR_FILENO);
        if (logFd > STDERR_FILENO) ::close(logFd);

        std::vector<char*> argv;
        argv.reserve(args.size() + 2);
        argv.push_back(const_cast<char*>(program.c_str()));
        for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
        argv.push_back(nullptr);

        std::vector<char*> envp;
        envp.reserve(envStrings.size() + 1);
        for (const auto& kv : envStrings) envp.push_back(const_cast<char*>(kv.c_str()));
        envp.push_back(nullptr);

        ::execve(program.c_str(), argv.data(), envp.data());
        const int e = errno;
        if (::write(errPipe[1], &e, sizeof(e)) < 0) {}
        _exit(127);
    }

    ::close(errPipe[1]);
    int midStatus = 0;
    while (::waitpid(mid, &midStatus, 0) < 0 && errno == EINTR) {}

    int childErr = 0;
    const ssize_t n = ::read(errPipe[0], &childErr, sizeof(childErr));
    ::close(errPipe[0]);
    if (n > 0 && childErr != 0) {
        if (errorOut) {
            *errorOut = "failed to exec " + program + ": " + std::strerror(childErr);
        }
        return false;
    }
    return true;
}

bool deliverOpenLink(const std::string& logosctlPath,
                     const std::string& sessionDir,
                     const std::string& linkContractRootHex,
                     const std::string& url,
                     std::string* errorOut,
                     const CommandRunner& runner) {
    if (url.empty() || url.size() > 8192u || hasControlBytes(url)) {
        if (errorOut) *errorOut = "invalid basecamp:// URL";
        return false;
    }
    if (!isHex64(linkContractRootHex)) {
        if (errorOut) *errorOut = "invalid basecamp_shell_link contract root";
        return false;
    }
    const ProcessCommand cmd = buildOpenLinkCommand(logosctlPath, sessionDir, linkContractRootHex, url);
    const CommandRunner fn = runner ? runner : CommandRunner(&runPosixProcess);
    const ProcessResult res = fn(cmd);
    if (res.exitCode != 0) {
        if (errorOut) {
            *errorOut = res.stdErr.empty()
                ? ("logosctl call open_link failed with exit " + std::to_string(res.exitCode))
                : res.stdErr;
        }
        return false;
    }
    return true;
}

bool waitShellWindow(const std::string& logosctlPath,
                     const std::string& sessionDir,
                     const std::string& linkContractRootHex,
                     std::uint32_t timeoutMs,
                     std::string* errorOut,
                     const CommandRunner& runner) {
    if (!isHex64(linkContractRootHex)) {
        if (errorOut) *errorOut = "invalid basecamp_shell_link contract root";
        return false;
    }
    const ProcessCommand cmd = buildWaitWindowCommand(logosctlPath, sessionDir, linkContractRootHex, timeoutMs);
    const CommandRunner fn = runner ? runner : CommandRunner(&runPosixProcess);
    const ProcessResult res = fn(cmd);
    if (res.exitCode != 0) {
        if (errorOut) {
            *errorOut = res.stdErr.empty()
                ? ("logosctl call wait_window failed with exit " + std::to_string(res.exitCode))
                : res.stdErr;
        }
        return false;
    }
    return true;
}

bool relaunchUiGroup(const RelaunchUiGroupSpec& spec,
                     const UiGroupHostAliveProbe& isHostAlive,
                     std::string* errorOut,
                     const CommandRunner& runner) {
    if (!isHostAlive) {
        if (errorOut) *errorOut = "missing ui group status probe";
        return false;
    }
    if (!isHex64(spec.linkContractRootHex)) {
        if (errorOut) *errorOut = "invalid basecamp_shell_link contract root";
        return false;
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(spec.stopWaitMs);
    const std::uint32_t interval = spec.pollIntervalMs == 0u ? 10u : spec.pollIntervalMs;
    bool stopped = false;
    std::string lastProbeErr;
    for (;;) {
        bool queryOk = false;
        std::string probeErr;
        const bool alive = isHostAlive(&queryOk, &probeErr);
        if (queryOk && !alive) {
            stopped = true;
            break;
        }
        if (!probeErr.empty()) lastProbeErr = probeErr;
        if (std::chrono::steady_clock::now() >= deadline) break;
        std::this_thread::sleep_for(std::chrono::milliseconds(interval));
    }
    if (!stopped) {
        if (errorOut) {
            *errorOut = "timed out waiting for host group \"ui\" to stop" +
                        (lastProbeErr.empty() ? std::string() : (": " + lastProbeErr));
        }
        return false;
    }

    const CommandRunner fn = runner ? runner : CommandRunner(&runPosixProcess);

    ProcessCommand startCmd;
    startCmd.program = spec.logosctlPath;
    startCmd.args = {"--session-dir", spec.sessionDir, "module", "start", "shell"};
    const ProcessResult startRes = fn(startCmd);
    if (startRes.exitCode != 0) {
        if (errorOut) {
            *errorOut = startRes.stdErr.empty()
                ? ("logosctl module start shell failed with exit " + std::to_string(startRes.exitCode))
                : startRes.stdErr;
        }
        return false;
    }

    if (!waitShellWindow(spec.logosctlPath, spec.sessionDir, spec.linkContractRootHex,
                         spec.waitWindowTimeoutMs, errorOut, fn)) {
        return false;
    }

    if (!spec.linkUrl.empty()) {
        if (!deliverOpenLink(spec.logosctlPath, spec.sessionDir, spec.linkContractRootHex,
                             spec.linkUrl, errorOut, fn)) {
            return false;
        }
    }
    return true;
}

}  // namespace logos::launcher

#pragma once
// LinkDelivery.h: Cold-start & warm-start `basecamp://` link delivery and `wait_window`
// via `logosctl call` (`G1263`, `B1-C1`, `B1-C3`, `NC-B1-5`).
//
// SECURITY INVARIANT (`NC-B1-5`):
//   - `deliverOpenLink` MUST pass `url=@-` in `argv` and write the URL strictly to the child's
//     stdin pipe. The URL MUST NEVER appear in `argv` (neither as a raw argument nor as `url=<url>`).

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace logos::launcher {

struct ProcessCommand {
    std::string program;
    std::vector<std::string> args;
    std::string stdinBytes;
    bool finish = false;   // goes on to its end also when the launcher is asked to stop (OwnDaemon.h)
    std::function<bool()> over{};   // ended once this says so; asked several times a second
};

struct ProcessResult {
    int exitCode = -1;
    std::string stdOut;
    std::string stdErr;
};

using CommandRunner = std::function<ProcessResult(const ProcessCommand&)>;

// Default POSIX fork/exec + stdin pipe runner (zero shell interpolation!).
ProcessResult runPosixProcess(const ProcessCommand& cmd);

// Spawns a detached daemon (`logosd`) in its own session (`setsid`), redirecting stdin to
// `/dev/null` and stdout/stderr to `logPath` (0600), forwarding ONLY `envAllowlist` variables
// currently present in this process's environment. `process` gets what names it: on POSIX the pid of a
// child of this process, on Windows a handle that the caller closes.
bool spawnDetachedDaemon(const std::string& program,
                         const std::vector<std::string>& args,
                         const std::string& workDir,
                         const std::string& logPath,
                         const std::vector<std::string>& envAllowlist,
                         std::string* errorOut,
                         std::intptr_t* process);

// Where the shell of a session is: its instance's name and the root of its `basecamp_shell_link`.
struct ShellAddress {
    std::string linkRootHex;
    std::string instance = "shell";
};

// Builds the exact `logosctl call` command for `basecamp_shell_link.open_link`.
// Guarantees `url=@-` in `args` and places `url` strictly in `stdinBytes`.
ProcessCommand buildOpenLinkCommand(const std::string& logosctlPath,
                                    const std::string& sessionDir,
                                    const ShellAddress& shell,
                                    const std::string& url);

// Builds the exact `logosctl call` command for `basecamp_shell_link.wait_window`.
ProcessCommand buildWaitWindowCommand(const std::string& logosctlPath,
                                      const std::string& sessionDir,
                                      const ShellAddress& shell,
                                      std::uint32_t timeoutMs = 30000u);

// Delivers a `basecamp://` link to `"shell"` via `logosctl call ... open_link url=@-`.
// Refuses empty URLs or URLs containing NUL/control characters before spawning.
bool deliverOpenLink(const std::string& logosctlPath,
                     const std::string& sessionDir,
                     const ShellAddress& shell,
                     const std::string& url,
                     std::string* errorOut = nullptr,
                     const CommandRunner& runner = {});

// logosctl got no answer: there is no logosd, or it did not answer in time. A logosd that writes to a slow disk does not.
inline constexpr int kNoAnswer = 2;

// Waits for `"shell"` to report its window visible via `basecamp_shell_link.wait_window`.
enum class Window {
    There,
    None,       // the shell answers that there is none, or nobody answers: the time is over, or it is on its way out
    NotReady,   // no shell runs that could answer; `errorOut` has its state
    Refused,    // anything else
};
Window waitShellWindow(const std::string& logosctlPath,
                     const std::string& sessionDir,
                     const ShellAddress& shell,
                     std::uint32_t timeoutMs = 30000u,
                     std::string* errorOut = nullptr,
                     const CommandRunner& runner = {});

// Tells the running shell, of another package, that the person started this one (`version`, cut at 64 bytes), via
// `basecamp_shell_link.other_version_started`. False when the shell knows no such call, or shows nothing.
bool tellOtherVersion(const std::string& logosctlPath,
                      const std::string& sessionDir,
                      const ShellAddress& shell,
                      const std::string& version,
                      const CommandRunner& runner = {});

// Tells this package's own shell that the session was renewed for it, via `basecamp_shell_link.session_renewed`.
bool tellRenewed(const std::string& logosctlPath,
                 const std::string& sessionDir,
                 const ShellAddress& shell,
                 const std::string& version,
                 std::uint32_t parts,
                 std::uint32_t leftOut,
                 const CommandRunner& runner = {});

}  // namespace logos::launcher

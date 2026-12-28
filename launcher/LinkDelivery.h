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

// Waits for `"shell"` to report its window visible via `basecamp_shell_link.wait_window`. False with `kNoWindow` when
// the shell answers that there is none: it is on its way out, or the time is over.
inline constexpr const char* kNoWindow = "Logos Basecamp answers, but has no window";
bool waitShellWindow(const std::string& logosctlPath,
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

// [B1B-R4] Callback checking whether host group `"ui"` still has a live host process.
// Returns `true` if the host is still alive (keep polling), `false` once `!host_alive`
// (or error/gone), setting `*queryOk = false` if the daemon control socket was unreachable.
using UiGroupHostAliveProbe = std::function<bool(bool* queryOk, std::string* errOut)>;

struct RelaunchUiGroupSpec {
    std::string logosctlPath;
    std::string sessionDir;
    ShellAddress shell;
    std::string linkUrl;  // optional `basecamp://app/<pkg>` delivered after relaunch
    std::uint32_t stopWaitMs = 15000u;
    std::uint32_t pollIntervalMs = 50u;
    std::uint32_t waitWindowTimeoutMs = 30000u;
};

// [B1B-R4] Relaunches Form B host group `"ui"` for an app that is new to the running window, after
// `WindowRestartDialog`'s yes and the shell's `stop-group("ui")`:
//   1. Polls `isHostAlive` until `!host_alive` (bounded by `stopWaitMs`).
//   2. Starts `"shell"` via `logosctl --session-dir <dir> module start shell`.
//   3. Calls `waitShellWindow(...)`.
//   4. If `linkUrl` is non-empty, delivers it strictly over stdin (`url=@-`) via `deliverOpenLink`.
bool relaunchUiGroup(const RelaunchUiGroupSpec& spec,
                     const UiGroupHostAliveProbe& isHostAlive,
                     std::string* errorOut = nullptr,
                     const CommandRunner& runner = {});

}  // namespace logos::launcher

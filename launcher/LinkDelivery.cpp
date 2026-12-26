#include "LinkDelivery.h"

#include "OwnDaemon.h"

#include <algorithm>
#include <cerrno>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <thread>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <aclapi.h>
#else
#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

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

#if defined(_WIN32)
std::wstring utf8ToWideWin(const std::string& utf8) {
    if (utf8.empty()) return {};
    const int need = ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), nullptr, 0);
    if (need <= 0) return {};
    std::wstring out(static_cast<std::size_t>(need), L'\0');
    ::MultiByteToWideChar(CP_UTF8, 0, utf8.data(), static_cast<int>(utf8.size()), out.data(), need);
    return out;
}

std::wstring quoteWinArg(const std::wstring& arg) {
    const bool needQuotes = arg.empty() || arg.find_first_of(L" \t\n\v\"") != std::wstring::npos;
    if (!needQuotes) return arg;
    std::wstring out;
    out.push_back(L'"');
    for (std::size_t i = 0; i < arg.size(); ++i) {
        std::size_t backslashes = 0;
        while (i < arg.size() && arg[i] == L'\\') {
            ++backslashes;
            ++i;
        }
        if (i == arg.size()) {
            out.append(backslashes * 2, L'\\');
            break;
        } else if (arg[i] == L'"') {
            out.append(backslashes * 2 + 1, L'\\');
            out.push_back(L'"');
        } else {
            out.append(backslashes, L'\\');
            out.push_back(arg[i]);
        }
    }
    out.push_back(L'"');
    return out;
}

std::wstring buildWinCommandLine(const std::string& program, const std::vector<std::string>& args) {
    std::wstring cmd = quoteWinArg(utf8ToWideWin(program));
    for (const auto& a : args) {
        cmd.push_back(L' ');
        cmd += quoteWinArg(utf8ToWideWin(a));
    }
    return cmd;
}

struct WinSelfOnlyDacl {
    SECURITY_DESCRIPTOR sd{};
    SECURITY_ATTRIBUTES sa{};
    PACL acl = nullptr;
    std::vector<std::uint8_t> tokBuf;
    bool valid = false;

    explicit WinSelfOnlyDacl(BOOL inherit) {
        HANDLE tok = nullptr;
        if (!::OpenProcessToken(::GetCurrentProcess(), TOKEN_QUERY, &tok)) return;
        DWORD needed = 0;
        ::GetTokenInformation(tok, TokenUser, nullptr, 0, &needed);
        if (needed == 0) {
            ::CloseHandle(tok);
            return;
        }
        tokBuf.resize(needed);
        if (!::GetTokenInformation(tok, TokenUser, tokBuf.data(), needed, &needed)) {
            ::CloseHandle(tok);
            return;
        }
        ::CloseHandle(tok);
        auto* tu = reinterpret_cast<TOKEN_USER*>(tokBuf.data());
        if (!tu || !tu->User.Sid) return;

        EXPLICIT_ACCESS_W ea{};
        ea.grfAccessPermissions = GENERIC_ALL;
        ea.grfAccessMode = SET_ACCESS;
        ea.grfInheritance = NO_INHERITANCE;
        ea.Trustee.TrusteeForm = TRUSTEE_IS_SID;
        ea.Trustee.TrusteeType = TRUSTEE_IS_USER;
        ea.Trustee.ptstrName = reinterpret_cast<LPWSTR>(tu->User.Sid);
        if (::SetEntriesInAclW(1, &ea, nullptr, &acl) != ERROR_SUCCESS) return;
        if (!::InitializeSecurityDescriptor(&sd, SECURITY_DESCRIPTOR_REVISION)) return;
        if (!::SetSecurityDescriptorDacl(&sd, TRUE, acl, FALSE)) return;
        if (!::SetSecurityDescriptorControl(&sd, SE_DACL_PROTECTED, SE_DACL_PROTECTED)) return;
        sa.nLength = sizeof(sa);
        sa.lpSecurityDescriptor = &sd;
        sa.bInheritHandle = inherit;
        valid = true;
    }

    ~WinSelfOnlyDacl() {
        if (acl) ::LocalFree(acl);
    }
};
#else
// For exec. Made before the fork: a child of a process with more than one thread may not ask for memory.
std::vector<char*> execArguments(const std::string& program, const std::vector<std::string>& args) {
    std::vector<char*> argv;
    argv.reserve(args.size() + 2);
    argv.push_back(const_cast<char*>(program.c_str()));
    for (const auto& a : args) argv.push_back(const_cast<char*>(a.c_str()));
    argv.push_back(nullptr);
    return argv;
}

// In a child, before its exec: the default action for each signal and an empty mask, whatever this process
// inherited. An ignored signal would stay ignored: logosd would wait for one that never comes, and with SIGCHLD
// it would never learn how its Module Hosts ended.
void resetSignals() {
    for (int s = 1; s < NSIG; ++s) std::signal(s, SIG_DFL);
    sigset_t none;
    sigemptyset(&none);   // a macro on macOS
    ::sigprocmask(SIG_SETMASK, &none, nullptr);
}

void setCloseOnExec(int fd) {
    int flags = ::fcntl(fd, F_GETFD, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
}

void setNonBlocking(int fd) {
    int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
}
#endif

}  // namespace

ProcessCommand buildOpenLinkCommand(const std::string& logosctlPath,
                                    const std::string& sessionDir,
                                    const ShellAddress& shell,
                                    const std::string& url) {
    ProcessCommand cmd;
    cmd.program = logosctlPath;
    cmd.args = {
        "--session-dir",
        sessionDir,
        "call",
        "basecamp_shell",
        "--instance",
        shell.instance,
        "--contract",
        shell.linkRootHex,
        "open_link",
        "url=@-",
    };
    cmd.stdinBytes = url;
    return cmd;
}

ProcessCommand buildWaitWindowCommand(const std::string& logosctlPath,
                                      const std::string& sessionDir,
                                      const ShellAddress& shell,
                                      std::uint32_t timeoutMs) {
    ProcessCommand cmd;
    cmd.program = logosctlPath;
    cmd.args = {
        "--session-dir",
        sessionDir,
        "call",
        "basecamp_shell",
        "--instance",
        shell.instance,
        "--contract",
        shell.linkRootHex,
        "wait_window",
        "timeout_ms=" + std::to_string(timeoutMs),
    };
    return cmd;
}

ProcessResult runPosixProcess(const ProcessCommand& cmd) {
    ProcessResult res;
#if defined(_WIN32)
    // [P6-C6] Windows CreateProcessW + CreatePipe (non-inheritable parent ends, explicit
    // PROC_THREAD_ATTRIBUTE_HANDLE_LIST, CREATE_NO_WINDOW): `cmd.stdinBytes` is piped strictly
    // over stdin (NEVER in `lpCommandLine`).
    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;

    HANDLE inRead = nullptr, inWrite = nullptr;
    HANDLE outRead = nullptr, outWrite = nullptr;
    HANDLE errRead = nullptr, errWrite = nullptr;

    auto closeAll = [&]() {
        for (HANDLE* hp : {&inRead, &inWrite, &outRead, &outWrite, &errRead, &errWrite}) {
            if (*hp) {
                ::CloseHandle(*hp);
                *hp = nullptr;
            }
        }
    };

    if (!::CreatePipe(&inRead, &inWrite, &inheritable, 0) ||
        !::CreatePipe(&outRead, &outWrite, &inheritable, 0) ||
        !::CreatePipe(&errRead, &errWrite, &inheritable, 0)) {
        res.stdErr = "CreatePipe failed: Win32 error " + std::to_string(::GetLastError());
        closeAll();
        return res;
    }

    if (!::SetHandleInformation(inWrite, HANDLE_FLAG_INHERIT, 0) ||
        !::SetHandleInformation(outRead, HANDLE_FLAG_INHERIT, 0) ||
        !::SetHandleInformation(errRead, HANDLE_FLAG_INHERIT, 0)) {
        res.stdErr = "SetHandleInformation failed: Win32 error " + std::to_string(::GetLastError());
        closeAll();
        return res;
    }

    SIZE_T attrSize = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<std::uint8_t> attrBuf(attrSize);
    auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    HANDLE inheritList[3] = {inRead, outWrite, errWrite};
    if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) ||
        !::UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                     inheritList, sizeof(inheritList), nullptr, nullptr)) {
        res.stdErr = "InitializeProcThreadAttributeList failed: Win32 error " + std::to_string(::GetLastError());
        closeAll();
        return res;
    }

    STARTUPINFOEXW siEx{};
    siEx.StartupInfo.cb = sizeof(siEx);
    siEx.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    siEx.StartupInfo.hStdInput = inRead;
    siEx.StartupInfo.hStdOutput = outWrite;
    siEx.StartupInfo.hStdError = errWrite;
    siEx.lpAttributeList = attrList;

    const std::wstring programW = utf8ToWideWin(cmd.program);
    std::wstring cmdLineW = buildWinCommandLine(cmd.program, cmd.args);
    std::vector<wchar_t> cmdMutable(cmdLineW.begin(), cmdLineW.end());
    cmdMutable.push_back(L'\0');

    PROCESS_INFORMATION pi{};
    const BOOL ok = ::CreateProcessW(
        programW.c_str(),
        cmdMutable.data(),
        nullptr,
        nullptr,
        TRUE,
        CREATE_NO_WINDOW | EXTENDED_STARTUPINFO_PRESENT,
        nullptr,
        nullptr,
        &siEx.StartupInfo,
        &pi);
    const DWORD createErr = ok ? 0 : ::GetLastError();
    ::DeleteProcThreadAttributeList(attrList);

    ::CloseHandle(inRead);
    inRead = nullptr;
    ::CloseHandle(outWrite);
    outWrite = nullptr;
    ::CloseHandle(errWrite);
    errWrite = nullptr;

    if (!ok) {
        res.stdErr = "CreateProcessW(" + cmd.program + ") failed: Win32 error " + std::to_string(createErr);
        closeAll();
        return res;
    }

    auto drainPipe = [](HANDLE h, std::string& dst) {
        char buf[4096];
        DWORD got = 0;
        while (::ReadFile(h, buf, sizeof(buf), &got, nullptr) && got > 0) {
            dst.append(buf, static_cast<std::size_t>(got));
        }
    };

    std::thread outThread([&]() { drainPipe(outRead, res.stdOut); });
    std::thread errThread([&]() { drainPipe(errRead, res.stdErr); });

    std::size_t off = 0;
    while (off < cmd.stdinBytes.size()) {
        const DWORD chunk = static_cast<DWORD>(std::min<std::size_t>(cmd.stdinBytes.size() - off, 65536u));
        DWORD wrote = 0;
        if (!::WriteFile(inWrite, cmd.stdinBytes.data() + off, chunk, &wrote, nullptr) || wrote == 0) {
            break;
        }
        off += static_cast<std::size_t>(wrote);
    }
    ::CloseHandle(inWrite);
    inWrite = nullptr;

    while (!cmd.finish && ::WaitForSingleObject(pi.hProcess, 200) == WAIT_TIMEOUT) {
        if (stopRequest().times > 0) ::TerminateProcess(pi.hProcess, 130);
    }
    outThread.join();
    errThread.join();
    ::CloseHandle(outRead);
    outRead = nullptr;
    ::CloseHandle(errRead);
    errRead = nullptr;

    ::WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD exitCode = static_cast<DWORD>(-1);
    if (::GetExitCodeProcess(pi.hProcess, &exitCode)) {
        res.exitCode = static_cast<int>(exitCode);
    }
    ::CloseHandle(pi.hThread);
    ::CloseHandle(pi.hProcess);
    return res;
#else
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

    std::vector<char*> argv = execArguments(cmd.program, cmd.args);
    const pid_t pid = ::fork();
    if (pid < 0) {
        res.stdErr = std::string("fork() failed: ") + std::strerror(errno);
        closePipes();
        return res;
    }

    if (pid == 0) {
        // A terminal's Ctrl+C goes to its whole process group: whether it ends this command is the
        // launcher's to say.
        if (stopRequest().watched) ::setpgid(0, 0);
        ::dup2(inPipe[0], STDIN_FILENO);
        ::dup2(outPipe[1], STDOUT_FILENO);
        ::dup2(errPipe[1], STDERR_FILENO);
        closePipes();
        resetSignals();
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

        // Each time: one that comes before the command's exec is only noted there.
        if (!cmd.finish && stopRequest().times > 0) ::kill(pid, SIGTERM);
        const int pr = ::poll(fds, static_cast<nfds_t>(nfds), stopRequest().watched ? 200 : 5000);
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
#endif
}

bool spawnDetachedDaemon(const std::string& program,
                         const std::vector<std::string>& args,
                         const std::string& workDir,
                         const std::string& logPath,
                         const std::vector<std::string>& envAllowlist,
                         std::string* errorOut,
                         std::intptr_t* process) {
#if defined(_WIN32)
    // Build allowlisted Unicode environment block (sorted case-insensitively per Win32 spec).
    std::vector<std::pair<std::wstring, std::wstring>> envPairs;
    envPairs.reserve(envAllowlist.size());
    for (const auto& key : envAllowlist) {
        if (key.empty() || key.find('=') != std::string::npos) continue;
        const std::wstring wkey = utf8ToWideWin(key);
        const DWORD need = ::GetEnvironmentVariableW(wkey.c_str(), nullptr, 0);
        if (need == 0) continue;
        std::wstring wval(need, L'\0');
        const DWORD got = ::GetEnvironmentVariableW(wkey.c_str(), wval.data(), need);
        if (got == 0 && ::GetLastError() != ERROR_SUCCESS) continue;
        wval.resize(got);
        envPairs.emplace_back(wkey, std::move(wval));
    }
    std::sort(envPairs.begin(), envPairs.end(), [](const auto& a, const auto& b) {
        return ::_wcsicmp(a.first.c_str(), b.first.c_str()) < 0;
    });
    std::vector<wchar_t> envBlock;
    for (const auto& [k, v] : envPairs) {
        envBlock.insert(envBlock.end(), k.begin(), k.end());
        envBlock.push_back(L'=');
        envBlock.insert(envBlock.end(), v.begin(), v.end());
        envBlock.push_back(L'\0');
    }
    if (envBlock.empty()) envBlock.push_back(L'\0');
    envBlock.push_back(L'\0');

    SECURITY_ATTRIBUTES inheritable{};
    inheritable.nLength = sizeof(inheritable);
    inheritable.bInheritHandle = TRUE;

    HANDLE hNull = ::CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 &inheritable, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (hNull == INVALID_HANDLE_VALUE) {
        if (errorOut) *errorOut = "CreateFileW(NUL) failed: Win32 error " + std::to_string(::GetLastError());
        return false;
    }

    WinSelfOnlyDacl logDacl(TRUE);
    if (!logDacl.valid) {
        ::CloseHandle(hNull);
        if (errorOut) *errorOut = "failed to build self-only DACL for daemon log";
        return false;
    }
    const std::wstring logPathW = utf8ToWideWin(logPath);
    HANDLE hLog = ::CreateFileW(logPathW.c_str(), GENERIC_WRITE,
                                FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,  // it is renamed while open
                                &logDacl.sa, CREATE_ALWAYS,
                                FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (hLog == INVALID_HANDLE_VALUE) {
        const DWORD e = ::GetLastError();
        ::CloseHandle(hNull);
        if (errorOut) *errorOut = "CreateFileW(" + logPath + ") failed: Win32 error " + std::to_string(e);
        return false;
    }
    FILE_BASIC_INFO binfo{};
    if (!::GetFileInformationByHandleEx(hLog, FileBasicInfo, &binfo, sizeof(binfo)) ||
        (binfo.FileAttributes & (FILE_ATTRIBUTE_REPARSE_POINT | FILE_ATTRIBUTE_DIRECTORY)) != 0) {
        ::CloseHandle(hLog);
        ::CloseHandle(hNull);
        if (errorOut) *errorOut = "refused non-regular or reparse-point daemon log path: " + logPath;
        return false;
    }

    SIZE_T attrSize = 0;
    ::InitializeProcThreadAttributeList(nullptr, 1, 0, &attrSize);
    std::vector<std::uint8_t> attrBuf(attrSize);
    auto* attrList = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attrBuf.data());
    HANDLE inheritList[2] = {hNull, hLog};
    if (!::InitializeProcThreadAttributeList(attrList, 1, 0, &attrSize) ||
        !::UpdateProcThreadAttribute(attrList, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST,
                                     inheritList, sizeof(inheritList), nullptr, nullptr)) {
        ::CloseHandle(hLog);
        ::CloseHandle(hNull);
        if (errorOut) *errorOut = "InitializeProcThreadAttributeList failed";
        return false;
    }

    STARTUPINFOEXW siEx{};
    siEx.StartupInfo.cb = sizeof(siEx);
    siEx.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
    siEx.StartupInfo.hStdInput = hNull;
    siEx.StartupInfo.hStdOutput = hLog;
    siEx.StartupInfo.hStdError = hLog;
    siEx.lpAttributeList = attrList;

    const std::wstring programW = utf8ToWideWin(program);
    std::wstring cmdLineW = buildWinCommandLine(program, args);
    std::vector<wchar_t> cmdMutable(cmdLineW.begin(), cmdLineW.end());
    cmdMutable.push_back(L'\0');
    const std::wstring workDirW = utf8ToWideWin(workDir);

    PROCESS_INFORMATION pi{};
    const DWORD flags = CREATE_NO_WINDOW | DETACHED_PROCESS | CREATE_NEW_PROCESS_GROUP |
                        CREATE_UNICODE_ENVIRONMENT | EXTENDED_STARTUPINFO_PRESENT;
    const BOOL ok = ::CreateProcessW(
        programW.c_str(),
        cmdMutable.data(),
        nullptr,
        nullptr,
        TRUE,
        flags,
        envBlock.data(),
        workDirW.empty() ? nullptr : workDirW.c_str(),
        &siEx.StartupInfo,
        &pi);
    const DWORD createErr = ok ? 0 : ::GetLastError();
    ::DeleteProcThreadAttributeList(attrList);
    ::CloseHandle(hLog);
    ::CloseHandle(hNull);
    if (!ok) {
        if (errorOut) *errorOut = "CreateProcessW(" + program + ") failed: Win32 error " + std::to_string(createErr);
        return false;
    }
    ::CloseHandle(pi.hThread);
    *process = reinterpret_cast<std::intptr_t>(pi.hProcess);
    return true;
#else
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

    std::vector<char*> argv = execArguments(program, args);
    std::vector<char*> envp;
    envp.reserve(envStrings.size() + 1);
    for (auto& kv : envStrings) envp.push_back(kv.data());
    envp.push_back(nullptr);

    // logosd has to inherit what this process holds open: in an AppImage the mount lasts until nobody holds the
    // runtime's pipe any more, and logosd runs from it. So nothing is closed here, unlike in `logosctl daemon start`,
    // and a file that logosd must not have needs FD_CLOEXEC, a lock above all.
    const pid_t child = ::fork();
    if (child < 0) {
        if (errorOut) *errorOut = std::string("fork() failed: ") + std::strerror(errno);
        ::close(errPipe[0]);
        ::close(errPipe[1]);
        return false;
    }
    if (child == 0) {
        ::close(errPipe[0]);
        (void)::setsid();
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
        resetSignals();
        ::execve(program.c_str(), argv.data(), envp.data());
        const int e = errno;
        if (::write(errPipe[1], &e, sizeof(e)) < 0) {}
        _exit(127);
    }

    ::close(errPipe[1]);
    int childErr = 0;
    ssize_t n;
    do {
        n = ::read(errPipe[0], &childErr, sizeof(childErr));
    } while (n < 0 && errno == EINTR);
    ::close(errPipe[0]);
    if (n > 0 && childErr != 0) {
        while (::waitpid(child, nullptr, 0) < 0 && errno == EINTR) {}
        if (errorOut) {
            *errorOut = "failed to exec " + program + ": " + std::strerror(childErr);
        }
        return false;
    }
    *process = child;
    return true;
#endif
}

// What a command that failed says. logosctl puts a refusal of the session into its answer, on standard output.
static std::string saidBy(const ProcessResult& r, const std::string& command) {
    if (!r.stdErr.empty()) return r.stdErr;
    if (!r.stdOut.empty()) return r.stdOut;
    return command + " failed with exit " + std::to_string(r.exitCode);
}

bool deliverOpenLink(const std::string& logosctlPath,
                     const std::string& sessionDir,
                     const ShellAddress& shell,
                     const std::string& url,
                     std::string* errorOut,
                     const CommandRunner& runner) {
    if (url.empty() || url.size() > 8192u || hasControlBytes(url)) {
        if (errorOut) *errorOut = "invalid basecamp:// URL";
        return false;
    }
    if (!isHex64(shell.linkRootHex)) {
        if (errorOut) *errorOut = "invalid basecamp_shell_link contract root";
        return false;
    }
    const ProcessCommand cmd = buildOpenLinkCommand(logosctlPath, sessionDir, shell, url);
    const CommandRunner fn = runner ? runner : CommandRunner(&runPosixProcess);
    const ProcessResult res = fn(cmd);
    if (res.exitCode != 0) {
        if (errorOut) *errorOut = saidBy(res, "logosctl call open_link");
        return false;
    }
    return true;
}

bool waitShellWindow(const std::string& logosctlPath,
                     const std::string& sessionDir,
                     const ShellAddress& shell,
                     std::uint32_t timeoutMs,
                     std::string* errorOut,
                     const CommandRunner& runner) {
    if (!isHex64(shell.linkRootHex)) {
        if (errorOut) *errorOut = "invalid basecamp_shell_link contract root";
        return false;
    }
    const ProcessCommand cmd = buildWaitWindowCommand(logosctlPath, sessionDir, shell, timeoutMs);
    const CommandRunner fn = runner ? runner : CommandRunner(&runPosixProcess);
    const ProcessResult res = fn(cmd);
    if (res.exitCode != 0) {
        if (errorOut) *errorOut = saidBy(res, "logosctl call wait_window");
        return false;
    }
    if (res.stdOut.find("false") != std::string::npos) {   // {"ready": false}
        if (errorOut) *errorOut = kNoWindow;
        return false;
    }
    return true;
}

// Calls a method of `basecamp_shell_link` that shows the version in the window. True when it did.
static bool showInWindow(const std::string& logosctlPath,
                         const std::string& sessionDir,
                         const ShellAddress& shell,
                         const char* method,
                         const std::string& version,
                         const std::vector<std::string>& more,
                         const CommandRunner& runner) {
    if (!isHex64(shell.linkRootHex)) return false;
    std::string text = version.substr(0, 64u);
    if (text.size() < version.size()) {   // not in the middle of a character
        while (!text.empty() && (static_cast<unsigned char>(version[text.size()]) & 0xc0u) == 0x80u) text.pop_back();
    }
    ProcessCommand cmd;
    cmd.program = logosctlPath;
    cmd.args = {"--session-dir", sessionDir, "call", "basecamp_shell", "--instance", shell.instance,
                "--contract", shell.linkRootHex, method, "version=" + text};
    cmd.args.insert(cmd.args.end(), more.begin(), more.end());
    const ProcessResult res = (runner ? runner : CommandRunner(&runPosixProcess))(cmd);
    return res.exitCode == 0 && res.stdOut.find("true") != std::string::npos;   // {"shown": true}
}

bool tellOtherVersion(const std::string& logosctlPath,
                      const std::string& sessionDir,
                      const ShellAddress& shell,
                      const std::string& version,
                      const CommandRunner& runner) {
    return showInWindow(logosctlPath, sessionDir, shell, "other_version_started", version, {}, runner);
}

bool tellRenewed(const std::string& logosctlPath,
                 const std::string& sessionDir,
                 const ShellAddress& shell,
                 const std::string& version,
                 std::uint32_t parts,
                 std::uint32_t leftOut,
                 const CommandRunner& runner) {
    return showInWindow(logosctlPath, sessionDir, shell, "session_renewed", version,
                        {"parts=" + std::to_string(parts), "left_out=" + std::to_string(leftOut)}, runner);
}

bool relaunchUiGroup(const RelaunchUiGroupSpec& spec,
                     const UiGroupHostAliveProbe& isHostAlive,
                     std::string* errorOut,
                     const CommandRunner& runner) {
    if (!isHostAlive) {
        if (errorOut) *errorOut = "missing ui group status probe";
        return false;
    }
    if (!isHex64(spec.shell.linkRootHex)) {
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
    startCmd.args = {"--session-dir", spec.sessionDir, "module", "start", "basecamp_shell", "--instance",
                     spec.shell.instance};
    const ProcessResult startRes = fn(startCmd);
    if (startRes.exitCode != 0) {
        if (errorOut) *errorOut = saidBy(startRes, "logosctl module start basecamp_shell --instance " + spec.shell.instance);
        return false;
    }

    if (!waitShellWindow(spec.logosctlPath, spec.sessionDir, spec.shell,
                         spec.waitWindowTimeoutMs, errorOut, fn)) {
        return false;
    }

    if (!spec.linkUrl.empty()) {
        if (!deliverOpenLink(spec.logosctlPath, spec.sessionDir, spec.shell,
                             spec.linkUrl, errorOut, fn)) {
            return false;
        }
    }
    return true;
}

}  // namespace logos::launcher

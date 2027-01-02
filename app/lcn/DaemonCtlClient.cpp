#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#ifndef SIO_AF_UNIX_GETPEERPID
#define SIO_AF_UNIX_GETPEERPID _WSAIOR(IOC_VENDOR, 256)
#endif
#endif

#include "DaemonCtlClient.h"

#include <logos/sdk/wipe.hpp>

#include <chrono>
#include <cstring>
#include <mutex>

#if !defined(_WIN32) && (defined(__unix__) || defined(__APPLE__))
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>
#ifdef __APPLE__
#include <sys/ucred.h>
#endif
#endif

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

std::vector<std::uint8_t> encodeEmptyMap() {
    return logos::sdk::cbor::encode(Value::map({}));
}

#if defined(_WIN32)
int remainingMs(std::chrono::steady_clock::time_point deadline) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) return 0;
    return static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
}

bool ensureWinsock(std::string* err) {
    static std::once_flag once;
    static int initRc = 0;
    std::call_once(once, []() {
        WSADATA wsa{};
        initRc = ::WSAStartup(MAKEWORD(2, 2), &wsa);
    });
    if (initRc != 0) {
        if (err) *err = "WSAStartup failed: " + std::to_string(initRc);
        return false;
    }
    return true;
}

bool readTokenUserSid(HANDLE procHandle, std::vector<std::uint8_t>& buf, PSID* sidOut, std::string* err) {
    HANDLE tok = nullptr;
    if (!::OpenProcessToken(procHandle, TOKEN_QUERY, &tok)) {
        if (err) *err = "OpenProcessToken failed: " + std::to_string(::GetLastError());
        return false;
    }
    DWORD needed = 0;
    ::GetTokenInformation(tok, TokenUser, nullptr, 0, &needed);
    if (needed == 0 || ::GetLastError() != ERROR_INSUFFICIENT_BUFFER) {
        const DWORD e = ::GetLastError();
        ::CloseHandle(tok);
        if (err) *err = "GetTokenInformation(TokenUser) size query failed: " + std::to_string(e);
        return false;
    }
    buf.resize(needed);
    if (!::GetTokenInformation(tok, TokenUser, buf.data(), needed, &needed)) {
        const DWORD e = ::GetLastError();
        ::CloseHandle(tok);
        if (err) *err = "GetTokenInformation(TokenUser) failed: " + std::to_string(e);
        return false;
    }
    ::CloseHandle(tok);
    auto* tu = reinterpret_cast<TOKEN_USER*>(buf.data());
    if (!tu || !tu->User.Sid || !::IsValidSid(tu->User.Sid)) {
        if (err) *err = "invalid token user SID";
        return false;
    }
    *sidOut = tu->User.Sid;
    return true;
}

bool waitSocketWin(SOCKET s, short events, std::chrono::steady_clock::time_point deadline, std::string* err) {
    while (true) {
        WSAPOLLFD pfd{};
        pfd.fd = s;
        pfd.events = events;
        const int rem = remainingMs(deadline);
        const int r = ::WSAPoll(&pfd, 1, rem);
        if (r > 0) return true;
        if (r == 0) {
            if (err) *err = "socket operation timed out";
            return false;
        }
        const int werr = ::WSAGetLastError();
        if (werr != WSAEINTR) {
            if (err) *err = "WSAPoll failed: " + std::to_string(werr);
            return false;
        }
    }
}

bool queryAfUnixPeerPid(SOCKET s, ULONG* pidOut, std::string* err) {
    ULONG peerPid = 0;
    DWORD bytesReturned = 0;
    if (::WSAIoctl(s, SIO_AF_UNIX_GETPEERPID, nullptr, 0, &peerPid, sizeof(peerPid),
                   &bytesReturned, nullptr, nullptr) != 0) {
        if (err) *err = "SIO_AF_UNIX_GETPEERPID failed: " + std::to_string(::WSAGetLastError());
        return false;
    }
    // Note: Windows `afunix.sys` populates `peerPid` and returns 0 while leaving `bytesReturned == 0`
    // (matching `logos-core-nim/src/logos_core/transport/io/sock_win.c:lcn_win_peer_pid`).
    if (peerPid == 0) {
        if (err) {
            *err = "SIO_AF_UNIX_GETPEERPID returned invalid peer PID (pid=0, bytes=" +
                   std::to_string(bytesReturned) + ")";
        }
        return false;
    }
    *pidOut = peerPid;
    return true;
}

bool verifyPeerOwnerSidWin(SOCKET s, std::string* err, const void* expectedSidOverride = nullptr,
                           std::chrono::steady_clock::time_point* waitPeerDeadline = nullptr) {
    // [P6-C6] Race-free Windows AF_UNIX peer authentication:
    //   1. Query peer PID via SIO_AF_UNIX_GETPEERPID (if `waitPeerDeadline` is set, retry briefly
    //      while `afunix.sys` reports peerPid == 0 because the server has not yet called accept()).
    //   2. Open peer process with PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE.
    //   3. Compare peer process TokenUser SID against current process TokenUser SID via EqualSid.
    //   4. Re-check WaitForSingleObject(hPeer, 0) == WAIT_TIMEOUT and peer PID stability (TRN-0358).
    ULONG peerPid = 0;
    while (true) {
        DWORD bytesReturned = 0;
        peerPid = 0;
        if (::WSAIoctl(s, SIO_AF_UNIX_GETPEERPID, nullptr, 0, &peerPid, sizeof(peerPid),
                       &bytesReturned, nullptr, nullptr) != 0) {
            if (err) *err = "SIO_AF_UNIX_GETPEERPID failed: " + std::to_string(::WSAGetLastError());
            return false;
        }
        if (peerPid != 0) {
            break;
        }
        if (!waitPeerDeadline || std::chrono::steady_clock::now() >= *waitPeerDeadline) {
            if (err) {
                *err = "SIO_AF_UNIX_GETPEERPID returned invalid peer PID (pid=0, bytes=" +
                       std::to_string(bytesReturned) + ")";
            }
            return false;
        }
        ::Sleep(5);
    }
    HANDLE hPeer = ::OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION | SYNCHRONIZE, FALSE, peerPid);
    if (!hPeer) {
        if (err) *err = "OpenProcess(peerPid=" + std::to_string(peerPid) + ") failed: " +
                        std::to_string(::GetLastError());
        return false;
    }
    std::vector<std::uint8_t> peerBuf;
    PSID peerSid = nullptr;
    if (!readTokenUserSid(hPeer, peerBuf, &peerSid, err)) {
        ::CloseHandle(hPeer);
        return false;
    }
    std::vector<std::uint8_t> selfBuf;
    PSID expectedSid = nullptr;
    if (expectedSidOverride != nullptr) {
        expectedSid = const_cast<void*>(expectedSidOverride);
        if (!::IsValidSid(expectedSid)) {
            ::CloseHandle(hPeer);
            if (err) *err = "invalid expected SID";
            return false;
        }
    } else {
        if (!readTokenUserSid(::GetCurrentProcess(), selfBuf, &expectedSid, err)) {
            ::CloseHandle(hPeer);
            return false;
        }
    }
    if (!::EqualSid(peerSid, expectedSid)) {
        ::CloseHandle(hPeer);
        if (err) *err = "peer SID does not match current user SID (peerPid=" + std::to_string(peerPid) + ")";
        return false;
    }
    // [TRN-0358, P6-C6] Confirm the opened peer process is still live and still bound to the socket.
    if (::WaitForSingleObject(hPeer, 0) != WAIT_TIMEOUT) {
        ::CloseHandle(hPeer);
        if (err) *err = "peer process exited during SID verification (PID-reuse guard)";
        return false;
    }
    ULONG peerPidAfter = 0;
    if (!queryAfUnixPeerPid(s, &peerPidAfter, err) || peerPidAfter != peerPid) {
        ::CloseHandle(hPeer);
        if (err) *err = "peer PID changed during SID verification";
        return false;
    }
    ::CloseHandle(hPeer);
    return true;
}

OwnerSocketHandle connectWinUnixSocketVerified(const std::string& path, int timeoutMs, std::string* err) {
    if (!ensureWinsock(err)) return kInvalidOwnerSocket;
    if (path.empty()) {
        if (err) *err = "empty unix socket path";
        return kInvalidOwnerSocket;
    }
    SOCKADDR_UN addr{};
    if (path.size() >= sizeof(addr.sun_path)) {
        if (err) *err = "socket path exceeds sun_path length: " + path;
        return kInvalidOwnerSocket;
    }
    SOCKET s = ::WSASocketW(AF_UNIX, SOCK_STREAM, 0, nullptr, 0, WSA_FLAG_NO_HANDLE_INHERIT);
    if (s == INVALID_SOCKET) {
        s = ::socket(AF_UNIX, SOCK_STREAM, 0);
    }
    if (s == INVALID_SOCKET) {
        if (err) *err = "socket(AF_UNIX) failed: " + std::to_string(::WSAGetLastError());
        return kInvalidOwnerSocket;
    }
    u_long nonBlocking = 1;
    if (::ioctlsocket(s, FIONBIO, &nonBlocking) != 0) {
        if (err) *err = "ioctlsocket(FIONBIO) failed: " + std::to_string(::WSAGetLastError());
        ::closesocket(s);
        return kInvalidOwnerSocket;
    }

    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    addr.sun_path[path.size()] = '\0';

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    if (::connect(s, reinterpret_cast<const struct sockaddr*>(&addr), static_cast<int>(sizeof(addr))) != 0) {
        const int werr = ::WSAGetLastError();
        if (werr != WSAEWOULDBLOCK && werr != WSAEINPROGRESS) {
            if (err) *err = "connect(" + path + ") failed: WSA error " + std::to_string(werr);
            ::closesocket(s);
            return kInvalidOwnerSocket;
        }
        if (!waitSocketWin(s, POLLWRNORM, deadline, err)) {
            ::closesocket(s);
            return kInvalidOwnerSocket;
        }
        int soErr = 0;
        int len = static_cast<int>(sizeof(soErr));
        if (::getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soErr), &len) != 0 || soErr != 0) {
            if (err) *err = "connect(" + path + ") failed: SO_ERROR " + std::to_string(soErr);
            ::closesocket(s);
            return kInvalidOwnerSocket;
        }
    }

    auto peerDeadline = deadline;
    if (!verifyPeerOwnerSidWin(s, err, nullptr, &peerDeadline)) {
        ::closesocket(s);
        return kInvalidOwnerSocket;
    }
    return static_cast<OwnerSocketHandle>(s);
}

bool writeAllWin(SOCKET s, std::span<const std::uint8_t> data,
                 std::chrono::steady_clock::time_point deadline, std::string* err) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const int chunk = static_cast<int>(std::min<std::size_t>(data.size() - sent, 1u << 20));
        const int n = ::send(s, reinterpret_cast<const char*>(data.data() + sent), chunk, 0);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        const int werr = ::WSAGetLastError();
        if (n == SOCKET_ERROR && (werr == WSAEWOULDBLOCK || werr == WSAEINTR)) {
            if (!waitSocketWin(s, POLLWRNORM, deadline, err)) return false;
            continue;
        }
        if (err) *err = "send failed: WSA error " + std::to_string(werr);
        return false;
    }
    return true;
}

bool readExactWin(SOCKET s, std::span<std::uint8_t> buf,
                  std::chrono::steady_clock::time_point deadline, std::string* err) {
    std::size_t got = 0;
    while (got < buf.size()) {
        const int chunk = static_cast<int>(std::min<std::size_t>(buf.size() - got, 1u << 20));
        const int n = ::recv(s, reinterpret_cast<char*>(buf.data() + got), chunk, 0);
        if (n > 0) {
            got += static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0) {
            if (err) *err = "peer closed connection";
            return false;
        }
        const int werr = ::WSAGetLastError();
        if (werr == WSAEWOULDBLOCK || werr == WSAEINTR) {
            if (!waitSocketWin(s, POLLRDNORM, deadline, err)) return false;
            continue;
        }
        if (err) *err = "recv failed: WSA error " + std::to_string(werr);
        return false;
    }
    return true;
}
#elif defined(__unix__) || defined(__APPLE__)
int remainingMs(std::chrono::steady_clock::time_point deadline) {
    const auto now = std::chrono::steady_clock::now();
    if (now >= deadline) return 0;
    return static_cast<int>(
        std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
}

bool waitFd(int fd, short events, std::chrono::steady_clock::time_point deadline, std::string* err) {
    while (true) {
        struct pollfd pfd {};
        pfd.fd = fd;
        pfd.events = events;
        const int rem = remainingMs(deadline);
        const int r = ::poll(&pfd, 1, rem);
        if (r > 0) return true;
        if (r == 0) {
            if (err) *err = "socket operation timed out";
            return false;
        }
        if (errno != EINTR) {
            if (err) *err = std::string("poll failed: ") + std::strerror(errno);
            return false;
        }
    }
}

bool verifyPeerOwnerUid(int fd, std::string* err) {
    const uid_t selfUid = ::geteuid();
#if defined(__APPLE__)
    uid_t peerUid = static_cast<uid_t>(-1);
    gid_t peerGid = static_cast<gid_t>(-1);
    if (::getpeereid(fd, &peerUid, &peerGid) != 0) {
        if (err) *err = std::string("getpeereid failed: ") + std::strerror(errno);
        return false;
    }
    if (peerUid != selfUid) {
        if (err) {
            *err = "peer uid " + std::to_string(peerUid) + " does not match current uid " +
                   std::to_string(selfUid);
        }
        return false;
    }
    return true;
#elif defined(__linux__)
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) {
        if (err) *err = std::string("SO_PEERCRED failed: ") + std::strerror(errno);
        return false;
    }
    if (cred.uid != selfUid) {
        if (err) {
            *err = "peer uid " + std::to_string(cred.uid) + " does not match current uid " +
                   std::to_string(selfUid);
        }
        return false;
    }
    return true;
#else
    (void)fd;
    (void)selfUid;
    (void)err;
    return true;
#endif
}

int connectUnixSocketVerified(const std::string& path, int timeoutMs, std::string* err) {
    if (path.empty()) {
        if (err) *err = "empty unix socket path";
        return -1;
    }
    struct sockaddr_un addr {};
    if (path.size() >= sizeof(addr.sun_path)) {
        if (err) *err = "socket path exceeds sun_path length: " + path;
        return -1;
    }
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        if (err) *err = std::string("socket(AF_UNIX) failed: ") + std::strerror(errno);
        return -1;
    }
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    const int flags = ::fcntl(fd, F_GETFL, 0);
    if (flags >= 0) ::fcntl(fd, F_SETFL, flags | O_NONBLOCK);
#ifdef SO_NOSIGPIPE
    int one = 1;
    ::setsockopt(fd, SOL_SOCKET, SO_NOSIGPIPE, &one, sizeof(one));
#endif

    addr.sun_family = AF_UNIX;
    std::memcpy(addr.sun_path, path.data(), path.size());
    addr.sun_path[path.size()] = '\0';

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    if (::connect(fd, reinterpret_cast<struct sockaddr*>(&addr), sizeof(addr)) != 0) {
        if (errno != EINPROGRESS && errno != EWOULDBLOCK) {
            if (err) *err = "connect(" + path + "): " + std::strerror(errno);
            ::close(fd);
            return -1;
        }
        if (!waitFd(fd, POLLOUT, deadline, err)) {
            ::close(fd);
            return -1;
        }
        int soErr = 0;
        socklen_t len = sizeof(soErr);
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &len) != 0 || soErr != 0) {
            if (err) *err = "connect(" + path + "): " + std::strerror(soErr ? soErr : errno);
            ::close(fd);
            return -1;
        }
    }

    if (!verifyPeerOwnerUid(fd, err)) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool writeAll(int fd, std::span<const std::uint8_t> data,
              std::chrono::steady_clock::time_point deadline, std::string* err) {
    std::size_t sent = 0;
    while (sent < data.size()) {
        int sendFlags = 0;
#ifdef MSG_NOSIGNAL
        sendFlags = MSG_NOSIGNAL;
#endif
        const ssize_t n = ::send(fd, data.data() + sent, data.size() - sent, sendFlags);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            if (!waitFd(fd, POLLOUT, deadline, err)) return false;
            continue;
        }
        if (err) *err = std::string("send failed: ") + std::strerror(errno);
        return false;
    }
    return true;
}

bool readExact(int fd, std::span<std::uint8_t> buf,
               std::chrono::steady_clock::time_point deadline, std::string* err) {
    std::size_t got = 0;
    while (got < buf.size()) {
        const ssize_t n = ::recv(fd, buf.data() + got, buf.size() - got, 0);
        if (n > 0) {
            got += static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0) {
            if (err) *err = "peer closed connection";
            return false;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            if (!waitFd(fd, POLLIN, deadline, err)) return false;
            continue;
        }
        if (err) *err = std::string("recv failed: ") + std::strerror(errno);
        return false;
    }
    return true;
}
#endif

}  // namespace

OwnerSocketHandle connectOwnerSocketHandle(const std::string& path, int timeoutMs, std::string* errorOut) {
#if defined(_WIN32)
    return connectWinUnixSocketVerified(path, timeoutMs, errorOut);
#elif defined(__unix__) || defined(__APPLE__)
    return static_cast<OwnerSocketHandle>(connectUnixSocketVerified(path, timeoutMs, errorOut));
#else
    (void)path;
    (void)timeoutMs;
    if (errorOut) *errorOut = "Unix sockets are not available on this platform";
    return kInvalidOwnerSocket;
#endif
}

void closeOwnerSocket(OwnerSocketHandle handle) noexcept {
    if (handle == kInvalidOwnerSocket) return;
#if defined(_WIN32)
    ::closesocket(static_cast<SOCKET>(handle));
#elif defined(__unix__) || defined(__APPLE__)
    ::close(static_cast<int>(handle));
#endif
}

#if defined(_WIN32)
bool verifyWindowsPeerOwnerSid(OwnerSocketHandle sock,
                               std::string* errorOut,
                               const void* expectedSidOverride) {
    if (sock == kInvalidOwnerSocket) {
        if (errorOut) *errorOut = "invalid socket handle";
        return false;
    }
    return verifyPeerOwnerSidWin(static_cast<SOCKET>(sock), errorOut, expectedSidOverride);
}
#endif

int connectOwnerSocket(const std::string& path, int timeoutMs, std::string* errorOut) {
#if defined(__unix__) || defined(__APPLE__)
    return connectUnixSocketVerified(path, timeoutMs, errorOut);
#else
    (void)path;
    (void)timeoutMs;
    if (errorOut) *errorOut = "connectOwnerSocket(int) is POSIX-only; use connectOwnerSocketHandle";
    return -1;
#endif
}

std::vector<std::uint8_t> encodeFramedMessage(std::span<const std::uint8_t> cborBody) {
    std::vector<std::uint8_t> frame;
    frame.resize(4 + cborBody.size());
    const std::uint32_t n = static_cast<std::uint32_t>(cborBody.size());
    frame[0] = static_cast<std::uint8_t>((n >> 24) & 0xFF);
    frame[1] = static_cast<std::uint8_t>((n >> 16) & 0xFF);
    frame[2] = static_cast<std::uint8_t>((n >> 8) & 0xFF);
    frame[3] = static_cast<std::uint8_t>(n & 0xFF);
    if (!cborBody.empty()) {
        std::memcpy(frame.data() + 4, cborBody.data(), cborBody.size());
    }
    return frame;
}

std::optional<std::uint32_t> decodeFrameLength(std::span<const std::uint8_t> header4) {
    if (header4.size() < 4) return std::nullopt;
    const std::uint32_t len = (static_cast<std::uint32_t>(header4[0]) << 24) |
                              (static_cast<std::uint32_t>(header4[1]) << 16) |
                              (static_cast<std::uint32_t>(header4[2]) << 8) |
                              static_cast<std::uint32_t>(header4[3]);
    return len;
}

std::vector<std::uint8_t> encodeCtlCommand(const Value& commandMap) {
    Value envelope = Value::map({
        Entry{Value::text("command"), commandMap},
        Entry{Value::text("protocol"), Value::text(kCtlProtocol)},
    });
    return logos::sdk::cbor::encode(envelope);
}

CtlReply decodeCtlReply(std::span<const std::uint8_t> cborBytes) {
    CtlReply reply;
    auto decoded = logos::sdk::cbor::decode(cborBytes);
    if (!decoded) {
        reply.error_message = std::string("ctl reply CBOR decode failed: ") + decoded.error().what;
        return reply;
    }
    if (!decoded->is(Kind::Map)) {
        reply.error_message = "ctl reply is not a CBOR map";
        return reply;
    }
    const Value* proto = decoded->find("protocol");
    if (!proto || !proto->is(Kind::Text) || proto->text_view() != kCtlProtocol) {
        reply.error_message = "ctl reply protocol mismatch";
        return reply;
    }
    if (const Value* dep = decoded->find("deployment"); dep && dep->is(Kind::Text)) {
        reply.deployment = std::string(dep->text_view());
    }
    const Value* outcome = decoded->find("outcome");
    if (!outcome || !outcome->is(Kind::Map)) {
        reply.error_message = "ctl reply missing outcome map";
        return reply;
    }
    const Value* status = outcome->find("status");
    if (!status || !status->is(Kind::Text)) {
        reply.error_message = "ctl outcome missing status";
        return reply;
    }
    const std::string_view st = status->text_view();
    if (st == "ok") {
        reply.ok = true;
        if (const Value* res = outcome->find("result"); res && res->is(Kind::Bytes)) {
            reply.result_cbor.assign(res->data().begin(), res->data().end());
        }
        return reply;
    }
    if (st == "rc-error") {
        reply.is_rc_error = true;
        if (const Value* code = outcome->find("code"); code && code->is(Kind::Uint)) {
            reply.rc_code = static_cast<std::uint8_t>(code->arg());
        }
        if (const Value* msg = outcome->find("message"); msg && msg->is(Kind::Text)) {
            reply.error_message = std::string(msg->text_view());
        } else {
            reply.error_message = "runtime control error code " + std::to_string(reply.rc_code);
        }
        if (const Value* det = outcome->find("detail"); det && det->is(Kind::Bytes)) {
            reply.detail_cbor.assign(det->data().begin(), det->data().end());
        }
        return reply;
    }
    if (st == "refused") {
        reply.is_refused = true;
        if (const Value* rsn = outcome->find("reason"); rsn && rsn->is(Kind::Text)) {
            reply.error_reason = std::string(rsn->text_view());
        }
        if (const Value* msg = outcome->find("message"); msg && msg->is(Kind::Text)) {
            reply.error_message = std::string(msg->text_view());
        } else {
            reply.error_message = "ctl command refused: " + reply.error_reason;
        }
        return reply;
    }
    reply.error_message = "unknown ctl outcome status: " + std::string(st);
    return reply;
}

DaemonCtlClient::DaemonCtlClient(std::string socketPath)
    : socket_path_(std::move(socketPath)) {}

bool DaemonCtlClient::ping(int timeoutMs) const {
    std::string err;
    return daemonInfo(&err, timeoutMs).has_value();
}

static thread_local bool t_neverWaits = false;
void neverWaitHere() noexcept { t_neverWaits = true; }
bool mayWaitHere() noexcept { return !t_neverWaits; }

CtlReply DaemonCtlClient::roundTrip(const Value& commandMap, int timeoutMs) const {
    const auto isBusy = [](const CtlReply& reply) { return reply.is_refused && reply.error_reason == "busy"; };
    CtlReply reply = askWhenFree(timeoutMs, [&](int leftMs) { return ask(commandMap, leftMs); }, isBusy);
    if (isBusy(reply)) reply.error_message = kStillBusy;
    return reply;
}

CtlReply DaemonCtlClient::ask(const Value& commandMap, int timeoutMs) const {
    CtlReply reply;
#if defined(_WIN32)
    std::string err;
    const OwnerSocketHandle h = connectOwnerSocketHandle(socketPath(), timeoutMs, &err);
    if (h == kInvalidOwnerSocket) {
        reply.error_message = err;
        return reply;
    }
    const SOCKET s = static_cast<SOCKET>(h);
    const auto closeSock = [&]() { closeOwnerSocket(h); };

    std::vector<std::uint8_t> body = encodeCtlCommand(commandMap);
    if (body.size() > kMaxCtlFrameBytes) {
        closeSock();
        reply.error_message = "ctl request exceeds 32 MiB limit";
        return reply;
    }
    std::vector<std::uint8_t> frame = encodeFramedMessage(body);
    reply.no_answer = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    const bool wrote = writeAllWin(s, frame, deadline, &err);
    std::array<std::uint8_t, 4> hdr{};
    const auto readDeadline = wrote
                                  ? deadline
                                  : std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    if (!readExactWin(s, hdr, readDeadline, &err)) {
        closeSock();
        reply.error_message = err;
        return reply;
    }
    const auto lenOpt = decodeFrameLength(hdr);
    if (!lenOpt || *lenOpt > kMaxCtlFrameBytes) {
        closeSock();
        reply.error_message = "ctl reply frame length out of bounds";
        return reply;
    }
    std::vector<std::uint8_t> resp(*lenOpt);
    if (*lenOpt > 0 && !readExactWin(s, resp, readDeadline, &err)) {
        closeSock();
        reply.error_message = err;
        return reply;
    }
    closeSock();
    return decodeCtlReply(resp);
#elif defined(__unix__) || defined(__APPLE__)
    std::string err;
    const int fd = connectUnixSocketVerified(socketPath(), timeoutMs, &err);
    if (fd < 0) {
        reply.error_message = err;
        return reply;
    }
    const auto closeFd = [&]() { ::close(fd); };

    std::vector<std::uint8_t> body = encodeCtlCommand(commandMap);
    if (body.size() > kMaxCtlFrameBytes) {
        closeFd();
        reply.error_message = "ctl request exceeds 32 MiB limit";
        return reply;
    }
    std::vector<std::uint8_t> frame = encodeFramedMessage(body);
    reply.no_answer = true;
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);

    const bool wrote = writeAll(fd, frame, deadline, &err);
    std::array<std::uint8_t, 4> hdr{};
    const auto readDeadline = wrote
                                  ? deadline
                                  : std::chrono::steady_clock::now() + std::chrono::milliseconds(1000);
    if (!readExact(fd, hdr, readDeadline, &err)) {
        closeFd();
        reply.error_message = err;
        return reply;
    }
    const auto lenOpt = decodeFrameLength(hdr);
    if (!lenOpt || *lenOpt > kMaxCtlFrameBytes) {
        closeFd();
        reply.error_message = "ctl reply frame length out of bounds";
        return reply;
    }
    std::vector<std::uint8_t> resp(*lenOpt);
    if (*lenOpt > 0 && !readExact(fd, resp, readDeadline, &err)) {
        closeFd();
        reply.error_message = err;
        return reply;
    }
    closeFd();
    return decodeCtlReply(resp);
#else
    (void)commandMap;
    (void)timeoutMs;
    reply.error_message = "DaemonCtlClient unix socket transport not implemented on this platform";
    return reply;
#endif
}

std::optional<DaemonInfo> DaemonCtlClient::daemonInfo(std::string* errorOut, int timeoutMs) const {
    const CtlReply rep = roundTrip(Value::map({Entry{Value::text("op"), Value::text("daemon-info")}}),
                                   timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = rep.error_message;
        return std::nullopt;
    }
    auto dec = logos::sdk::cbor::decode(rep.result_cbor);
    if (!dec || !dec->is(Kind::Map)) {
        if (errorOut) *errorOut = "invalid daemon-info payload";
        return std::nullopt;
    }
    DaemonInfo info;
    info.deployment = rep.deployment;
    if (const Value* v = dec->find("version"); v && v->is(Kind::Text))
        info.version = std::string(v->text_view());
    if (const Value* v = dec->find("runtime_instance_id"); v && v->is(Kind::Text))
        info.runtime_instance_id = std::string(v->text_view());
    if (const Value* v = dec->find("trust_revision"); v && v->is(Kind::Uint))
        info.trust_revision = v->arg();
    if (const Value* v = dec->find("started_at_ms"); v && v->is(Kind::Uint))
        info.started_at_ms = v->arg();
    if (const Value* v = dec->find("socket"); v && v->is(Kind::Text))
        info.socket = std::string(v->text_view());
    if (const Value* v = dec->find("kept_states"); v && v->is(Kind::Bool)) info.kept_states = v->as_bool();
    return info;
}

CtlReply DaemonCtlClient::rcCall(std::string_view method,
                                 std::span<const std::uint8_t> paramsCbor,
                                 std::optional<std::uint32_t> deadlineMs,
                                 int timeoutMs) const {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("op"), Value::text("rc")});
    entries.push_back(Entry{Value::text("method"), Value::text(method)});
    entries.push_back(Entry{Value::text("params"), Value::bytes(paramsCbor)});
    if (deadlineMs) {
        entries.push_back(Entry{Value::text("deadline_ms"), Value::uint(*deadlineMs)});
    }
    return roundTrip(Value::map(std::move(entries)), timeoutMs);
}

CtlReply DaemonCtlClient::rcCallValue(std::string_view method,
                                      const Value& paramsMap,
                                      std::optional<std::uint32_t> deadlineMs,
                                      int timeoutMs) const {
    const std::vector<std::uint8_t> params = logos::sdk::cbor::encode(paramsMap);
    return rcCall(method, params, deadlineMs, timeoutMs);
}

CtlReply DaemonCtlClient::setPackagePin(std::string_view module,
                                        std::string_view package,
                                        std::string_view version,
                                        int timeoutMs) const {
    return roundTrip(Value::map({
                         Entry{Value::text("op"), Value::text("set-package-pin")},
                         Entry{Value::text("module"), Value::text(module)},
                         Entry{Value::text("package"), Value::text(package)},
                         Entry{Value::text("version"), Value::text(version)},
                     }),
                     timeoutMs);
}

CtlReply DaemonCtlClient::setPackagePin(std::string_view module,
                                        std::string_view package,
                                        std::string_view version,
                                        std::span<const std::uint8_t> expectedManifestRoot,
                                        int timeoutMs) const {
    return setPackagePin(module, package, version, expectedManifestRoot, std::nullopt, timeoutMs);
}

CtlReply DaemonCtlClient::setPackagePin(std::string_view module,
                                        std::string_view package,
                                        std::string_view version,
                                        std::span<const std::uint8_t> expectedManifestRoot,
                                        std::optional<std::string_view> placement,
                                        int timeoutMs) const {
    std::vector<Entry> entries;
    if (!expectedManifestRoot.empty()) {
        entries.push_back(Entry{Value::text("expected_manifest_root"),
                                Value::bytes(std::vector<std::uint8_t>(expectedManifestRoot.begin(),
                                                                       expectedManifestRoot.end()))});
    }
    entries.push_back(Entry{Value::text("module"), Value::text(module)});
    entries.push_back(Entry{Value::text("op"), Value::text("set-package-pin")});
    entries.push_back(Entry{Value::text("package"), Value::text(package)});
    if (placement && !placement->empty()) {
        entries.push_back(Entry{Value::text("placement"), Value::text(*placement)});
    }
    entries.push_back(Entry{Value::text("version"), Value::text(version)});
    return roundTrip(Value::map(std::move(entries)), timeoutMs);
}

CtlReply DaemonCtlClient::clearPackagePin(std::string_view module, int timeoutMs) const {
    return roundTrip(Value::map({
                         Entry{Value::text("op"), Value::text("clear-package-pin")},
                         Entry{Value::text("module"), Value::text(module)},
                     }),
                     timeoutMs);
}

std::optional<ConfigureModuleInstallResult> DaemonCtlClient::configureModuleInstall(
    const ConfigureModuleInstallRequest& req,
    std::string* errorOut,
    int timeoutMs) const {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("op"), Value::text("configure-module-install")});
    entries.push_back(Entry{Value::text("module"), Value::text(req.module)});
    if (req.instance && !req.instance->empty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(*req.instance)});
    }
    if (req.host_program && !req.host_program->empty()) {
        entries.push_back(Entry{Value::text("host_program"), Value::text(*req.host_program)});
    }
    if (req.resource) {
        std::vector<Entry> resEntries;
        resEntries.push_back(Entry{Value::text("subdir"), Value::text(req.resource->subdir)});
        if (!req.resource->config_field.empty()) {
            resEntries.push_back(
                Entry{Value::text("config_field"), Value::text(req.resource->config_field)});
        }
        entries.push_back(Entry{Value::text("resource"), Value::map(std::move(resEntries))});
    }
    if (!req.host_channels.empty()) {
        std::vector<Value> chans;
        chans.reserve(req.host_channels.size());
        for (const auto& ch : req.host_channels) {
            std::vector<Entry> ce;
            ce.push_back(Entry{Value::text("name"), Value::text(ch.name)});
            ce.push_back(Entry{Value::text("target_module"), Value::text(ch.target_module)});
            if (ch.target_instance && !ch.target_instance->empty()) {
                ce.push_back(Entry{Value::text("target_instance"), Value::text(*ch.target_instance)});
            }
            if (ch.require_display.has_value()) {
                ce.push_back(Entry{Value::text("require_display"), Value::boolean(*ch.require_display)});
            }
            chans.push_back(Value::map(std::move(ce)));
        }
        entries.push_back(Entry{Value::text("host_channels"), Value::array(std::move(chans))});
    }
    if (!req.permissions.empty()) {
        std::vector<Value> perms;
        perms.reserve(req.permissions.size());
        for (const auto& p : req.permissions) {
            perms.push_back(Value::map({
                Entry{Value::text("constraints"), Value::bytes(p.constraints_cbor)},
                Entry{Value::text("permission"), Value::text(p.permission)},
            }));
        }
        entries.push_back(Entry{Value::text("permissions"), Value::array(std::move(perms))});
    }

    const CtlReply rep = roundTrip(Value::map(std::move(entries)), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    ConfigureModuleInstallResult out;
    out.module = req.module;
    if (!rep.result_cbor.empty()) {
        auto dec = logos::sdk::cbor::decode(rep.result_cbor);
        if (dec && dec->is(Kind::Map)) {
            if (const Value* v = dec->find("module"); v && v->is(Kind::Text))
                out.module = std::string(v->text_view());
            if (const Value* v = dec->find("host_program"); v && v->is(Kind::Text))
                out.host_program = std::string(v->text_view());
            if (const Value* v = dec->find("resource_folder"); v && v->is(Kind::Text))
                out.resource_folder = std::string(v->text_view());
            if (const Value* v = dec->find("channels_set"); v && v->is(Kind::Uint))
                out.channels_set = static_cast<std::uint32_t>(v->arg());
            if (const Value* v = dec->find("permissions_applied"); v && v->is(Kind::Bool))
                out.permissions_applied = v->as_bool();
        }
    }
    return out;
}

std::optional<ClearModuleInstallResult> DaemonCtlClient::clearModuleInstall(
    std::string_view module,
    std::optional<std::string_view> instance,
    std::string* errorOut,
    int timeoutMs) const {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("op"), Value::text("clear-module-install")});
    entries.push_back(Entry{Value::text("module"), Value::text(module)});
    if (instance && !instance->empty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(*instance)});
    }
    const CtlReply rep = roundTrip(Value::map(std::move(entries)), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    ClearModuleInstallResult out;
    out.module = std::string(module);
    if (!rep.result_cbor.empty()) {
        auto dec = logos::sdk::cbor::decode(rep.result_cbor);
        if (dec && dec->is(Kind::Map)) {
            if (const Value* v = dec->find("module"); v && v->is(Kind::Text))
                out.module = std::string(v->text_view());
            if (const Value* v = dec->find("cleared"); v && v->is(Kind::Bool))
                out.cleared = v->as_bool();
            if (const Value* v = dec->find("permissions_revoked"); v && v->is(Kind::Uint))
                out.permissions_revoked = static_cast<std::uint32_t>(v->arg());
        }
    }
    return out;
}

std::optional<ModuleInstallConfigResult> DaemonCtlClient::moduleInstallConfig(
    std::optional<std::string_view> module,
    std::string* errorOut,
    int timeoutMs) const {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("op"), Value::text("module-install-config")});
    if (module && !module->empty()) {
        entries.push_back(Entry{Value::text("module"), Value::text(*module)});
    }
    const CtlReply rep = roundTrip(Value::map(std::move(entries)), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    auto dec = logos::sdk::cbor::decode(rep.result_cbor);
    if (!dec || !dec->is(Kind::Map)) {
        if (errorOut) *errorOut = "invalid module-install-config payload";
        return std::nullopt;
    }
    ModuleInstallConfigResult out;
    if (const Value* v = dec->find("revision"); v && v->is(Kind::Uint))
        out.revision = v->arg();
    if (const Value* arr = dec->find("entries"); arr && arr->is(Kind::Array)) {
        for (const Value& item : arr->items()) {
            if (!item.is(Kind::Map)) continue;
            ModuleInstallConfigEntry e;
            if (const Value* v = item.find("module"); v && v->is(Kind::Text))
                e.module = std::string(v->text_view());
            if (const Value* v = item.find("host_program"); v && v->is(Kind::Text))
                e.host_program = std::string(v->text_view());
            if (const Value* v = item.find("resource_folder"); v && v->is(Kind::Text))
                e.resource_folder = std::string(v->text_view());
            if (const Value* chs = item.find("host_channels"); chs && chs->is(Kind::Array)) {
                for (const Value& c : chs->items()) {
                    if (!c.is(Kind::Map)) continue;
                    CtlHostChannelSpec cs;
                    if (const Value* v = c.find("name"); v && v->is(Kind::Text))
                        cs.name = std::string(v->text_view());
                    if (const Value* v = c.find("target_module"); v && v->is(Kind::Text))
                        cs.target_module = std::string(v->text_view());
                    if (const Value* v = c.find("target_instance"); v && v->is(Kind::Text))
                        cs.target_instance = std::string(v->text_view());
                    if (const Value* v = c.find("require_display"); v && v->is(Kind::Bool))
                        cs.require_display = v->as_bool();
                    e.host_channels.push_back(std::move(cs));
                }
            }
            out.entries.push_back(std::move(e));
        }
    }
    return out;
}

std::optional<RevokeAutoGrantsResult> DaemonCtlClient::revokeAutoGrants(
    std::optional<std::string_view> instance,
    std::optional<std::string_view> package,
    std::string* errorOut,
    int timeoutMs) const {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("op"), Value::text("revoke-auto-grants")});
    if (instance && !instance->empty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(*instance)});
    }
    if (package && !package->empty()) {
        entries.push_back(Entry{Value::text("package"), Value::text(*package)});
    }
    const CtlReply rep = roundTrip(Value::map(std::move(entries)), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = rep.error_message;
        return std::nullopt;
    }
    RevokeAutoGrantsResult res;
    if (!rep.result_cbor.empty()) {
        auto dec = logos::sdk::cbor::decode(rep.result_cbor);
        if (dec && dec->is(Kind::Map)) {
            if (const Value* c = dec->find("revoked_grants"); c && c->is(Kind::Uint)) {
                res.revoked_grants = static_cast<std::uint32_t>(c->arg());
            }
            if (const Value* insts = dec->find("instances"); insts && insts->is(Kind::Array)) {
                for (const Value& item : insts->items()) {
                    if (item.is(Kind::Text)) res.instances.emplace_back(item.text_view());
                }
            }
        }
    }
    return res;
}

std::optional<HostStatsResult> DaemonCtlClient::hostStats(std::string* errorOut,
                                                          int timeoutMs) const {
    const CtlReply rep =
        roundTrip(Value::map({Entry{Value::text("op"), Value::text("host-stats")}}), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = rep.error_message;
        return std::nullopt;
    }
    auto dec = logos::sdk::cbor::decode(rep.result_cbor);
    if (!dec || !dec->is(Kind::Map)) {
        if (errorOut) *errorOut = "invalid host-stats payload";
        return std::nullopt;
    }
    HostStatsResult out;
    if (const Value* p = dec->find("daemon_pid"); p && p->is(Kind::Uint)) {
        out.daemon_pid = static_cast<std::uint32_t>(p->arg());
    }
    if (const Value* hs = dec->find("hosts"); hs && hs->is(Kind::Array)) {
        for (const Value& h : hs->items()) {
            if (!h.is(Kind::Map)) continue;
            HostStatEntry e;
            if (const Value* v = h.find("pid"); v && v->is(Kind::Uint))
                e.pid = static_cast<std::uint32_t>(v->arg());
            if (const Value* v = h.find("instance"); v && v->is(Kind::Text))
                e.instance = std::string(v->text_view());
            if (const Value* v = h.find("module"); v && v->is(Kind::Text))
                e.module = std::string(v->text_view());
            if (const Value* v = h.find("rss_bytes"); v && v->is(Kind::Uint))
                e.rss_bytes = v->arg();
            if (const Value* v = h.find("cpu_time_ms"); v && v->is(Kind::Uint))
                e.cpu_time_ms = v->arg();
            out.hosts.push_back(std::move(e));
        }
    }
    return out;
}

std::optional<ReloadTrustResult> DaemonCtlClient::reloadPackageTrust(
    std::span<const std::uint8_t> trustCbor,
    std::string* errorOut,
    int timeoutMs) const {
    const CtlReply rep = roundTrip(Value::map({
                                       Entry{Value::text("op"), Value::text("reload-package-trust")},
                                       Entry{Value::text("trust_cbor"), Value::bytes(trustCbor)},
                                   }),
                                   timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = rep.error_message;
        return std::nullopt;
    }
    ReloadTrustResult res;
    if (!rep.result_cbor.empty()) {
        auto dec = logos::sdk::cbor::decode(rep.result_cbor);
        if (dec && dec->is(Kind::Map)) {
            if (const Value* v = dec->find("previous_revision"); v && v->is(Kind::Uint))
                res.previous_revision = v->arg();
            if (const Value* v = dec->find("revision"); v && v->is(Kind::Uint))
                res.revision = v->arg();
            if (const Value* v = dec->find("anchors"); v && v->is(Kind::Uint))
                res.anchors = static_cast<std::uint32_t>(v->arg());
        }
    }
    return res;
}

CtlReply DaemonCtlClient::reloadPackageCatalog(std::string_view storage,
                                               std::span<const std::uint8_t> object,
                                               std::span<const std::uint8_t> digest32,
                                               int timeoutMs) const {
    return roundTrip(Value::map({
                         Entry{Value::text("op"), Value::text("reload-package-catalog")},
                         Entry{Value::text("storage"), Value::text(storage)},
                         Entry{Value::text("object"), Value::bytes(object)},
                         Entry{Value::text("digest"), Value::bytes(digest32)},
                     }),
                     timeoutMs);
}

CtlReply DaemonCtlClient::shutdownRuntime(int timeoutMs) const {
    return rcCall("shutdown_runtime", encodeEmptyMap(), std::nullopt, timeoutMs);
}

std::optional<GrantProviderAccessResult> DaemonCtlClient::grantProviderAccess(
    const GrantProviderAccessRequest& req,
    std::string* errorOut,
    int timeoutMs) const {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("op"), Value::text("grant-provider-access")});
    entries.push_back(Entry{Value::text("consumer"), Value::text(req.consumer)});
    entries.push_back(Entry{Value::text("provider"), Value::text(req.provider)});
    if (!req.actions.empty()) {
        std::vector<Value> acts;
        acts.reserve(req.actions.size());
        for (const std::string& a : req.actions) {
            acts.push_back(Value::text(a));
        }
        entries.push_back(Entry{Value::text("actions"), Value::array(std::move(acts))});
    }
    if (req.describe_provider.has_value()) {
        entries.push_back(Entry{Value::text("describe_provider"), Value::boolean(*req.describe_provider)});
    }
    if (!req.contracts.empty()) {
        std::vector<Value> cs;
        cs.reserve(req.contracts.size());
        for (const auto& c : req.contracts) {
            cs.push_back(Value::bytes(std::span<const std::uint8_t>(c.data(), c.size())));
        }
        entries.push_back(Entry{Value::text("contracts"), Value::array(std::move(cs))});
    }
    const CtlReply rep = roundTrip(Value::map(std::move(entries)), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = rep.error_message;
        return std::nullopt;
    }
    GrantProviderAccessResult res;
    if (!rep.result_cbor.empty()) {
        auto dec = logos::sdk::cbor::decode(rep.result_cbor);
        if (dec && dec->is(Kind::Map)) {
            if (const Value* arr = dec->find("grants"); arr && arr->is(Kind::Array)) {
                for (const Value& g : arr->items()) {
                    if (g.is(Kind::Text)) res.grants.emplace_back(g.text_view());
                }
            }
        }
    }
    return res;
}

logos::sdk::cbor::Value DaemonCtlClient::buildAdmitGroupMemberCommand(const AdmitGroupMemberRequest& req) {
    std::vector<Entry> entries;
    if (req.expected_manifest_root.has_value()) {
        const auto& r = *req.expected_manifest_root;
        entries.push_back(Entry{Value::text("expected_manifest_root"),
                                Value::bytes(std::span<const std::uint8_t>(r.data(), r.size()))});
    }
    entries.push_back(Entry{Value::text("group"), Value::text(req.group)});
    if (req.instance && !req.instance->empty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(*req.instance)});
    }
    entries.push_back(Entry{Value::text("module"), Value::text(req.module)});
    entries.push_back(Entry{Value::text("op"), Value::text("admit-group-member")});
    entries.push_back(Entry{Value::text("signer"),
                            Value::bytes(std::span<const std::uint8_t>(req.signer.data(), req.signer.size()))});
    return Value::map(std::move(entries));
}

logos::sdk::cbor::Value DaemonCtlClient::buildRemoveGroupMemberCommand(const RemoveGroupMemberRequest& req) {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("group"), Value::text(req.group)});
    entries.push_back(Entry{Value::text("module"), Value::text(req.module)});
    entries.push_back(Entry{Value::text("op"), Value::text("remove-group-member")});
    if (req.signer.has_value()) {
        const auto& s = *req.signer;
        entries.push_back(Entry{Value::text("signer"),
                                Value::bytes(std::span<const std::uint8_t>(s.data(), s.size()))});
    }
    if (req.stop_removed.has_value()) {
        entries.push_back(Entry{Value::text("stop_removed"), Value::boolean(*req.stop_removed)});
    }
    return Value::map(std::move(entries));
}

logos::sdk::cbor::Value DaemonCtlClient::buildStopGroupCommand(const StopGroupRequest& req) {
    std::vector<Entry> entries;
    if (req.deadline_ms.has_value()) {
        entries.push_back(Entry{Value::text("deadline_ms"), Value::uint(*req.deadline_ms)});
    }
    if (req.force.has_value()) {
        entries.push_back(Entry{Value::text("force"), Value::boolean(*req.force)});
    }
    entries.push_back(Entry{Value::text("group"), Value::text(req.group)});
    entries.push_back(Entry{Value::text("op"), Value::text("stop-group")});
    if (req.start_again) entries.push_back(Entry{Value::text("start_again"), Value::boolean(true)});
    return Value::map(std::move(entries));
}

logos::sdk::cbor::Value DaemonCtlClient::buildHostGroupsCommand(std::optional<std::string_view> group) {
    std::vector<Entry> entries;
    if (group && !group->empty()) {
        entries.push_back(Entry{Value::text("group"), Value::text(*group)});
    }
    entries.push_back(Entry{Value::text("op"), Value::text("host-groups")});
    return Value::map(std::move(entries));
}

logos::sdk::cbor::Value DaemonCtlClient::buildClearGroupQuarantineCommand(
    std::string_view group, std::optional<std::string_view> instance) {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("group"), Value::text(group)});
    if (instance && !instance->empty()) {
        entries.push_back(Entry{Value::text("instance"), Value::text(*instance)});
    }
    entries.push_back(Entry{Value::text("op"), Value::text("clear-group-quarantine")});
    return Value::map(std::move(entries));
}

std::optional<AdmitGroupMemberResult> DaemonCtlClient::decodeAdmitGroupMemberResult(
    std::span<const std::uint8_t> cborBytes) {
    auto dec = logos::sdk::cbor::decode(cborBytes);
    if (!dec || !dec->is(Kind::Map)) return std::nullopt;
    AdmitGroupMemberResult out;
    if (const Value* v = dec->find("group"); v && v->is(Kind::Text))
        out.group = std::string(v->text_view());
    if (const Value* v = dec->find("module"); v && v->is(Kind::Text))
        out.module = std::string(v->text_view());
    if (const Value* v = dec->find("signer"); v && v->is(Kind::Bytes) && v->data().size() == 48)
        std::memcpy(out.signer.data(), v->data().data(), 48);
    if (const Value* v = dec->find("already_admitted"); v && v->is(Kind::Bool))
        out.already_admitted = v->as_bool();
    if (const Value* v = dec->find("store_revision"); v && v->is(Kind::Uint))
        out.store_revision = v->arg();
    if (const Value* v = dec->find("runtime_group_revision"); v && v->is(Kind::Uint))
        out.runtime_group_revision = v->arg();
    if (const Value* v = dec->find("restart_required"); v && v->is(Kind::Bool))
        out.restart_required = v->as_bool();
    return out;
}

std::optional<RemoveGroupMemberResult> DaemonCtlClient::decodeRemoveGroupMemberResult(
    std::span<const std::uint8_t> cborBytes) {
    auto dec = logos::sdk::cbor::decode(cborBytes);
    if (!dec || !dec->is(Kind::Map)) return std::nullopt;
    RemoveGroupMemberResult out;
    if (const Value* v = dec->find("group"); v && v->is(Kind::Text))
        out.group = std::string(v->text_view());
    if (const Value* v = dec->find("module"); v && v->is(Kind::Text))
        out.module = std::string(v->text_view());
    if (const Value* v = dec->find("removed"); v && v->is(Kind::Bool))
        out.removed = v->as_bool();
    if (const Value* v = dec->find("store_revision"); v && v->is(Kind::Uint))
        out.store_revision = v->arg();
    if (const Value* v = dec->find("runtime_group_revision"); v && v->is(Kind::Uint))
        out.runtime_group_revision = v->arg();
    if (const Value* arr = dec->find("stopped_instances"); arr && arr->is(Kind::Array)) {
        for (const Value& item : arr->items()) {
            if (item.is(Kind::Text)) out.stopped_instances.emplace_back(item.text_view());
        }
    }
    return out;
}

std::optional<StopGroupResult> DaemonCtlClient::decodeStopGroupResult(
    std::span<const std::uint8_t> cborBytes) {
    auto dec = logos::sdk::cbor::decode(cborBytes);
    if (!dec || !dec->is(Kind::Map)) return std::nullopt;
    StopGroupResult out;
    if (const Value* v = dec->find("group"); v && v->is(Kind::Text))
        out.group = std::string(v->text_view());
    if (const Value* arr = dec->find("stopped"); arr && arr->is(Kind::Array)) {
        for (const Value& item : arr->items()) {
            if (item.is(Kind::Text)) out.stopped.emplace_back(item.text_view());
        }
    }
    if (const Value* v = dec->find("forced"); v && v->is(Kind::Bool))
        out.forced = v->as_bool();
    if (const Value* v = dec->find("host_ended"); v && v->is(Kind::Bool))
        out.host_ended = v->as_bool();
    if (const Value* v = dec->find("started_again"); v && v->is(Kind::Bool))
        out.started_again = v->as_bool();
    if (const Value* v = dec->find("not_ready"); v && v->is(Kind::Text))
        out.not_ready = std::string(v->text_view());
    return out;
}

std::optional<HostGroupsResult> DaemonCtlClient::decodeHostGroupsResult(
    std::span<const std::uint8_t> cborBytes) {
    auto dec = logos::sdk::cbor::decode(cborBytes);
    if (!dec || !dec->is(Kind::Map)) return std::nullopt;
    HostGroupsResult out;
    if (const Value* v = dec->find("store_revision"); v && v->is(Kind::Uint))
        out.store_revision = v->arg();
    if (const Value* arr = dec->find("groups"); arr && arr->is(Kind::Array)) {
        for (const Value& g : arr->items()) {
            if (!g.is(Kind::Map)) continue;
            HostGroupInfo info;
            if (const Value* v = g.find("name"); v && v->is(Kind::Text))
                info.name = std::string(v->text_view());
            if (const Value* v = g.find("program"); v && v->is(Kind::Text))
                info.program = std::string(v->text_view());
            if (const Value* v = g.find("bootstrap_member"); v && v->is(Kind::Text))
                info.bootstrap_member = std::string(v->text_view());
            if (const Value* v = g.find("allow_solo_fallback"); v && v->is(Kind::Bool))
                info.allow_solo_fallback = v->as_bool();
            if (const Value* v = g.find("allow_runtime_admission"); v && v->is(Kind::Bool))
                info.allow_runtime_admission = v->as_bool();
            if (const Value* v = g.find("recovery_mode"); v && v->is(Kind::Text))
                info.recovery_mode = std::string(v->text_view());
            if (const Value* v = g.find("definition_revision"); v && v->is(Kind::Uint))
                info.definition_revision = v->arg();
            if (const Value* v = g.find("host_alive"); v && v->is(Kind::Bool))
                info.host_alive = v->as_bool();
            if (const Value* v = g.find("host_generation"); v && v->is(Kind::Uint))
                info.host_generation = v->arg();
            if (const Value* v = g.find("host_pid"); v && v->is(Kind::Uint))
                info.host_pid = static_cast<std::uint32_t>(v->arg());
            if (const Value* v = g.find("exhausted"); v && v->is(Kind::Bool))
                info.exhausted = v->as_bool();
            if (const Value* v = g.find("offline_members"); v && v->is(Kind::Uint))
                info.offline_members = static_cast<std::uint32_t>(v->arg());
            if (const Value* rArr = g.find("runtime_admissions"); rArr && rArr->is(Kind::Array)) {
                for (const Value& a : rArr->items()) {
                    if (!a.is(Kind::Map)) continue;
                    HostGroupAdmissionInfo ai;
                    if (const Value* v = a.find("module"); v && v->is(Kind::Text))
                        ai.module = std::string(v->text_view());
                    if (const Value* v = a.find("signer"); v && v->is(Kind::Bytes) && v->data().size() == 48)
                        std::memcpy(ai.signer.data(), v->data().data(), 48);
                    if (const Value* v = a.find("package"); v && v->is(Kind::Text))
                        ai.package = std::string(v->text_view());
                    if (const Value* v = a.find("version"); v && v->is(Kind::Text))
                        ai.version = std::string(v->text_view());
                    info.runtime_admissions.push_back(std::move(ai));
                }
            }
            if (const Value* lArr = g.find("live_members"); lArr && lArr->is(Kind::Array)) {
                for (const Value& lm : lArr->items()) {
                    if (!lm.is(Kind::Map)) continue;
                    HostGroupLiveMember m;
                    if (const Value* v = lm.find("instance"); v && v->is(Kind::Text))
                        m.instance = std::string(v->text_view());
                    if (const Value* v = lm.find("module"); v && v->is(Kind::Text))
                        m.module = std::string(v->text_view());
                    if (const Value* v = lm.find("state"); v && v->is(Kind::Text))
                        m.state = std::string(v->text_view());
                    if (const Value* v = lm.find("realization_live"); v && v->is(Kind::Bool))
                        m.realization_live = v->as_bool();
                    if (const Value* v = lm.find("pending_force"); v && v->is(Kind::Bool))
                        m.pending_force = v->as_bool();
                    info.live_members.push_back(std::move(m));
                }
            }
            if (const Value* qArr = g.find("quarantined"); qArr && qArr->is(Kind::Array)) {
                for (const Value& qi : qArr->items()) {
                    if (!qi.is(Kind::Map)) continue;
                    HostGroupQuarantineInfo q;
                    if (const Value* v = qi.find("instance"); v && v->is(Kind::Text))
                        q.instance = std::string(v->text_view());
                    if (const Value* v = qi.find("module"); v && v->is(Kind::Text))
                        q.module = std::string(v->text_view());
                    if (const Value* v = qi.find("crashes_attributed"); v && v->is(Kind::Uint))
                        q.crashes_attributed = static_cast<std::uint32_t>(v->arg());
                    if (const Value* v = qi.find("quarantined_at_ms"); v && v->is(Kind::Uint))
                        q.quarantined_at_ms = v->arg();
                    if (const Value* v = qi.find("reason"); v && v->is(Kind::Text))
                        q.reason = std::string(v->text_view());
                    info.quarantined.push_back(std::move(q));
                }
            }
            out.groups.push_back(std::move(info));
        }
    }
    return out;
}

std::optional<ClearGroupQuarantineResult> DaemonCtlClient::decodeClearGroupQuarantineResult(
    std::span<const std::uint8_t> cborBytes) {
    auto dec = logos::sdk::cbor::decode(cborBytes);
    if (!dec || !dec->is(Kind::Map)) return std::nullopt;
    ClearGroupQuarantineResult out;
    if (const Value* v = dec->find("group"); v && v->is(Kind::Text))
        out.group = std::string(v->text_view());
    if (const Value* v = dec->find("cleared"); v && v->is(Kind::Uint))
        out.cleared = static_cast<std::uint32_t>(v->arg());
    if (const Value* v = dec->find("exhausted_reset"); v && v->is(Kind::Bool))
        out.exhausted_reset = v->as_bool();
    return out;
}

std::optional<AdmitGroupMemberResult> DaemonCtlClient::admitGroupMember(
    const AdmitGroupMemberRequest& req,
    std::string* errorOut,
    int timeoutMs) const {
    const CtlReply rep = roundTrip(buildAdmitGroupMemberCommand(req), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    auto res = decodeAdmitGroupMemberResult(rep.result_cbor);
    if (!res) {
        if (errorOut) *errorOut = "invalid admit-group-member payload";
        return std::nullopt;
    }
    return res;
}

std::optional<RemoveGroupMemberResult> DaemonCtlClient::removeGroupMember(
    const RemoveGroupMemberRequest& req,
    std::string* errorOut,
    int timeoutMs) const {
    const CtlReply rep = roundTrip(buildRemoveGroupMemberCommand(req), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    auto res = decodeRemoveGroupMemberResult(rep.result_cbor);
    if (!res) {
        if (errorOut) *errorOut = "invalid remove-group-member payload";
        return std::nullopt;
    }
    return res;
}

std::optional<StopGroupResult> DaemonCtlClient::stopGroup(
    const StopGroupRequest& req,
    std::string* errorOut,
    int timeoutMs,
    bool* noAnswer) const {
    const CtlReply rep = roundTrip(buildStopGroupCommand(req), timeoutMs);
    if (noAnswer) *noAnswer = rep.no_answer;
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    auto res = decodeStopGroupResult(rep.result_cbor);
    if (!res) {
        if (errorOut) *errorOut = "invalid stop-group payload";
        return std::nullopt;
    }
    return res;
}

std::optional<HostGroupsResult> DaemonCtlClient::hostGroups(
    std::optional<std::string_view> group,
    std::string* errorOut,
    int timeoutMs) const {
    const CtlReply rep = roundTrip(buildHostGroupsCommand(group), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    auto res = decodeHostGroupsResult(rep.result_cbor);
    if (!res) {
        if (errorOut) *errorOut = "invalid host-groups payload";
        return std::nullopt;
    }
    return res;
}

std::optional<ClearGroupQuarantineResult> DaemonCtlClient::clearGroupQuarantine(
    std::string_view group,
    std::optional<std::string_view> instance,
    std::string* errorOut,
    int timeoutMs) const {
    const CtlReply rep = roundTrip(buildClearGroupQuarantineCommand(group, instance), timeoutMs);
    if (!rep.ok) {
        if (errorOut) *errorOut = !rep.error_message.empty() ? rep.error_message : rep.error_reason;
        return std::nullopt;
    }
    auto res = decodeClearGroupQuarantineResult(rep.result_cbor);
    if (!res) {
        if (errorOut) *errorOut = "invalid clear-group-quarantine payload";
        return std::nullopt;
    }
    return res;
}

}  // namespace logos::lcn

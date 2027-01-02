#include "LcnCallClient.h"

#include "DaemonCtlClient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QThread>

#include <algorithm>
#include <chrono>
#include <cstring>

#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#define LCN_CALL_HAS_WIN32 1
#elif defined(__unix__) || defined(__APPLE__)
#include <cerrno>
#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/uio.h>
#include <unistd.h>
#define LCN_CALL_HAS_POSIX 1
#endif

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;
using Clock = std::chrono::steady_clock;

QString textOf(const Value& m, std::string_view key) {
    const Value* v = m.find(key);
    if (!v || !v->is(Kind::Text)) return {};
    const auto t = v->text_view();
    return QString::fromUtf8(t.data(), static_cast<qsizetype>(t.size()));
}

Value text(const QString& s) { return Value::text(s.toStdString()); }

QJsonValue variantToCliJson(const QVariant& v) {
    switch (v.typeId()) {
    case QMetaType::QByteArray:
        return QString::fromLatin1(v.toByteArray().toHex());
    case QMetaType::QVariantMap:
        return variantMapToCliJson(v.toMap());
    case QMetaType::QVariantList: {
        QJsonArray a;
        for (const QVariant& x : v.toList()) a.append(variantToCliJson(x));
        return a;
    }
    case QMetaType::QStringList: {
        QJsonArray a;
        for (const QString& x : v.toStringList()) a.append(x);
        return a;
    }
    case QMetaType::Bool:
        return v.toBool();
    case QMetaType::Int:
    case QMetaType::LongLong:
    case QMetaType::Short:
    case QMetaType::Long:
        return QJsonValue(v.toLongLong());
    case QMetaType::UInt:
    case QMetaType::ULongLong:
    case QMetaType::UShort:
    case QMetaType::ULong:
        return QJsonValue(static_cast<qint64>(v.toULongLong()));
    case QMetaType::Double:
    case QMetaType::Float: {
        // lcn_call refuses floats; a whole number QML wrote as a double is an integer.
        const double d = v.toDouble();
        if (d == static_cast<double>(static_cast<qint64>(d))) return QJsonValue(static_cast<qint64>(d));
        return QJsonValue(d);
    }
    default:
        break;
    }
    if (!v.isValid() || v.isNull()) return QJsonValue(QJsonValue::Null);
    return QJsonValue::fromVariant(v);
}

#ifdef LCN_CALL_HAS_WIN32

constexpr std::uint8_t kWinTagStdout = 0x01u;
constexpr std::uint8_t kWinTagStderr = 0x02u;
constexpr std::uint8_t kWinTagReply = 0x03u;
constexpr std::uint8_t kWinTagOutClosed = 0x08u;
constexpr std::uint8_t kWinTagOutAck = 0x09u;

int remainingMsWin(Clock::time_point deadline) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return left <= 0 ? 0 : static_cast<int>(std::min<long long>(left, 1 << 30));
}

bool waitSockWin(SOCKET s, short events, Clock::time_point deadline, QString* err) {
    while (true) {
        WSAPOLLFD pfd{};
        pfd.fd = s;
        pfd.events = events;
        const int rem = remainingMsWin(deadline);
        if (rem <= 0) {
            if (err) *err = QStringLiteral("lcn_call socket timed out");
            return false;
        }
        const int r = ::WSAPoll(&pfd, 1, rem);
        if (r > 0) return true;
        if (r == 0) {
            if (err) *err = QStringLiteral("lcn_call socket timed out");
            return false;
        }
        const int werr = ::WSAGetLastError();
        if (werr != WSAEINTR) {
            if (err) *err = QStringLiteral("WSAPoll failed: %1").arg(werr);
            return false;
        }
    }
}

bool sendAllWin(SOCKET s, const std::uint8_t* data, std::size_t len, Clock::time_point deadline, QString* err) {
    std::size_t sent = 0;
    while (sent < len) {
        const int chunk = static_cast<int>(std::min<std::size_t>(len - sent, 1u << 20));
        const int n = ::send(s, reinterpret_cast<const char*>(data + sent), chunk, 0);
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        const int werr = ::WSAGetLastError();
        if (n == SOCKET_ERROR && (werr == WSAEWOULDBLOCK || werr == WSAEINTR)) {
            if (!waitSockWin(s, POLLWRNORM, deadline, err)) return false;
            continue;
        }
        if (err) *err = QStringLiteral("send to lcn_call failed: WSA %1").arg(werr);
        return false;
    }
    return true;
}

bool recvExactWin(SOCKET s, std::uint8_t* dst, std::size_t len, Clock::time_point deadline, QString* err) {
    std::size_t got = 0;
    while (got < len) {
        const int chunk = static_cast<int>(std::min<std::size_t>(len - got, 1u << 20));
        const int n = ::recv(s, reinterpret_cast<char*>(dst + got), chunk, 0);
        if (n > 0) {
            got += static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0) {
            if (err) *err = QStringLiteral("lcn_call closed the connection before it finished");
            return false;
        }
        const int werr = ::WSAGetLastError();
        if (werr == WSAEWOULDBLOCK || werr == WSAEINTR) {
            if (!waitSockWin(s, POLLRDNORM, deadline, err)) return false;
            continue;
        }
        if (err) *err = QStringLiteral("recv from lcn_call failed: WSA %1").arg(werr);
        return false;
    }
    return true;
}

bool sendControlTagWin(SOCKET s, std::uint8_t tag, Clock::time_point deadline) {
    const std::uint8_t hdr[5] = {tag, 0, 0, 0, 0};
    return sendAllWin(s, hdr, sizeof(hdr), deadline, nullptr);
}

#endif  // LCN_CALL_HAS_WIN32

#ifdef LCN_CALL_HAS_POSIX

void closeFd(int& fd) {
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

bool makePipe(int fds[2], QString* err) {
    if (::pipe(fds) != 0) {
        if (err) *err = QStringLiteral("pipe: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    for (int i = 0; i < 2; ++i) ::fcntl(fds[i], F_SETFD, FD_CLOEXEC);
    const int fl = ::fcntl(fds[0], F_GETFL, 0);
    if (fl >= 0) ::fcntl(fds[0], F_SETFL, fl | O_NONBLOCK);
    return true;
}

int remainingMs(Clock::time_point deadline) {
    const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
    return left <= 0 ? 0 : static_cast<int>(std::min<long long>(left, 1 << 30));
}

int sendFlags() {
#ifdef MSG_NOSIGNAL
    return MSG_NOSIGNAL;
#else
    return 0;
#endif
}

// Sends `frame`, with `passFds` as SCM_RIGHTS on its first byte.
bool sendFrameWithFds(int fd, const std::vector<std::uint8_t>& frame, const std::vector<int>& passFds,
                      Clock::time_point deadline, QString* err) {
    std::size_t sent = 0;
    while (sent < frame.size()) {
        ssize_t n = 0;
        if (sent == 0 && !passFds.empty()) {
            struct iovec iov {};
            iov.iov_base = const_cast<std::uint8_t*>(frame.data());
            iov.iov_len = frame.size();
            std::vector<char> control(CMSG_SPACE(sizeof(int) * passFds.size()), 0);
            struct msghdr msg {};
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            msg.msg_control = control.data();
            msg.msg_controllen = static_cast<socklen_t>(control.size());
            struct cmsghdr* cm = CMSG_FIRSTHDR(&msg);
            cm->cmsg_level = SOL_SOCKET;
            cm->cmsg_type = SCM_RIGHTS;
            cm->cmsg_len = CMSG_LEN(sizeof(int) * passFds.size());
            std::memcpy(CMSG_DATA(cm), passFds.data(), sizeof(int) * passFds.size());
            n = ::sendmsg(fd, &msg, sendFlags());
        } else {
            n = ::send(fd, frame.data() + sent, frame.size() - sent, sendFlags());
        }
        if (n > 0) {
            sent += static_cast<std::size_t>(n);
            continue;
        }
        if (n < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)) {
            struct pollfd p {fd, POLLOUT, 0};
            const int left = remainingMs(deadline);
            if (left == 0 || ::poll(&p, 1, left) <= 0) {
                if (err) *err = QStringLiteral("timed out sending the command to lcn_call");
                return false;
            }
            continue;
        }
        if (err) *err = QStringLiteral("send to lcn_call: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
        return false;
    }
    return true;
}

// Reads what `fd` has; false at EOF or error.
bool drain(int fd, QByteArray& into, qsizetype cap, bool* overflow) {
    char buf[16384];
    while (true) {
        const ssize_t n = ::read(fd, buf, sizeof(buf));
        if (n > 0) {
            const qsizetype room = cap - into.size();
            if (room > 0) into.append(buf, static_cast<qsizetype>(std::min<qsizetype>(room, n)));
            if (n > room && overflow) *overflow = true;
            continue;
        }
        if (n == 0) return false;
        if (errno == EINTR) continue;
        if (errno == EAGAIN || errno == EWOULDBLOCK) return true;
        return false;
    }
}

#endif  // LCN_CALL_HAS_POSIX

}  // namespace

QString LcnCallResult::failureText() const {
    const QString code = envelope.value(QStringLiteral("code")).toString();
    const QString message = envelope.value(QStringLiteral("message")).toString();
    if (!message.isEmpty()) return code.isEmpty() ? message : code + QStringLiteral(": ") + message;
    if (!code.isEmpty()) return code;
    const QString err = QString::fromUtf8(stderrBytes).trimmed();
    if (!err.isEmpty()) return err;
    if (!error.isEmpty()) return error;
    if (exit > 0) return QStringLiteral("lcn_call exited %1").arg(exit);
    return QStringLiteral("lcn_call gave no answer");
}

std::vector<std::uint8_t> encodeCliMessage(const Value& command, std::uint32_t deadlineMs, std::size_t fileCount) {
    std::vector<Value> fds;
    fds.push_back(Value::text("stdout"));
    fds.push_back(Value::text("stderr"));
    for (std::size_t i = 0; i < fileCount; ++i) fds.push_back(Value::text("file"));
    std::vector<Entry> e;
    e.push_back(Entry{Value::text("command"), command});
    if (deadlineMs > 0) e.push_back(Entry{Value::text("deadline_ms"), Value::uint(deadlineMs)});
    e.push_back(Entry{Value::text("fds"), Value::array(std::move(fds))});
    e.push_back(Entry{Value::text("output"), Value::text("json")});
    e.push_back(Entry{Value::text("protocol"), Value::text(kCliProtocol)});
    return logos::sdk::cbor::encode(Value::map(std::move(e)));
}

std::optional<CliReply> decodeCliReply(std::span<const std::uint8_t> body, QString* errorOut) {
    auto dec = logos::sdk::cbor::decode(body);
    if (!dec || !dec->is(Kind::Map)) {
        if (errorOut) *errorOut = QStringLiteral("lcn_call's reply is not a deterministic CBOR map");
        return std::nullopt;
    }
    if (textOf(*dec, "protocol") != QLatin1String(kCliProtocol)) {
        if (errorOut) *errorOut = QStringLiteral("lcn_call's reply names another protocol");
        return std::nullopt;
    }
    const Value* outcome = dec->find("outcome");
    if (!outcome || !outcome->is(Kind::Map)) {
        if (errorOut) *errorOut = QStringLiteral("lcn_call's reply has no outcome");
        return std::nullopt;
    }
    CliReply r;
    r.status = textOf(*outcome, "status");
    if (r.status == QLatin1String("done")) {
        const Value* x = outcome->find("exit");
        if (!x || !x->is(Kind::Uint) || x->arg() > 255) {
            if (errorOut) *errorOut = QStringLiteral("lcn_call's done has no exit status");
            return std::nullopt;
        }
        r.exit = static_cast<int>(x->arg());
    } else if (r.status == QLatin1String("refused")) {
        r.reason = textOf(*outcome, "reason");
        r.message = textOf(*outcome, "message");
    } else if (r.status != QLatin1String("accepted")) {
        if (errorOut) *errorOut = QStringLiteral("lcn_call's reply has an unknown status");
        return std::nullopt;
    }
    return r;
}

std::optional<QJsonObject> parseCliEnvelope(const QByteArray& stdoutBytes) {
    QJsonParseError pe{};
    const QJsonDocument whole = QJsonDocument::fromJson(stdoutBytes, &pe);
    if (pe.error == QJsonParseError::NoError && whole.isObject()) return whole.object();
    const QList<QByteArray> lines = stdoutBytes.split('\n');
    for (auto it = lines.crbegin(); it != lines.crend(); ++it) {
        const QByteArray line = it->trimmed();
        if (line.isEmpty()) continue;
        const QJsonDocument d = QJsonDocument::fromJson(line, &pe);
        if (pe.error == QJsonParseError::NoError && d.isObject() && d.object().contains(QStringLiteral("status")))
            return d.object();
    }
    return std::nullopt;
}

Value cliProvider(const QString& module, const QString& instance) {
    std::vector<Entry> e;
    if (!instance.isEmpty() && instance != module) e.push_back(Entry{Value::text("instance"), text(instance)});
    e.push_back(Entry{Value::text("module"), text(module)});
    return Value::map(std::move(e));
}

Value cliDescribeCommand(const QString& module, const QString& instance) {
    return Value::map({
        Entry{Value::text("op"), Value::text("describe")},
        Entry{Value::text("provider"), cliProvider(module, instance)},
    });
}

Value cliCallCommand(const QString& module, const QString& instance, const QString& method,
                     const QJsonObject& request) {
    std::vector<Entry> e;
    e.push_back(Entry{Value::text("method"), text(method)});
    e.push_back(Entry{Value::text("op"), Value::text("call")});
    e.push_back(Entry{Value::text("provider"), cliProvider(module, instance)});
    if (!request.isEmpty()) {
        const QByteArray json = QJsonDocument(request).toJson(QJsonDocument::Compact);
        e.push_back(Entry{Value::text("json"), Value::text(json.toStdString())});
    }
    return Value::map(std::move(e));
}

Value cliGrantRevokeCommand(const QString& grantId) {
    return Value::map({
        Entry{Value::text("action"), Value::text("revoke")},
        Entry{Value::text("grant_id"), text(grantId)},
        Entry{Value::text("op"), Value::text("grant")},
    });
}

Value cliGrantIssueCommand(
    const QString& targetInstance,
    const std::array<std::uint8_t, 32>& contractRoot,
    const QStringList& actions,
    const QStringList& providers,
    const std::vector<std::array<std::uint8_t, 32>>& methodRoots) {
    std::vector<Entry> e;
    e.push_back(Entry{Value::text("action"), Value::text("issue")});
    std::vector<Value> actVals;
    actVals.reserve(static_cast<std::size_t>(actions.size()));
    for (const QString& a : actions) actVals.push_back(text(a));
    e.push_back(Entry{Value::text("actions"), Value::array(std::move(actVals))});
    e.push_back(Entry{Value::text("contract"),
                      Value::bytes(std::span<const std::uint8_t>(contractRoot.data(), contractRoot.size()))});
    if (!methodRoots.empty()) {
        std::vector<Value> mVals;
        mVals.reserve(methodRoots.size());
        for (const auto& r : methodRoots) {
            mVals.push_back(Value::bytes(std::span<const std::uint8_t>(r.data(), r.size())));
        }
        e.push_back(Entry{Value::text("methods"), Value::array(std::move(mVals))});
    }
    e.push_back(Entry{Value::text("op"), Value::text("grant")});
    if (!providers.empty()) {
        std::vector<Value> pVals;
        pVals.reserve(static_cast<std::size_t>(providers.size()));
        for (const QString& p : providers) pVals.push_back(text(p));
        e.push_back(Entry{Value::text("providers"), Value::array(std::move(pVals))});
    }
    e.push_back(Entry{Value::text("target_instance"), text(targetInstance)});
    return Value::map(std::move(e));
}

Value cliPackageCommand(const QString& action, const QString& package, const QString& version) {
    std::vector<Entry> e;
    e.push_back(Entry{Value::text("action"), text(action)});
    e.push_back(Entry{Value::text("op"), Value::text("package")});
    if (!package.isEmpty()) e.push_back(Entry{Value::text("package"), text(package)});
    if (!version.isEmpty()) e.push_back(Entry{Value::text("version"), text(version)});
    return Value::map(std::move(e));
}

QJsonObject variantMapToCliJson(const QVariantMap& map) {
    QJsonObject o;
    for (auto it = map.cbegin(); it != map.cend(); ++it) {
        if (!it.value().isValid()) continue;  // absent optional field
        o.insert(it.key(), variantToCliJson(it.value()));
    }
    return o;
}

LcnCallResult LcnCallClient::run(const Value& command, int timeoutMs) const {
    const auto isBusy = [](const LcnCallResult& r) { return r.refusedReason == QLatin1String("busy"); };
    LcnCallResult r = askWhenFree(timeoutMs, [&](int leftMs) { return runWhenItIsUp(command, leftMs); }, isBusy);
    if (isBusy(r)) r.error = QString::fromLatin1(kStillBusy);
    return r;
}

LcnCallResult LcnCallClient::runWhenItIsUp(const Value& command, int timeoutMs) const {
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1));
    bool connectFailed = false;
    LcnCallResult r = runOnce(command, timeoutMs, &connectFailed);
    if (!connectFailed || !m_activator) return r;

    QString activationError;
    const int left = static_cast<int>(
        std::max<long long>(0, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count()));
    if (!m_activator(left, &activationError)) {
        r.error = activationError.isEmpty() ? QStringLiteral("lcn_call could not be started") : activationError;
        return r;
    }
    int backoffMs = 20;
    while (true) {
        const auto now = Clock::now();
        if (now >= deadline) break;
        const int rem = static_cast<int>(std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count());
        r = runOnce(command, rem, &connectFailed);
        if (!connectFailed) return r;
        QThread::msleep(static_cast<unsigned long>(std::min(backoffMs, rem)));
        backoffMs = std::min(backoffMs * 2, 500);
    }
    if (r.error.isEmpty()) r.error = QStringLiteral("timed out waiting for lcn_call's socket");
    return r;
}

LcnCallResult LcnCallClient::runOnce(const Value& command, int timeoutMs, bool* connectFailed) const {
    LcnCallResult r;
    *connectFailed = false;
#if defined(LCN_CALL_HAS_WIN32)
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1));
    std::string cerr;
    const OwnerSocketHandle h = connectOwnerSocketHandle(
        socketPath().toStdString(), std::max(1, std::min(timeoutMs, 5000)), &cerr);
    if (h == kInvalidOwnerSocket) {
        *connectFailed = true;
        r.error = QString::fromStdString(cerr);
        return r;
    }
    const SOCKET s = static_cast<SOCKET>(h);
    auto closeSock = [&]() { closeOwnerSocket(h); };

    const std::vector<std::uint8_t> body =
        encodeCliMessage(command, static_cast<std::uint32_t>(std::max(timeoutMs, 0)), 0);
    std::vector<std::uint8_t> frame(4 + body.size());
    const auto len = static_cast<std::uint32_t>(body.size());
    frame[0] = static_cast<std::uint8_t>(len >> 24);
    frame[1] = static_cast<std::uint8_t>(len >> 16);
    frame[2] = static_cast<std::uint8_t>(len >> 8);
    frame[3] = static_cast<std::uint8_t>(len);
    std::copy(body.begin(), body.end(), frame.begin() + 4);

    if (!sendAllWin(s, frame.data(), frame.size(), deadline, &r.error)) {
        closeSock();
        return r;
    }

    // Initial untagged 4-byte-length reply (`accepted` | `refused` | `done`).
    std::uint8_t initHdr[4]{};
    if (!recvExactWin(s, initHdr, sizeof(initHdr), deadline, &r.error)) {
        closeSock();
        return r;
    }
    const std::uint32_t initLen = (std::uint32_t(initHdr[0]) << 24) | (std::uint32_t(initHdr[1]) << 16) |
                                  (std::uint32_t(initHdr[2]) << 8) | std::uint32_t(initHdr[3]);
    if (initLen == 0 || initLen > kCliMaxFrameBytes) {
        r.error = QStringLiteral("lcn_call sent an invalid initial frame of %1 bytes").arg(initLen);
        closeSock();
        return r;
    }
    std::vector<std::uint8_t> initBody(initLen);
    if (!recvExactWin(s, initBody.data(), initBody.size(), deadline, &r.error)) {
        closeSock();
        return r;
    }
    QString derr;
    const auto initReply = decodeCliReply(initBody, &derr);
    if (!initReply) {
        r.error = derr;
        closeSock();
        return r;
    }
    if (initReply->status == QLatin1String("refused")) {
        r.refusedReason = initReply->reason;
        r.error = QStringLiteral("lcn_call refused the command (%1)%2")
                      .arg(initReply->reason,
                           initReply->message.isEmpty() ? QString() : QStringLiteral(": ") + initReply->message);
        closeSock();
        return r;
    }
    if (initReply->status == QLatin1String("done")) {
        r.transportOk = true;
        r.exit = initReply->exit;
        closeSock();
        return r;
    }

    // Post-`accepted` Windows framed stream (`logos_daemon/cli/wire.nim`).
    bool overflow = false;
    while (true) {
        if (remainingMsWin(deadline) <= 0) {
            ::shutdown(s, SD_SEND);
            r.error = QStringLiteral("lcn_call did not finish within %1 ms").arg(timeoutMs);
            break;
        }
        std::uint8_t tagHdr[5]{};
        if (!recvExactWin(s, tagHdr, sizeof(tagHdr), deadline, &r.error)) {
            break;
        }
        const std::uint8_t tag = tagHdr[0];
        const std::uint32_t flen = (std::uint32_t(tagHdr[1]) << 24) | (std::uint32_t(tagHdr[2]) << 16) |
                                   (std::uint32_t(tagHdr[3]) << 8) | std::uint32_t(tagHdr[4]);
        if (tag == kWinTagStdout || tag == kWinTagStderr) {
            if (flen > 4u * 1024u * 1024u) {
                r.error = QStringLiteral("oversized output frame from lcn_call");
                break;
            }
            std::vector<std::uint8_t> payload(flen);
            if (flen > 0 && !recvExactWin(s, payload.data(), payload.size(), deadline, &r.error)) {
                break;
            }
            if (tag == kWinTagStdout) {
                const qsizetype room = kCliMaxOutputBytes - r.stdoutBytes.size();
                if (room > 0 && flen > 0) {
                    r.stdoutBytes.append(reinterpret_cast<const char*>(payload.data()),
                                         static_cast<qsizetype>(std::min<std::size_t>(static_cast<std::size_t>(room), flen)));
                }
                if (static_cast<qsizetype>(flen) > room) {
                    overflow = true;
                    (void)sendControlTagWin(s, kWinTagOutClosed, deadline);
                } else {
                    (void)sendControlTagWin(s, kWinTagOutAck, deadline);
                }
            } else {
                const qsizetype room = (1024 * 1024) - r.stderrBytes.size();
                if (room > 0 && flen > 0) {
                    r.stderrBytes.append(reinterpret_cast<const char*>(payload.data()),
                                         static_cast<qsizetype>(std::min<std::size_t>(static_cast<std::size_t>(room), flen)));
                }
            }
        } else if (tag == kWinTagReply) {
            if (flen == 0 || flen > kCliMaxFrameBytes) {
                r.error = QStringLiteral("lcn_call sent a reply frame of %1 bytes").arg(flen);
                break;
            }
            std::vector<std::uint8_t> payload(flen);
            if (!recvExactWin(s, payload.data(), payload.size(), deadline, &r.error)) {
                break;
            }
            const auto reply = decodeCliReply(payload, &derr);
            if (!reply) {
                r.error = derr;
                break;
            }
            if (reply->status == QLatin1String("done")) {
                r.transportOk = true;
                r.exit = reply->exit;
                r.error.clear();
            } else if (reply->status == QLatin1String("refused")) {
                r.refusedReason = reply->reason;
                r.error = QStringLiteral("lcn_call refused the command (%1)%2")
                              .arg(reply->reason,
                                   reply->message.isEmpty() ? QString() : QStringLiteral(": ") + reply->message);
            }
            break;
        } else {
            r.error = QStringLiteral("unexpected frame tag %1 from lcn_call").arg(tag);
            break;
        }
    }
    closeSock();
    if (overflow && r.error.isEmpty()) r.error = QStringLiteral("lcn_call's output passed 32 MiB");
    if (auto env = parseCliEnvelope(r.stdoutBytes)) r.envelope = *env;
    return r;
#elif !defined(LCN_CALL_HAS_POSIX)
    (void)command;
    (void)timeoutMs;
    r.error = QStringLiteral("lcn_call's socket needs a POSIX system");
    return r;
#else
    const auto deadline = Clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1));
    std::string cerr;
    int fd = connectOwnerSocket(socketPath().toStdString(), std::max(1, std::min(timeoutMs, 5000)), &cerr);
    if (fd < 0) {
        *connectFailed = true;
        r.error = QString::fromStdString(cerr);
        return r;
    }
    int outP[2] = {-1, -1};
    int errP[2] = {-1, -1};
    if (!makePipe(outP, &r.error) || !makePipe(errP, &r.error)) {
        closeFd(outP[0]);
        closeFd(outP[1]);
        closeFd(fd);
        return r;
    }

    const std::vector<std::uint8_t> body =
        encodeCliMessage(command, static_cast<std::uint32_t>(std::max(timeoutMs, 0)), 0);
    std::vector<std::uint8_t> frame(4 + body.size());
    const auto len = static_cast<std::uint32_t>(body.size());
    frame[0] = static_cast<std::uint8_t>(len >> 24);
    frame[1] = static_cast<std::uint8_t>(len >> 16);
    frame[2] = static_cast<std::uint8_t>(len >> 8);
    frame[3] = static_cast<std::uint8_t>(len);
    std::copy(body.begin(), body.end(), frame.begin() + 4);

    const bool sent = sendFrameWithFds(fd, frame, {outP[1], errP[1]}, deadline, &r.error);
    closeFd(outP[1]);
    closeFd(errP[1]);
    if (!sent) {
        closeFd(outP[0]);
        closeFd(errP[0]);
        closeFd(fd);
        return r;
    }

    std::vector<std::uint8_t> inbuf;
    bool ended = false;  // done or refused arrived, or the socket ended
    bool outOpen = true;
    bool errOpen = true;
    bool overflow = false;
    std::optional<Clock::time_point> graceEnd;
    while (true) {
        if (ended && !outOpen && !errOpen) break;
        auto limit = deadline;
        if (graceEnd && *graceEnd < limit) limit = *graceEnd;
        const int left = remainingMs(limit);
        if (left == 0) {
            if (!ended) {
                ::shutdown(fd, SHUT_WR);  // the launcher's cancel
                r.error = QStringLiteral("lcn_call did not finish within %1 ms").arg(timeoutMs);
            }
            break;
        }
        struct pollfd pf[3];
        int n = 0;
        int sockIdx = -1, outIdx = -1, errIdx = -1;
        if (!ended && fd >= 0) {
            pf[n] = {fd, POLLIN, 0};
            sockIdx = n++;
        }
        if (outOpen) {
            pf[n] = {outP[0], POLLIN, 0};
            outIdx = n++;
        }
        if (errOpen) {
            pf[n] = {errP[0], POLLIN, 0};
            errIdx = n++;
        }
        const int pr = ::poll(pf, static_cast<nfds_t>(n), left);
        if (pr < 0) {
            if (errno == EINTR) continue;
            r.error = QStringLiteral("poll: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
            break;
        }
        if (pr == 0) continue;
        if (outIdx >= 0 && pf[outIdx].revents) outOpen = drain(outP[0], r.stdoutBytes, kCliMaxOutputBytes, &overflow);
        if (errIdx >= 0 && pf[errIdx].revents) errOpen = drain(errP[0], r.stderrBytes, 1024 * 1024, nullptr);
        if (sockIdx >= 0 && pf[sockIdx].revents) {
            std::uint8_t buf[4096];
            const ssize_t got = ::recv(fd, buf, sizeof(buf), 0);
            if (got > 0) {
                inbuf.insert(inbuf.end(), buf, buf + got);
            } else if (got == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
                ended = true;
                graceEnd = Clock::now() + std::chrono::milliseconds(2000);
                if (!r.transportOk && r.refusedReason.isEmpty() && r.error.isEmpty())
                    r.error = QStringLiteral("lcn_call closed the connection before it finished");
            }
            while (inbuf.size() >= 4) {
                const std::uint32_t flen = (std::uint32_t(inbuf[0]) << 24) | (std::uint32_t(inbuf[1]) << 16) |
                                           (std::uint32_t(inbuf[2]) << 8) | std::uint32_t(inbuf[3]);
                if (flen == 0 || flen > kCliMaxFrameBytes) {
                    r.error = QStringLiteral("lcn_call sent a frame of %1 bytes").arg(flen);
                    ended = true;
                    break;
                }
                if (inbuf.size() < 4 + std::size_t(flen)) break;
                QString derr;
                const auto reply = decodeCliReply(std::span<const std::uint8_t>(inbuf.data() + 4, flen), &derr);
                inbuf.erase(inbuf.begin(), inbuf.begin() + 4 + flen);
                if (!reply) {
                    r.error = derr;
                    ended = true;
                    break;
                }
                if (reply->status == QLatin1String("done")) {
                    r.transportOk = true;
                    r.exit = reply->exit;
                    r.error.clear();
                    ended = true;
                } else if (reply->status == QLatin1String("refused")) {
                    r.refusedReason = reply->reason;
                    r.error = QStringLiteral("lcn_call refused the command (%1)%2")
                                  .arg(reply->reason,
                                       reply->message.isEmpty() ? QString() : QStringLiteral(": ") + reply->message);
                    ended = true;
                }
                if (ended) {
                    graceEnd = Clock::now() + std::chrono::milliseconds(2000);
                    break;
                }
            }
        }
    }
    closeFd(outP[0]);
    closeFd(errP[0]);
    closeFd(fd);
    if (overflow && r.error.isEmpty()) r.error = QStringLiteral("lcn_call's output passed 32 MiB");
    if (auto env = parseCliEnvelope(r.stdoutBytes)) r.envelope = *env;
    return r;
#endif
}

}  // namespace logos::lcn

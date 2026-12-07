#include "DaemonBridgeClient.h"

#include "DaemonCtlClient.h"

#include <logos/sdk/wipe.hpp>

#include <chrono>
#include <cstring>
#include <deque>
#include <utility>

#if defined(__unix__) || defined(__APPLE__)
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

#if defined(__unix__) || defined(__APPLE__)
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
        const int r = ::poll(&pfd, 1, remainingMs(deadline));
        if (r > 0) return true;
        if (r == 0) {
            if (err) *err = "bridge socket timed out";
            return false;
        }
        if (errno != EINTR) {
            if (err) *err = std::string("poll: ") + std::strerror(errno);
            return false;
        }
    }
}

bool verifyBridgePeerUid(int fd, std::string* err) {
    const uid_t selfUid = ::geteuid();
#if defined(__APPLE__)
    uid_t peerUid = static_cast<uid_t>(-1);
    gid_t peerGid = static_cast<gid_t>(-1);
    if (::getpeereid(fd, &peerUid, &peerGid) != 0) {
        if (err) *err = std::string("getpeereid: ") + std::strerror(errno);
        return false;
    }
    if (peerUid != selfUid) {
        if (err) *err = "bridge peer uid mismatch";
        return false;
    }
    return true;
#elif defined(__linux__)
    struct ucred cred {};
    socklen_t len = sizeof(cred);
    if (::getsockopt(fd, SOL_SOCKET, SO_PEERCRED, &cred, &len) != 0) {
        if (err) *err = std::string("SO_PEERCRED: ") + std::strerror(errno);
        return false;
    }
    if (cred.uid != selfUid) {
        if (err) *err = "bridge peer uid mismatch";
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

int connectBridgeSocketVerified(const std::string& path, int timeoutMs, std::string* err) {
    if (path.empty()) {
        if (err) *err = "empty ui-bridge socket path";
        return -1;
    }
    struct sockaddr_un addr {};
    if (path.size() >= sizeof(addr.sun_path)) {
        if (err) *err = "ui-bridge socket path exceeds sun_path: " + path;
        return -1;
    }
    const int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
    if (fd < 0) {
        if (err) *err = std::string("socket: ") + std::strerror(errno);
        return -1;
    }
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    const int fl = ::fcntl(fd, F_GETFL, 0);
    if (fl >= 0) ::fcntl(fd, F_SETFL, fl | O_NONBLOCK);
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
    if (!verifyBridgePeerUid(fd, err)) {
        ::close(fd);
        return -1;
    }
    return fd;
}

bool sendAllBlocking(int fd, std::span<const std::uint8_t> data, int timeoutMs, std::string* err) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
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
        if (err) *err = std::string("send: ") + std::strerror(errno);
        return false;
    }
    return true;
}

bool recvExactBlocking(int fd, std::span<std::uint8_t> buf, int timeoutMs, std::string* err) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs);
    std::size_t got = 0;
    while (got < buf.size()) {
        const ssize_t n = ::recv(fd, buf.data() + got, buf.size() - got, 0);
        if (n > 0) {
            got += static_cast<std::size_t>(n);
            continue;
        }
        if (n == 0) {
            if (err) *err = "peer closed bridge connection";
            return false;
        }
        if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR) {
            if (!waitFd(fd, POLLIN, deadline, err)) return false;
            continue;
        }
        if (err) *err = std::string("recv: ") + std::strerror(errno);
        return false;
    }
    return true;
}
#endif

}  // namespace

std::vector<std::uint8_t> encodeBridgeClientFrame(const Value& msgMap) {
    Value envelope = Value::map({
        Entry{Value::text("msg"), msgMap},
        Entry{Value::text("protocol"), Value::text(kUiBridgeProtocol)},
    });
    return logos::sdk::cbor::encode(envelope);
}

std::optional<DecodedServerMsg> decodeBridgeServerFrame(std::span<const std::uint8_t> cborBytes,
                                                        std::string* errorOut) {
    auto dec = logos::sdk::cbor::decode(cborBytes);
    if (!dec) {
        if (errorOut) *errorOut = std::string("bridge CBOR decode failed: ") + dec.error().what;
        return std::nullopt;
    }
    if (!dec->is(Kind::Map)) {
        if (errorOut) *errorOut = "bridge server frame is not a CBOR map";
        return std::nullopt;
    }
    const Value* proto = dec->find("protocol");
    if (!proto || !proto->is(Kind::Text) || proto->text_view() != kUiBridgeProtocol) {
        if (errorOut) *errorOut = "bridge server frame protocol mismatch";
        return std::nullopt;
    }
    const Value* msg = dec->find("msg");
    if (!msg || !msg->is(Kind::Map)) {
        if (errorOut) *errorOut = "bridge server frame missing msg map";
        return std::nullopt;
    }
    const Value* ev = msg->find("ev");
    if (!ev || !ev->is(Kind::Text)) {
        if (errorOut) *errorOut = "bridge server msg missing ev";
        return std::nullopt;
    }
    DecodedServerMsg out;
    out.ev = std::string(ev->text_view());
    if (const Value* v = msg->find("req_id"); v && v->is(Kind::Uint)) out.req_id = v->arg();
    if (const Value* v = msg->find("session_id"); v && v->is(Kind::Uint)) out.session_id = v->arg();
    if (const Value* v = msg->find("sub_id"); v && v->is(Kind::Uint)) out.sub_id = v->arg();
    if (const Value* v = msg->find("code"); v && v->is(Kind::Uint))
        out.code = static_cast<std::uint8_t>(v->arg());
    if (const Value* v = msg->find("event_name"); v && v->is(Kind::Text))
        out.event_name = std::string(v->text_view());
    if (const Value* v = msg->find("message"); v && v->is(Kind::Text))
        out.message = std::string(v->text_view());
    if (const Value* v = msg->find("payload_cbor"); v && v->is(Kind::Bytes))
        out.payload_cbor.assign(v->data().begin(), v->data().end());
    if (const Value* v = msg->find("detail"); v && v->is(Kind::Bytes))
        out.detail_cbor.assign(v->data().begin(), v->data().end());
    if (const Value* v = msg->find("sensitive"); v && v->is(Kind::Bool))
        out.sensitive = v->as_bool();
    if (out.sensitive) {
        dec->wipe_tree();
    }
    return out;
}

// ── Multiplexed Unix-socket channel for app sessions ─────────────────────────

class DaemonBridgeClient::Channel : public std::enable_shared_from_this<Channel> {
public:
    explicit Channel(std::string path) : path_(std::move(path)) {}
    ~Channel() { close(); }

    bool connect(std::string* err, int timeoutMs) {
#if defined(__unix__) || defined(__APPLE__)
        std::lock_guard<std::mutex> lock(state_mu_);
        if (connected_) return true;
        int fd = connectBridgeSocketVerified(path_, timeoutMs, err);
        if (fd < 0) return false;
        int pipes[2] = {-1, -1};
        if (::pipe(pipes) != 0) {
            if (err) *err = std::string("pipe: ") + std::strerror(errno);
            ::close(fd);
            return false;
        }
        for (int p : pipes) {
            ::fcntl(p, F_SETFD, FD_CLOEXEC);
            const int fl = ::fcntl(p, F_GETFL, 0);
            if (fl >= 0) ::fcntl(p, F_SETFL, fl | O_NONBLOCK);
        }
        fd_ = fd;
        wake_r_ = pipes[0];
        wake_w_ = pipes[1];
        stopping_.store(false, std::memory_order_release);
        connected_ = true;
        reader_thread_ = std::thread([this]() { readerLoop(); });
        return true;
#else
        (void)timeoutMs;
        if (err) *err = "unix bridge channel unsupported on this platform";
        return false;
#endif
    }

    void close() {
        stopping_.store(true, std::memory_order_release);
#if defined(__unix__) || defined(__APPLE__)
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            if (wake_w_ >= 0) {
                const std::uint8_t b = 1;
                (void)::write(wake_w_, &b, 1);
            }
        }
        if (reader_thread_.joinable()) {
            reader_thread_.join();
        }
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            connected_ = false;
            if (fd_ >= 0) {
                ::close(fd_);
                fd_ = -1;
            }
            if (wake_r_ >= 0) {
                ::close(wake_r_);
                wake_r_ = -1;
            }
            if (wake_w_ >= 0) {
                ::close(wake_w_);
                wake_w_ = -1;
            }
        }
#endif
        failAllPending(7, "bridge channel closed");
    }

    bool isConnected() const noexcept {
        std::lock_guard<std::mutex> lock(state_mu_);
        return connected_;
    }

    std::uint64_t nextReqId() noexcept {
        return next_req_id_.fetch_add(1, std::memory_order_relaxed);
    }

    bool sendMessage(const Value& msgMap, bool sensitive, std::string* err = nullptr) {
        std::vector<std::uint8_t> body = encodeBridgeClientFrame(msgMap);
        if (body.size() > kMaxUiBridgeFrameBytes) {
            if (sensitive) logos::sdk::wipe(body);
            if (err) *err = "ui-bridge frame exceeds 16 MiB";
            return false;
        }
        std::vector<std::uint8_t> frame = encodeFramedMessage(body);
        if (sensitive) logos::sdk::wipe(body);

        bool ok = false;
#if defined(__unix__) || defined(__APPLE__)
        std::lock_guard<std::mutex> wlock(write_mu_);
        const int fd = fd_;
        if (fd < 0 || stopping_.load(std::memory_order_acquire)) {
            if (err) *err = "bridge channel not connected";
        } else {
            ok = sendAllBlocking(fd, frame, 15000, err);
        }
#else
        if (err) *err = "unsupported platform";
#endif
        if (sensitive) {
            logos::sdk::wipe(frame);
        }
        return ok;
    }

    struct PendingOpen {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        bool ok = false;
        std::uint64_t session_id = 0;
        std::uint8_t code = 0;
        std::string message;
    };

    struct PendingSub {
        std::mutex mu;
        std::condition_variable cv;
        bool done = false;
        bool ok = false;
        std::uint64_t sub_id = 0;
        std::string message;
    };

    struct InFlightCall {
        std::uint64_t session_id = 0;
        bool sensitive = false;
        logos::qt::IAppRouteSession::CallCallback on_complete;
        logos::qt::IAppRouteSession::ScopedEventCallback on_scoped;
    };

    struct ActiveSub {
        std::uint64_t session_id = 0;
        logos::qt::IAppRouteSession::EventCallback on_event;
    };

    std::optional<std::uint64_t> openSessionSync(const OpenSessionSpec& spec,
                                                 std::string* err,
                                                 int timeoutMs) {
        const std::uint64_t reqId = nextReqId();
        auto waiter = std::make_shared<PendingOpen>();
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            pending_opens_[reqId] = waiter;
        }

        std::vector<Entry> entries;
        entries.push_back(Entry{Value::text("op"), Value::text("open_session")});
        entries.push_back(Entry{Value::text("req_id"), Value::uint(reqId)});
        entries.push_back(Entry{Value::text("app_id"), Value::text(spec.app_id)});
        entries.push_back(Entry{Value::text("target_module"), Value::text(spec.target_module)});
        entries.push_back(
            Entry{Value::text("expected_contract_root"), Value::bytes(spec.expected_contract_root)});
        if (spec.target_instance && !spec.target_instance->empty()) {
            entries.push_back(Entry{Value::text("target_instance"), Value::text(*spec.target_instance)});
        }
        if (spec.target_provider && !spec.target_provider->empty()) {
            entries.push_back(Entry{Value::text("target_provider"), Value::text(*spec.target_provider)});
        }
        if (spec.schema_cbor && !spec.schema_cbor->empty()) {
            entries.push_back(Entry{Value::text("schema_cbor"), Value::bytes(*spec.schema_cbor)});
        }
        if (spec.allowed_methods && !spec.allowed_methods->empty()) {
            std::vector<Value> ms;
            for (const auto& m : *spec.allowed_methods) ms.push_back(Value::text(m));
            entries.push_back(Entry{Value::text("allowed_methods"), Value::array(std::move(ms))});
        }
        if (spec.allowed_events && !spec.allowed_events->empty()) {
            std::vector<Value> es;
            for (const auto& e : *spec.allowed_events) es.push_back(Value::text(e));
            entries.push_back(Entry{Value::text("allowed_events"), Value::array(std::move(es))});
        }

        std::string sendErr;
        if (!sendMessage(Value::map(std::move(entries)), /*sensitive=*/false, &sendErr)) {
            std::lock_guard<std::mutex> lock(state_mu_);
            pending_opens_.erase(reqId);
            if (err) *err = sendErr;
            return std::nullopt;
        }

        std::unique_lock<std::mutex> wlock(waiter->mu);
        if (!waiter->cv.wait_for(wlock, std::chrono::milliseconds(timeoutMs),
                                 [&]() { return waiter->done; })) {
            std::lock_guard<std::mutex> lock(state_mu_);
            pending_opens_.erase(reqId);
            if (err) *err = "open_session timed out";
            return std::nullopt;
        }
        if (!waiter->ok) {
            if (err) *err = waiter->message.empty() ? "open_session failed" : waiter->message;
            return std::nullopt;
        }
        return waiter->session_id;
    }

    void closeSession(std::uint64_t sessionId) {
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            session_ended_cbs_.erase(sessionId);
            for (auto it = subs_.begin(); it != subs_.end();) {
                if (it->second.session_id == sessionId)
                    it = subs_.erase(it);
                else
                    ++it;
            }
        }
        const std::uint64_t reqId = nextReqId();
        (void)sendMessage(Value::map({
                              Entry{Value::text("op"), Value::text("close_session")},
                              Entry{Value::text("req_id"), Value::uint(reqId)},
                              Entry{Value::text("session_id"), Value::uint(sessionId)},
                          }),
                          /*sensitive=*/false);
    }

    std::uint64_t submitCall(std::uint64_t sessionId,
                             std::string_view method,
                             std::span<const std::uint8_t> paramsCbor,
                             logos::qt::IAppRouteSession::CallCallback onComplete,
                             logos::qt::IAppRouteSession::ScopedEventCallback onScoped,
                             std::uint64_t timeoutMs,
                             bool sensitive) {
        const std::uint64_t reqId = nextReqId();
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            if (!connected_) {
                if (onComplete) {
                    logos::qt::CallResult r;
                    r.code = 8;
                    r.message = "bridge channel disconnected";
                    onComplete(std::move(r));
                }
                return reqId;
            }
            calls_[reqId] = InFlightCall{sessionId, sensitive, std::move(onComplete), std::move(onScoped)};
        }

        std::vector<Entry> entries;
        entries.push_back(Entry{Value::text("op"), Value::text("call_submit")});
        entries.push_back(Entry{Value::text("req_id"), Value::uint(reqId)});
        entries.push_back(Entry{Value::text("session_id"), Value::uint(sessionId)});
        entries.push_back(Entry{Value::text("method"), Value::text(method)});
        entries.push_back(Entry{Value::text("params_cbor"), Value::bytes(paramsCbor)});
        if (timeoutMs > 0) {
            entries.push_back(Entry{Value::text("timeout_ms"), Value::uint(timeoutMs)});
        }
        if (sensitive) {
            entries.push_back(Entry{Value::text("sensitive"), Value::boolean(true)});
        }
        Value msg = Value::map(std::move(entries));
        std::string sendErr;
        const bool sent = sendMessage(msg, sensitive, &sendErr);
        if (sensitive) {
            msg.wipe_tree();
        }
        if (!sent) {
            logos::qt::IAppRouteSession::CallCallback cb;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                auto it = calls_.find(reqId);
                if (it != calls_.end()) {
                    cb = std::move(it->second.on_complete);
                    calls_.erase(it);
                }
            }
            if (cb) {
                logos::qt::CallResult r;
                r.code = 11;  // TRANSPORT_ERROR
                r.message = sendErr;
                cb(std::move(r));
            }
        }
        return reqId;
    }

    void cancelCall(std::uint64_t targetReqId) {
        const std::uint64_t reqId = nextReqId();
        (void)sendMessage(Value::map({
                              Entry{Value::text("op"), Value::text("call_cancel")},
                              Entry{Value::text("req_id"), Value::uint(reqId)},
                              Entry{Value::text("target_req_id"), Value::uint(targetReqId)},
                          }),
                          /*sensitive=*/false);
    }

    std::uint64_t subscribeSync(std::uint64_t sessionId,
                                std::string_view eventName,
                                logos::qt::IAppRouteSession::EventCallback onEvent,
                                int timeoutMs = 5000) {
        const std::uint64_t reqId = nextReqId();
        auto waiter = std::make_shared<PendingSub>();
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            if (!connected_) return 0;
            pending_subs_[reqId] = waiter;
            pending_sub_cbs_[reqId] = ActiveSub{sessionId, std::move(onEvent)};
        }

        if (!sendMessage(Value::map({
                             Entry{Value::text("op"), Value::text("subscribe")},
                             Entry{Value::text("req_id"), Value::uint(reqId)},
                             Entry{Value::text("session_id"), Value::uint(sessionId)},
                             Entry{Value::text("event_name"), Value::text(eventName)},
                         }),
                         /*sensitive=*/false)) {
            std::lock_guard<std::mutex> lock(state_mu_);
            pending_subs_.erase(reqId);
            pending_sub_cbs_.erase(reqId);
            return 0;
        }

        std::unique_lock<std::mutex> wlock(waiter->mu);
        if (!waiter->cv.wait_for(wlock, std::chrono::milliseconds(timeoutMs),
                                 [&]() { return waiter->done; }) ||
            !waiter->ok) {
            std::lock_guard<std::mutex> lock(state_mu_);
            pending_subs_.erase(reqId);
            pending_sub_cbs_.erase(reqId);
            return 0;
        }
        return waiter->sub_id;
    }

    void unsubscribe(std::uint64_t subId) {
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            subs_.erase(subId);
        }
        const std::uint64_t reqId = nextReqId();
        (void)sendMessage(Value::map({
                              Entry{Value::text("op"), Value::text("unsubscribe")},
                              Entry{Value::text("req_id"), Value::uint(reqId)},
                              Entry{Value::text("sub_id"), Value::uint(subId)},
                          }),
                          /*sensitive=*/false);
    }

    void setSessionEndedCallback(std::uint64_t sessionId,
                                 logos::qt::IAppRouteSession::SessionEndedCallback cb) {
        std::lock_guard<std::mutex> lock(state_mu_);
        session_ended_cbs_[sessionId] = std::move(cb);
    }

private:
    void readerLoop() {
#if defined(__unix__) || defined(__APPLE__)
        std::vector<std::uint8_t> rxBuf;
        rxBuf.reserve(4096);
        while (!stopping_.load(std::memory_order_acquire)) {
            struct pollfd pfds[2]{};
            pfds[0].fd = fd_;
            pfds[0].events = POLLIN;
            pfds[1].fd = wake_r_;
            pfds[1].events = POLLIN;
            const int r = ::poll(pfds, 2, 250);
            if (r < 0) {
                if (errno == EINTR) continue;
                break;
            }
            if (r == 0) continue;
            if (pfds[1].revents & POLLIN) {
                std::uint8_t drain[32];
                while (::read(wake_r_, drain, sizeof(drain)) > 0) {}
                if (stopping_.load(std::memory_order_acquire)) break;
            }
            if (pfds[0].revents & (POLLIN | POLLHUP | POLLERR)) {
                std::uint8_t chunk[8192];
                bool eofOrErr = false;
                while (true) {
                    const ssize_t n = ::recv(fd_, chunk, sizeof(chunk), 0);
                    if (n > 0) {
                        rxBuf.insert(rxBuf.end(), chunk, chunk + n);
                        continue;
                    }
                    if (n == 0) {
                        eofOrErr = true;
                        break;
                    }
                    if (errno == EAGAIN || errno == EWOULDBLOCK) break;
                    if (errno == EINTR) continue;
                    eofOrErr = true;
                    break;
                }
                while (rxBuf.size() >= 4) {
                    const auto lenOpt = decodeFrameLength(std::span<const std::uint8_t>(rxBuf.data(), 4));
                    if (!lenOpt || *lenOpt > kMaxUiBridgeFrameBytes) {
                        eofOrErr = true;
                        break;
                    }
                    const std::size_t total = 4 + *lenOpt;
                    if (rxBuf.size() < total) break;
                    std::vector<std::uint8_t> frameBody(rxBuf.begin() + 4, rxBuf.begin() + total);
                    // Zero consumed prefix in case it held sensitive payload before erasing.
                    logos::sdk::secure_zero(rxBuf.data(), total);
                    rxBuf.erase(rxBuf.begin(), rxBuf.begin() + total);
                    dispatchServerFrame(frameBody);
                    logos::sdk::wipe(frameBody);
                }
                if (eofOrErr) break;
            }
        }
        logos::sdk::wipe(rxBuf);
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            connected_ = false;
        }
        failAllPending(11, "bridge peer disconnected");
#endif
    }

    void dispatchServerFrame(std::span<const std::uint8_t> cborBytes) {
        std::string err;
        auto msgOpt = decodeBridgeServerFrame(cborBytes, &err);
        if (!msgOpt) return;
        DecodedServerMsg& m = *msgOpt;

        if (m.ev == "session_opened") {
            std::shared_ptr<PendingOpen> w;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                auto it = pending_opens_.find(m.req_id);
                if (it != pending_opens_.end()) {
                    w = it->second;
                    pending_opens_.erase(it);
                }
            }
            if (w) {
                {
                    std::lock_guard<std::mutex> wl(w->mu);
                    w->done = true;
                    w->ok = true;
                    w->session_id = m.session_id;
                }
                w->cv.notify_all();
            }
        } else if (m.ev == "sub_opened") {
            std::shared_ptr<PendingSub> w;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                auto it = pending_subs_.find(m.req_id);
                if (it != pending_subs_.end()) {
                    w = it->second;
                    pending_subs_.erase(it);
                }
                auto cbit = pending_sub_cbs_.find(m.req_id);
                if (cbit != pending_sub_cbs_.end()) {
                    subs_[m.sub_id] = std::move(cbit->second);
                    pending_sub_cbs_.erase(cbit);
                }
            }
            if (w) {
                {
                    std::lock_guard<std::mutex> wl(w->mu);
                    w->done = true;
                    w->ok = true;
                    w->sub_id = m.sub_id;
                }
                w->cv.notify_all();
            }
        } else if (m.ev == "call_complete") {
            InFlightCall call;
            bool found = false;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                auto it = calls_.find(m.req_id);
                if (it != calls_.end()) {
                    call = std::move(it->second);
                    calls_.erase(it);
                    found = true;
                }
            }
            const bool isSensitive = m.sensitive || (found && call.sensitive);
            if (found && call.on_complete) {
                logos::qt::CallResult res;
                res.code = m.code;
                res.message = std::move(m.message);
                res.payload_cbor = std::move(m.payload_cbor);
                res.sensitive = isSensitive;
                if (isSensitive && !m.detail_cbor.empty()) {
                    logos::sdk::wipe(m.detail_cbor);
                }
                call.on_complete(std::move(res));
            } else if (isSensitive) {
                // [P2-C2 / BC-C10]: always wipe sensitive buffers even if caller disappeared.
                if (!m.payload_cbor.empty()) logos::sdk::wipe(m.payload_cbor);
                if (!m.detail_cbor.empty()) logos::sdk::wipe(m.detail_cbor);
            }
        } else if (m.ev == "scoped_event") {
            logos::qt::IAppRouteSession::ScopedEventCallback cb;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                auto it = calls_.find(m.req_id);
                if (it != calls_.end()) cb = it->second.on_scoped;
            }
            if (cb) cb(m.event_name, m.payload_cbor);
        } else if (m.ev == "event_push") {
            logos::qt::IAppRouteSession::EventCallback cb;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                auto it = subs_.find(m.sub_id);
                if (it != subs_.end()) cb = it->second.on_event;
            }
            if (cb) cb(m.payload_cbor);
        } else if (m.ev == "sub_ended") {
            std::lock_guard<std::mutex> lock(state_mu_);
            subs_.erase(m.sub_id);
        } else if (m.ev == "session_ended") {
            logos::qt::IAppRouteSession::SessionEndedCallback cb;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                auto it = session_ended_cbs_.find(m.session_id);
                if (it != session_ended_cbs_.end()) cb = it->second;
            }
            if (cb) cb(m.code, m.message);
        } else if (m.ev == "error") {
            std::shared_ptr<PendingOpen> wo;
            std::shared_ptr<PendingSub> ws;
            InFlightCall call;
            bool foundCall = false;
            {
                std::lock_guard<std::mutex> lock(state_mu_);
                if (auto it = pending_opens_.find(m.req_id); it != pending_opens_.end()) {
                    wo = it->second;
                    pending_opens_.erase(it);
                }
                if (auto it = pending_subs_.find(m.req_id); it != pending_subs_.end()) {
                    ws = it->second;
                    pending_subs_.erase(it);
                    pending_sub_cbs_.erase(m.req_id);
                }
                if (auto it = calls_.find(m.req_id); it != calls_.end()) {
                    call = std::move(it->second);
                    calls_.erase(it);
                    foundCall = true;
                }
            }
            if (wo) {
                {
                    std::lock_guard<std::mutex> wl(wo->mu);
                    wo->done = true;
                    wo->ok = false;
                    wo->code = m.code;
                    wo->message = m.message;
                }
                wo->cv.notify_all();
            }
            if (ws) {
                {
                    std::lock_guard<std::mutex> wl(ws->mu);
                    ws->done = true;
                    ws->ok = false;
                    ws->message = m.message;
                }
                ws->cv.notify_all();
            }
            if (foundCall && call.on_complete) {
                logos::qt::CallResult r;
                r.code = m.code ? m.code : 1;
                r.message = m.message;
                r.sensitive = m.sensitive || call.sensitive;
                call.on_complete(std::move(r));
            }
            if (m.sensitive || (foundCall && call.sensitive)) {
                if (!m.payload_cbor.empty()) logos::sdk::wipe(m.payload_cbor);
                if (!m.detail_cbor.empty()) logos::sdk::wipe(m.detail_cbor);
            }
        }
        // Final defense-in-depth wipe on any sensitive frame ([P2-C2 / BC-C10]).
        if (m.sensitive) {
            if (!m.payload_cbor.empty()) logos::sdk::wipe(m.payload_cbor);
            if (!m.detail_cbor.empty()) logos::sdk::wipe(m.detail_cbor);
        }
    }

    void failAllPending(std::uint8_t code, const std::string& reason) {
        std::vector<std::shared_ptr<PendingOpen>> opens;
        std::vector<std::shared_ptr<PendingSub>> subsWait;
        std::vector<InFlightCall> calls;
        std::vector<logos::qt::IAppRouteSession::SessionEndedCallback> ended;
        {
            std::lock_guard<std::mutex> lock(state_mu_);
            for (auto& [_, w] : pending_opens_) opens.push_back(w);
            pending_opens_.clear();
            for (auto& [_, w] : pending_subs_) subsWait.push_back(w);
            pending_subs_.clear();
            pending_sub_cbs_.clear();
            for (auto& [_, c] : calls_) calls.push_back(std::move(c));
            calls_.clear();
            for (auto& [_, cb] : session_ended_cbs_) {
                if (cb) ended.push_back(cb);
            }
            session_ended_cbs_.clear();
            subs_.clear();
        }
        for (auto& w : opens) {
            {
                std::lock_guard<std::mutex> wl(w->mu);
                w->done = true;
                w->ok = false;
                w->code = code;
                w->message = reason;
            }
            w->cv.notify_all();
        }
        for (auto& w : subsWait) {
            {
                std::lock_guard<std::mutex> wl(w->mu);
                w->done = true;
                w->ok = false;
                w->message = reason;
            }
            w->cv.notify_all();
        }
        for (auto& c : calls) {
            if (c.on_complete) {
                logos::qt::CallResult r;
                r.code = code;
                r.message = reason;
                c.on_complete(std::move(r));
            }
        }
        for (auto& cb : ended) cb(code, reason);
    }

    std::string path_;
    mutable std::mutex state_mu_;
    std::mutex write_mu_;
    int fd_ = -1;
    int wake_r_ = -1;
    int wake_w_ = -1;
    bool connected_ = false;
    std::atomic<bool> stopping_{false};
    std::atomic<std::uint64_t> next_req_id_{1};
    std::thread reader_thread_;

    std::unordered_map<std::uint64_t, std::shared_ptr<PendingOpen>> pending_opens_;
    std::unordered_map<std::uint64_t, std::shared_ptr<PendingSub>> pending_subs_;
    std::unordered_map<std::uint64_t, ActiveSub> pending_sub_cbs_;
    std::unordered_map<std::uint64_t, InFlightCall> calls_;
    std::unordered_map<std::uint64_t, ActiveSub> subs_;
    std::unordered_map<std::uint64_t, logos::qt::IAppRouteSession::SessionEndedCallback>
        session_ended_cbs_;
};

// ── Per-app IAppRouteSession bound 1:1 to a ui-bridge session_id ─────────────

class DaemonBridgeClient::DaemonAppRouteSession final : public logos::qt::IAppRouteSession {
public:
    DaemonAppRouteSession(std::shared_ptr<Channel> channel, std::uint64_t sessionId)
        : channel_(std::move(channel)), session_id_(sessionId) {}

    ~DaemonAppRouteSession() override { close(); }

    std::uint64_t submitCall(std::string_view method,
                             std::span<const std::uint8_t> params_cbor,
                             CallCallback on_complete,
                             ScopedEventCallback on_scoped_event = {},
                             std::uint64_t timeout_ms = 0,
                             bool sensitive = false) override {
        if (!open_.load(std::memory_order_acquire) || !channel_) {
            if (on_complete) {
                logos::qt::CallResult r;
                r.code = 8;
                r.message = "session closed";
                on_complete(std::move(r));
            }
            return 0;
        }
        return channel_->submitCall(session_id_, method, params_cbor, std::move(on_complete),
                                    std::move(on_scoped_event), timeout_ms, sensitive);
    }

    void cancelCall(std::uint64_t call_id) override {
        if (channel_ && call_id != 0) channel_->cancelCall(call_id);
    }

    std::uint64_t subscribe(std::string_view event_id, EventCallback on_event) override {
        if (!open_.load(std::memory_order_acquire) || !channel_) return 0;
        return channel_->subscribeSync(session_id_, event_id, std::move(on_event));
    }

    void unsubscribe(std::uint64_t sub_id) override {
        if (channel_ && sub_id != 0) channel_->unsubscribe(sub_id);
    }

    void setSessionEndedCallback(SessionEndedCallback cb) override {
        if (!channel_) return;
        channel_->setSessionEndedCallback(session_id_, [this, cb = std::move(cb)](
                                                           std::uint8_t code,
                                                           std::string_view message) {
            open_.store(false, std::memory_order_release);
            if (cb) cb(code, message);
        });
    }

    void close() override {
        if (open_.exchange(false, std::memory_order_acq_rel) && channel_) {
            channel_->closeSession(session_id_);
        }
    }

    bool isOpen() const override {
        return open_.load(std::memory_order_acquire) && channel_ && channel_->isConnected();
    }

private:
    std::shared_ptr<Channel> channel_;
    std::uint64_t session_id_ = 0;
    std::atomic<bool> open_{true};
};

// ── DaemonBridgeClient ───────────────────────────────────────────────────────

DaemonBridgeClient::DaemonBridgeClient(std::string socketPath, std::string inspectorSocketPath)
    : bridge_socket_path_(std::move(socketPath)),
      inspector_socket_path_(std::move(inspectorSocketPath)) {}

DaemonBridgeClient::~DaemonBridgeClient() { disconnect(); }

void DaemonBridgeClient::setSocketPaths(std::string bridgeSocketPath,
                                        std::string inspectorSocketPath) {
    disconnect();
    std::lock_guard<std::mutex> lock(mu_);
    bridge_socket_path_ = std::move(bridgeSocketPath);
    inspector_socket_path_ = std::move(inspectorSocketPath);
}

bool DaemonBridgeClient::connectAppChannel(std::string* errorOut, int timeoutMs) {
    std::shared_ptr<Channel> ch;
    {
        std::lock_guard<std::mutex> lock(mu_);
        if (!app_channel_ || !app_channel_->isConnected()) {
            app_channel_ = std::make_shared<Channel>(bridge_socket_path_);
        }
        ch = app_channel_;
    }
    return ch->connect(errorOut, timeoutMs);
}

void DaemonBridgeClient::disconnect() {
    std::shared_ptr<Channel> appCh;
    std::shared_ptr<Channel> inspCh;
    {
        std::lock_guard<std::mutex> lock(mu_);
        appCh = std::move(app_channel_);
        inspCh = std::move(inspector_channel_);
    }
    if (appCh) appCh->close();
    if (inspCh) inspCh->close();
}

bool DaemonBridgeClient::isAppChannelConnected() const noexcept {
    std::lock_guard<std::mutex> lock(mu_);
    return app_channel_ && app_channel_->isConnected();
}

std::shared_ptr<logos::qt::IAppRouteSession> DaemonBridgeClient::openAppSession(
    const OpenSessionSpec& spec, std::string* errorOut, int timeoutMs) {
    if (!connectAppChannel(errorOut, timeoutMs)) return nullptr;
    std::shared_ptr<Channel> ch;
    {
        std::lock_guard<std::mutex> lock(mu_);
        ch = app_channel_;
    }
    const auto sid = ch->openSessionSync(spec, errorOut, timeoutMs);
    if (!sid) return nullptr;
    return std::make_shared<DaemonAppRouteSession>(ch, *sid);
}

std::shared_ptr<logos::qt::IAppRouteSession> DaemonBridgeClient::openInspectorSession(
    const OpenSessionSpec& spec, std::string* errorOut, int timeoutMs) {
    std::shared_ptr<Channel> ch;
    {
        std::lock_guard<std::mutex> lock(mu_);
        const std::string& path =
            inspector_socket_path_.empty() ? bridge_socket_path_ : inspector_socket_path_;
        if (!inspector_channel_ || !inspector_channel_->isConnected()) {
            inspector_channel_ = std::make_shared<Channel>(path);
        }
        ch = inspector_channel_;
    }
    if (!ch->connect(errorOut, timeoutMs)) return nullptr;
    const auto sid = ch->openSessionSync(spec, errorOut, timeoutMs);
    if (!sid) return nullptr;
    return std::make_shared<DaemonAppRouteSession>(ch, *sid);
}

BridgeAdminResult DaemonBridgeClient::adminOp(std::string_view target,
                                              std::string_view method,
                                              std::span<const std::uint8_t> paramsCbor,
                                              std::uint64_t timeoutMs) const {
    BridgeAdminResult res;
#if defined(__unix__) || defined(__APPLE__)
    std::string sockPath;
    {
        std::lock_guard<std::mutex> lock(mu_);
        sockPath = bridge_socket_path_;
    }
    std::string err;
    const int fd = connectBridgeSocketVerified(sockPath, static_cast<int>(timeoutMs), &err);
    if (fd < 0) {
        res.code = 11;
        res.message = err;
        return res;
    }

    const Value msg = Value::map({
        Entry{Value::text("op"), Value::text("admin_op")},
        Entry{Value::text("req_id"), Value::uint(1)},
        Entry{Value::text("target"), Value::text(target)},
        Entry{Value::text("method"), Value::text(method)},
        Entry{Value::text("params_cbor"), Value::bytes(paramsCbor)},
        Entry{Value::text("timeout_ms"), Value::uint(timeoutMs)},
    });
    const std::vector<std::uint8_t> body = encodeBridgeClientFrame(msg);
    const std::vector<std::uint8_t> frame = encodeFramedMessage(body);

    const bool sent = sendAllBlocking(fd, frame, static_cast<int>(timeoutMs), &err);
    if (!sent) {
        ::close(fd);
        res.code = 11;
        res.message = err;
        return res;
    }

    std::array<std::uint8_t, 4> hdr{};
    if (!recvExactBlocking(fd, hdr, static_cast<int>(timeoutMs), &err)) {
        ::close(fd);
        res.code = 11;
        res.message = err;
        return res;
    }
    const auto lenOpt = decodeFrameLength(hdr);
    if (!lenOpt || *lenOpt > kMaxUiBridgeFrameBytes) {
        ::close(fd);
        res.code = 11;
        res.message = "admin_op reply frame exceeds 16 MiB";
        return res;
    }
    std::vector<std::uint8_t> resp(*lenOpt);
    if (*lenOpt > 0 && !recvExactBlocking(fd, resp, static_cast<int>(timeoutMs), &err)) {
        ::close(fd);
        res.code = 11;
        res.message = err;
        return res;
    }
    ::close(fd);

    auto decOpt = decodeBridgeServerFrame(resp, &err);
    if (!decOpt) {
        res.code = 11;
        res.message = err;
        return res;
    }
    res.code = decOpt->code;
    res.message = std::move(decOpt->message);
    res.payload_cbor = std::move(decOpt->payload_cbor);
    res.detail_cbor = std::move(decOpt->detail_cbor);
    res.ok = (decOpt->ev == "admin_result" && decOpt->code == 0);
    return res;
#else
    (void)target;
    (void)method;
    (void)paramsCbor;
    (void)timeoutMs;
    res.code = 11;
    res.message = "admin_op unsupported on this platform";
    return res;
#endif
}

BridgeAdminResult DaemonBridgeClient::adminOpValue(std::string_view target,
                                                   std::string_view method,
                                                   const Value& paramsMap,
                                                   std::uint64_t timeoutMs) const {
    const std::vector<std::uint8_t> params = logos::sdk::cbor::encode(paramsMap);
    return adminOp(target, method, params, timeoutMs);
}

}  // namespace logos::lcn

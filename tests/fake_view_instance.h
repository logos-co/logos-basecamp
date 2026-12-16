#pragma once
// A view instance's shell side for Basecamp's tests (header only): a unix socket that greets as the
// pair's view, takes `file` (read or write) and `close_file`, receives each descriptor by SCM_RIGHTS,
// and writes into a write file as the relay would for a download. It serves each connection on its own
// thread, and greets a `view` hello as a view connection, which dropViewConnections() ends (the
// backend's route ending, as a view host sees it).
#include <logos/qt/ui_view_client.hpp>
#include <logos/sdk/cbor.hpp>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <QByteArray>
#include <QString>

#include <atomic>
#include <cstdio>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fakeview {

namespace uv = logos::qt::uiview;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

inline Value t(std::string_view s) { return Value::text(s); }
inline Value u(std::uint64_t n) { return Value::uint(n); }

// A view instance's shell side: greets as `instance`, opens each file it is passed, closes on
// `close_file`. Each descriptor it gets is kept until the close, as the relay's.
class FakeViewInstance {
public:
    struct Opened {
        std::uint64_t id = 0;
        int fd = -1;
        bool write = false;
        int accessMode = -1;
        struct stat st{};
        std::uint64_t written = 0;  // the relay's own position: what it wrote
        bool failed = false;
        bool endKnown = true;       // false: answers file_closed as for a file closed long ago
    };

    explicit FakeViewInstance(std::string instance) : m_instance(std::move(instance)) {}
    ~FakeViewInstance()
    {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
        for (auto& c : m_conns)
            if (c.joinable()) c.join();
        if (m_listen >= 0) ::close(m_listen);
        for (auto& o : m_opened)
            if (o.fd >= 0) ::close(o.fd);
        ::unlink(m_path.c_str());
        ::rmdir(m_dir.c_str());
    }

    bool listen()
    {
        char dir[] = "/tmp/bcsvh-XXXXXX";
        if (!::mkdtemp(dir)) return false;
        m_dir = dir;
        m_path = m_dir + "/v.sock";
        m_listen = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un a{};
        a.sun_family = AF_UNIX;
        std::snprintf(a.sun_path, sizeof(a.sun_path), "%s", m_path.c_str());
        if (::bind(m_listen, reinterpret_cast<sockaddr*>(&a), sizeof(a)) != 0 || ::listen(m_listen, 4) != 0) return false;
        m_thread = std::thread([this] { run(); });
        return true;
    }

    QString path() const { return QString::fromStdString(m_path); }

    std::vector<Opened> opened()
    {
        std::lock_guard<std::mutex> l(m_mu);
        return m_opened;
    }
    std::vector<std::uint64_t> closed()
    {
        std::lock_guard<std::mutex> l(m_mu);
        return m_closed;
    }
    // Writes into an open write file, as the relay does for a download (`pwrite` at its own position).
    bool writeInto(std::uint64_t id, const QByteArray& bytes)
    {
        std::lock_guard<std::mutex> l(m_mu);
        for (auto& o : m_opened)
            if (o.id == id && o.fd >= 0) {
                const ssize_t n = ::pwrite(o.fd, bytes.constData(), bytes.size(), static_cast<off_t>(o.written));
                if (n > 0) o.written += static_cast<std::uint64_t>(n);
                return n == bytes.size();
            }
        return false;
    }
    // Planted ends for file_closed: a failed write, a length the file does not have, no end kept.
    void markFailed(std::uint64_t id) { change(id, [](Opened& o) { o.failed = true; }); }
    void claimWritten(std::uint64_t id, std::uint64_t n) { change(id, [n](Opened& o) { o.written = n; }); }
    void forgetEnd(std::uint64_t id) { change(id, [](Opened& o) { o.endKnown = false; }); }

    // Ends every view connection, as the relay does when the pair's backend stops.
    void dropViewConnections() { m_dropViews = true; }

    // Answers the next `n` hellos `error` with `code` (NOT_READY by default) and ends each of those
    // connections, as the relay does while a role is still taken after a close (logosd DAEMON.md §7c).
    void refuseHellos(int n, std::uint8_t code = 8)
    {
        std::lock_guard<std::mutex> l(m_mu);
        m_refuseHellos = n;
        m_refuseCode = code;
    }
    // Every hello received, refused or not.
    int hellos()
    {
        std::lock_guard<std::mutex> l(m_mu);
        return m_hellos;
    }

    // An instance that holds its answers (Q7): `file_opened` and `file_closed` wait until release().
    void hold()
    {
        std::lock_guard<std::mutex> l(m_mu);
        m_holding = true;
    }
    void release()
    {
        std::vector<std::pair<int, Value>> held;
        {
            std::lock_guard<std::mutex> l(m_mu);
            m_holding = false;
            held.swap(m_held);
        }
        for (auto& [fd, msg] : held) send(fd, std::move(msg));
    }

private:
    template <typename F>
    void change(std::uint64_t id, F f)
    {
        std::lock_guard<std::mutex> l(m_mu);
        for (auto& o : m_opened)
            if (o.id == id) f(o);
    }

    bool send(int fd, Value msg)
    {
        const auto body = logos::sdk::cbor::encode(
            Value::map({Entry{t("msg"), std::move(msg)}, Entry{t("protocol"), t(uv::kProtocol)}}));
        const auto bytes = uv::withLengthPrefix(body);
        std::lock_guard<std::mutex> l(m_sendMu);
        return ::write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size());
    }
    // A file answer, sent now or held (hold()).
    void answer(int fd, Value msg)
    {
        {
            std::lock_guard<std::mutex> l(m_mu);
            if (m_holding) {
                m_held.emplace_back(fd, std::move(msg));
                return;
            }
        }
        send(fd, std::move(msg));
    }

    void handle(int conn, const Value& msg, std::string& role)
    {
        const Value* op = msg.find("op");
        const std::string o = op && op->is(Kind::Text) ? std::string(op->text_view()) : std::string();
        const Value* req = msg.find("req_id");
        const std::uint64_t reqId = req ? req->arg() : 0;
        if (o == "hello") {
            const Value* r = msg.find("role");
            const std::string asked = r && r->is(Kind::Text) && r->text_view() == "view" ? "view" : "shell";
            bool refuse = false;
            std::uint8_t code = 0;
            {
                std::lock_guard<std::mutex> l(m_mu);
                ++m_hellos;
                if (m_refuseHellos > 0) {
                    --m_refuseHellos;
                    refuse = true;
                    code = m_refuseCode;
                }
            }
            if (refuse) {
                send(conn, Value::map({Entry{t("ev"), t("error")}, Entry{t("req_id"), u(0)}, Entry{t("code"), u(code)},
                                       Entry{t("message"), t("a " + asked + " connection is already open")}}));
                role = "refused";
                return;
            }
            role = asked;
            send(conn, Value::map({Entry{t("ev"), t("ready")}, Entry{t("role"), t(role)},
                                   Entry{t("targets"), Value::array({Value::map(
                                                           {Entry{t("name"), t("app_backend")},
                                                            Entry{t("contract_root"),
                                                                  Value::bytes(std::vector<std::uint8_t>(32, 7))}})})},
                                   Entry{t("instance"), t(m_instance)}}));
        } else if (o == "file") {
            Opened rec;
            {
                std::lock_guard<std::mutex> l(m_mu);
                rec.fd = m_fds.empty() ? -1 : m_fds.front();
                if (!m_fds.empty()) m_fds.pop_front();
                rec.id = m_next++;
            }
            rec.write = msg.find("write") != nullptr;
            if (rec.fd >= 0) {
                rec.accessMode = ::fcntl(rec.fd, F_GETFL) & O_ACCMODE;
                ::fstat(rec.fd, &rec.st);
            }
            {
                std::lock_guard<std::mutex> l(m_mu);
                m_opened.push_back(rec);
            }
            answer(conn, Value::map({Entry{t("ev"), t("file_opened")}, Entry{t("req_id"), u(reqId)},
                                     Entry{t("file_id"), u(rec.id)}, Entry{t("size"), u(rec.st.st_size)}}));
        } else if (o == "close_file") {
            const Value* id = msg.find("file_id");
            const std::uint64_t fileId = id ? id->arg() : 0;
            std::vector<Entry> answer{Entry{t("ev"), t("file_closed")}, Entry{t("req_id"), u(reqId)},
                                      Entry{t("file_id"), u(fileId)}};
            {
                std::lock_guard<std::mutex> l(m_mu);
                m_closed.push_back(fileId);
                for (auto& rec : m_opened)
                    if (rec.id == fileId) {
                        if (rec.fd >= 0) ::close(rec.fd);
                        rec.fd = -1;
                        // As the relay (G1051, W2): a write file's end, which it keeps after the close.
                        if (rec.write && rec.endKnown) {
                            answer.push_back(Entry{t("written"), u(rec.written)});
                            if (rec.failed) answer.push_back(Entry{t("failed"), Value::boolean(true)});
                        }
                    }
            }
            this->answer(conn, Value::map(std::move(answer)));
        }
    }

    void serve(int conn)
    {
        std::vector<std::uint8_t> rx;
        std::string role;
        while (!m_stop) {
            if (role == "view" && m_dropViews) return;
            if (role == "refused") return;
            pollfd p{conn, POLLIN, 0};
            if (::poll(&p, 1, 50) <= 0) continue;
            std::uint8_t buf[4096];
            alignas(cmsghdr) char ctrl[CMSG_SPACE(sizeof(int) * 4)];
            iovec iov{buf, sizeof(buf)};
            msghdr m{};
            m.msg_iov = &iov;
            m.msg_iovlen = 1;
            m.msg_control = ctrl;
            m.msg_controllen = sizeof(ctrl);
            const ssize_t n = ::recvmsg(conn, &m, 0);
            if (n <= 0) return;
            for (cmsghdr* c = CMSG_FIRSTHDR(&m); c; c = CMSG_NXTHDR(&m, c)) {
                if (c->cmsg_level != SOL_SOCKET || c->cmsg_type != SCM_RIGHTS) continue;
                const int count = static_cast<int>((c->cmsg_len - CMSG_LEN(0)) / sizeof(int));
                std::lock_guard<std::mutex> l(m_mu);
                for (int i = 0; i < count; ++i) {
                    int fd;
                    std::memcpy(&fd, CMSG_DATA(c) + i * sizeof(int), sizeof(int));
                    m_fds.push_back(fd);
                }
            }
            rx.insert(rx.end(), buf, buf + n);
            while (rx.size() >= 4) {
                const auto len = uv::decodeLengthPrefix(std::span<const std::uint8_t>(rx.data(), 4));
                if (!len || rx.size() < 4 + *len) break;
                std::vector<std::uint8_t> body(rx.begin() + 4, rx.begin() + 4 + *len);
                rx.erase(rx.begin(), rx.begin() + 4 + *len);
                auto dec = logos::sdk::cbor::decode(body);
                if (dec && dec->is(Kind::Map) && dec->find("msg")) handle(conn, *dec->find("msg"), role);
                if (role == "refused") return;
            }
        }
    }

    void run()
    {
        while (!m_stop) {
            pollfd p{m_listen, POLLIN, 0};
            if (::poll(&p, 1, 50) <= 0) continue;
            const int conn = ::accept(m_listen, nullptr, nullptr);
            if (conn < 0) continue;
            m_conns.emplace_back([this, conn] {
                serve(conn);
                ::close(conn);
            });
        }
    }

    std::string m_instance;
    std::string m_dir;
    std::string m_path;
    int m_listen = -1;
    std::thread m_thread;
    std::vector<std::thread> m_conns;  // run()'s own: joined after it
    std::atomic<bool> m_stop{false};
    std::atomic<bool> m_dropViews{false};
    int m_refuseHellos = 0;
    std::uint8_t m_refuseCode = 8;
    int m_hellos = 0;
    std::mutex m_mu;
    std::deque<int> m_fds;
    std::vector<Opened> m_opened;
    std::vector<std::uint64_t> m_closed;
    std::uint64_t m_next = 41;
    bool m_holding = false;
    std::vector<std::pair<int, Value>> m_held;
    std::mutex m_sendMu;
};

}  // namespace fakeview

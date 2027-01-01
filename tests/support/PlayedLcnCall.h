#pragma once
// An lcn_call that is played over `lcn_call.sock`: it stands for the Package Manager of a node without a shell's instance. Where
// descriptors go over a socket: not on Windows.

#include "PlayedLogosd.h"
#include "lcn/LcnCallClient.h"

#include <QByteArray>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QtLogging>

#include <poll.h>

namespace played {

// Answers `package list` and `call … list_packages` with one package once it `works`, and says before that that the provider is not
// there. An answer that is held is the one from when the question came.
class LcnCall {
public:
    explicit LcnCall(const QString& path) {
        m_listen = ::socket(AF_UNIX, SOCK_STREAM, 0);
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        const QByteArray p = QFile::encodeName(path);
        Q_ASSERT(m_listen >= 0 && std::size_t(p.size()) < sizeof(addr.sun_path));
        std::memcpy(addr.sun_path, p.constData(), std::size_t(p.size()));
        const bool listens = ::bind(m_listen, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0 &&
                             ::chmod(p.constData(), 0600) == 0 && ::listen(m_listen, 8) == 0;
        if (!listens) qFatal("lcn_call cannot be played");
        m_thread = std::thread([this]() {
            while (!m_ends) {
                pollfd ready{m_listen, POLLIN, 0};
                if (::poll(&ready, 1, 20) <= 0) continue;
                const int c = ::accept(m_listen, nullptr, nullptr);
                if (c < 0) return;
                serve(c);
                ::close(c);
            }
        });
    }
    ~LcnCall() {
        m_ends = true;
        letAnswer();
        m_thread.join();
        ::close(m_listen);
    }

    void hold() {
        std::lock_guard<std::mutex> lock(m_mu);
        m_held = true;
    }
    void letAnswer() {
        {
            std::lock_guard<std::mutex> lock(m_mu);
            m_held = false;
        }
        m_let.notify_all();
    }
    void setPackage(QByteArray name) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_package = std::move(name);
    }
    // The installed packages instead of that one, as the Package Manager's records have them (a JSON array), and the inspection of what the
    // catalogue offers, which lists nothing else. Without one no package can be inspected.
    void setInstalled(QByteArray records, QByteArray offered) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_installed = std::move(records);
        m_offered = std::move(offered);
    }
    // `package install` gives this record. Before, it gives none, and nothing is installed.
    void installs(QByteArray record) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_record = std::move(record);
    }
    void refusesRemovals(QByteArray code, QByteArray message) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_refusal = R"({"code":")" + code + R"(","message":")" + message + "\"}";
    }
    // The packages that were to be removed, each as "name version". Without a version nothing is.
    std::vector<std::string> removals() {
        std::lock_guard<std::mutex> lock(m_mu);
        return m_removals;
    }
    std::atomic<bool> works{false};
    std::atomic<bool> endsWithARemoval{false};   // it answers the next removal, and nothing after that
    std::atomic<int> lists{0}, catalogs{0};

private:
    static bool readAll(int fd, std::uint8_t* to, std::size_t n) {
        while (n > 0u) {
            const ssize_t got = ::read(fd, to, n);
            if (got <= 0) return false;
            to += got;
            n -= std::size_t(got);
        }
        return true;
    }
    static void reply(int fd, Value outcome) {
        const auto frame = logos::lcn::encodeFramedMessage(logos::sdk::cbor::encode(
            Value::map({field("outcome", std::move(outcome)), field("protocol", Value::text(logos::lcn::kCliProtocol))})));
        (void)!::write(fd, frame.data(), frame.size());
    }
    void serve(int c) {
        std::uint8_t head[4]{};
        iovec one{head, 1};   // the two pipes come with the first byte
        alignas(cmsghdr) char control[CMSG_SPACE(sizeof(int) * 8)]{};
        msghdr msg{};
        msg.msg_iov = &one;
        msg.msg_iovlen = 1;
        msg.msg_control = control;
        msg.msg_controllen = sizeof(control);
        if (::recvmsg(c, &msg, 0) != 1) return;
        std::vector<int> fds;
        for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
            if (cm->cmsg_level != SOL_SOCKET || cm->cmsg_type != SCM_RIGHTS) continue;
            fds.resize((cm->cmsg_len - CMSG_LEN(0)) / sizeof(int));
            std::memcpy(fds.data(), CMSG_DATA(cm), fds.size() * sizeof(int));
        }
        if (readAll(c, head + 1, 3)) {
            std::vector<std::uint8_t> body(logos::lcn::decodeFrameLength(head).value_or(0));
            if (readAll(c, body.data(), body.size())) {
                const auto message = logos::sdk::cbor::decode(body);
                const bool list = message->find("command")->find("op")->text_view() == "package";
                ++(list ? lists : catalogs);
                const Value* action = message->find("command")->find("action");
                const bool removes = list && action && action->text_view() == "remove";
                const bool inspects = list && action && action->text_view() == "inspect";
                const bool installs = list && action && action->text_view() == "install";
                bool now = works;
                reply(c, Value::map({field("status", Value::text("accepted"))}));
                QByteArray said = R"({"code":"PROVIDER_UNAVAILABLE","message":"no provider answers"})";
                {
                    std::unique_lock<std::mutex> lock(m_mu);
                    if (inspects) now = now && !m_offered.isEmpty();
                    if (removes) {
                        const auto word = [command = message->find("command")](const char* name) {
                            const Value* v = command->find(name);
                            return v ? std::string(v->text_view()) : std::string();
                        };
                        m_removals.push_back(word("package") + " " + word("version"));
                        now = now && !word("version").empty();
                        said = now ? R"({"result":{}})" : R"({"code":"INVALID_PARAMS","message":"package remove names a PACKAGE and its VERSION"})";
                        if (now && !m_refusal.isEmpty()) {
                            now = false;
                            said = m_refusal;
                        }
                        if (now && !m_installed.isEmpty()) {   // the next list is without it
                            QJsonArray rest;
                            for (const QJsonValue& r : QJsonDocument::fromJson(m_installed).array()) {
                                const QJsonObject id = r.toObject().value(QLatin1String("identity")).toObject();
                                if (id.value(QLatin1String("package")).toString().toStdString() != word("package") ||
                                    id.value(QLatin1String("version")).toString().toStdString() != word("version")) rest << r;
                            }
                            m_installed = QJsonDocument(rest).toJson(QJsonDocument::Compact);
                        }
                        if (now && endsWithARemoval) works = false;
                    }
                    if (removes) {   // said above
                    } else if (now && inspects) said = R"({"result":{"inspection":)" + m_offered + "}}";
                    else if (now && installs && !m_record.isEmpty()) said = R"({"result":{"installed":)" + m_record + "}}";
                    else if (now && !m_installed.isEmpty()) said = R"({"result":{"packages":)" + (list ? m_installed : QByteArray("[]")) + "}}";
                    else if (now) said = R"({"result":{"packages":[{"installType":"user","version":"1.0.0","name":")" + m_package + R"("}]}})";
                    m_let.wait(lock, [this] { return !m_held; });
                }
                if (!fds.empty()) (void)!::write(fds.front(), said.constData(), std::size_t(said.size()));
                for (int& fd : fds) ::close(std::exchange(fd, -1));
                reply(c, Value::map({field("exit", Value::uint(now ? 0u : 4u)), field("status", Value::text("done"))}));
            }
        }
        for (const int fd : fds)
            if (fd >= 0) ::close(fd);
    }

    int m_listen = -1;
    std::atomic<bool> m_ends{false};
    std::mutex m_mu;
    std::condition_variable m_let;
    bool m_held = false;
    std::vector<std::string> m_removals;
    QByteArray m_package = "kept_app", m_installed, m_offered, m_record, m_refusal;
    std::thread m_thread;
};

}  // namespace played

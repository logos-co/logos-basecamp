// srcdeps: lcn/ShellClient.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp
//
// The shell flags a call on either mark (QML surface design §3.9, S6; G1052): a call ShellClient makes
// to a method its target's contract marks sensitive, on the request or the response, carries
// `sensitive: true`; an unmarked method's, or one to a target with no contract here, does not. Run
// against a fake basecamp_shell on a socketpair that records each `call` frame.

#include "../app/lcn/ShellClient.h"
#include "../app/lcn/ViewPairs.h"

#include <logos/qt/ui_view_client.hpp>
#include <logos/sdk/cbor.hpp>

#include <QtTest/QtTest>

#include <poll.h>
#include <sys/socket.h>
#include <unistd.h>

#include <chrono>
#include <optional>
#include <thread>

namespace uv = logos::qt::uiview;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

Value t(std::string_view s) { return Value::text(s); }
Value u(std::uint64_t n) { return Value::uint(n); }

struct Peer {
    int fd = -1;
    std::vector<std::uint8_t> rx;
    ~Peer() {
        if (fd >= 0) ::close(fd);
    }
    bool send(Value msg) {
        const auto body = logos::sdk::cbor::encode(
            Value::map({Entry{t("msg"), std::move(msg)}, Entry{t("protocol"), t(uv::kProtocol)}}));
        const auto bytes = uv::withLengthPrefix(body);
        return ::write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size());
    }
    bool fill(std::size_t want) {
        while (rx.size() < want) {
            struct pollfd p {};
            p.fd = fd;
            p.events = POLLIN;
            if (::poll(&p, 1, 3000) <= 0) return false;
            std::uint8_t buf[4096];
            const ssize_t n = ::read(fd, buf, sizeof(buf));
            if (n <= 0) return false;
            rx.insert(rx.end(), buf, buf + n);
        }
        return true;
    }
    std::optional<Value> recv() {
        if (!fill(4)) return std::nullopt;
        const auto len = uv::decodeLengthPrefix(std::span<const std::uint8_t>(rx.data(), 4));
        if (!len || !fill(4 + *len)) return std::nullopt;
        std::vector<std::uint8_t> body(rx.begin() + 4, rx.begin() + 4 + *len);
        rx.erase(rx.begin(), rx.begin() + 4 + *len);
        auto dec = logos::sdk::cbor::decode(body);
        if (!dec || !dec->is(Kind::Map) || !dec->find("msg")) return std::nullopt;
        return *dec->find("msg");
    }
};

Value target(std::string_view name, std::uint8_t fill) {
    return Value::map({Entry{t("name"), t(name)},
                       Entry{t("contract_root"), Value::bytes(std::vector<std::uint8_t>(32, fill))}});
}

logos::qt::MethodDesc method(std::string bare, bool req, bool resp) {
    logos::qt::MethodDesc m;
    m.bare = bare;
    m.local_name = bare;
    m.sensitive_request = req;
    m.sensitive_response = resp;
    return m;
}

}  // namespace

class ShellClientMarksTest : public QObject {
    Q_OBJECT

private slots:
    void aCallIsFlaggedOnEitherMark() {
        int sv[2] = {-1, -1};
        QCOMPARE(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
        Peer peer;
        peer.fd = sv[1];
        QVERIFY(peer.send(Value::map({Entry{t("ev"), t("ready")}, Entry{t("role"), t("shell")},
                                      Entry{t("targets"), Value::array({target("package_manager", 1), target("intents", 2)})},
                                      Entry{t("instance"), t(logos::lcn::kShellInstance)}})));

        logos::lcn::ShellClient client;
        auto contract = std::make_shared<logos::qt::ContractDescription>();
        contract->methods.push_back(method("plain", false, false));
        contract->methods.push_back(method("secret_in", true, false));
        contract->methods.push_back(method("secret_out", false, true));
        client.setTargetContract(QStringLiteral("intents"), contract);
        QString err;
        QVERIFY2(client.adoptConnection(uv::Connection::adopt(sv[0], /*verifyPeer=*/false), 3000, &err), qPrintable(err));
        QVERIFY(peer.recv());  // hello

        QVERIFY(client.isMarked(QStringLiteral("intents"), QStringLiteral("secret_in")));
        QVERIFY(client.isMarked(QStringLiteral("intents"), QStringLiteral("secret_out")));
        QVERIFY(!client.isMarked(QStringLiteral("intents"), QStringLiteral("plain")));
        QVERIFY(!client.isMarked(QStringLiteral("package_manager"), QStringLiteral("secret_in")));

        // Each call, as the fake sees it: (method, sensitive flag).
        std::vector<std::pair<std::string, bool>> seen;
        std::thread shell([&] {
            for (int i = 0; i < 4; ++i) {
                auto call = peer.recv();
                if (!call) return;
                const Value* m = call->find("method");
                const Value* s = call->find("sensitive");
                seen.emplace_back(m && m->is(Kind::Text) ? std::string(m->text_view()) : std::string(),
                                  s && s->is(Kind::Bool) && s->as_bool());
                const Value* req = call->find("req_id");
                peer.send(Value::map({Entry{t("ev"), t("call_complete")}, Entry{t("req_id"), u(req ? req->arg() : 0)},
                                      Entry{t("code"), u(0)},
                                      Entry{t("payload_cbor"), Value::bytes(logos::sdk::cbor::encode(
                                                                   Value::map({Entry{t("ok"), Value::boolean(true)}})))}}));
            }
        });
        for (const char* m : {"plain", "secret_in", "secret_out"}) {
            const QVariantMap r = client.call(QStringLiteral("intents"), QString::fromLatin1(m), {}, 3000, &err);
            QVERIFY2(r.value(QStringLiteral("ok")).toBool(), qPrintable(err));
        }
        // A target with no contract here flags nothing.
        QVERIFY(client.call(QStringLiteral("package_manager"), QStringLiteral("secret_in"), {}, 3000, &err)
                    .value(QStringLiteral("ok"))
                    .toBool());
        shell.join();
        QCOMPARE(seen.size(), std::size_t{4});
        QCOMPARE(seen[0], (std::pair<std::string, bool>{"plain", false}));
        QCOMPARE(seen[1], (std::pair<std::string, bool>{"secret_in", true}));
        QCOMPARE(seen[2], (std::pair<std::string, bool>{"secret_out", true}));
        QCOMPARE(seen[3], (std::pair<std::string, bool>{"secret_in", false}));
        client.disconnect();
    }
};

QTEST_GUILESS_MAIN(ShellClientMarksTest)
#include "shell_client_marks_test.moc"

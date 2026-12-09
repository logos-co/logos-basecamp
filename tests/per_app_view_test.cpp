// srcdeps: lcn/ViewPairs.cpp lcn/LcnCallClient.cpp lcn/DaemonCtlClient.cpp
//
// The shell's side of per-app views ([G967 on]; tier5-plans/basecamp-per-app-plan.md §2.2–§2.6):
// the pair record and daemon-config `ui_views` it reads, and its client of `lcn_call.sock`
// (wire `logos-core-nim.cli.v1`), run against a fake `lcn_call` that checks the passed pipes.

#include "../app/lcn/LcnCallClient.h"
#include "../app/lcn/ViewPairs.h"

#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QJsonArray>
#include <QJsonDocument>
#include <QTemporaryDir>
#include <QtTest>

#include <atomic>
#include <cstring>
#include <thread>

#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace logos::lcn;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

// One `lcn.view_pair`; "-" leaves the view (or backend) out, as logosd does until it is created.
Value pairEntry(const std::string& pair, const std::string& app, const std::string& state,
                const std::string& view = {}, const std::string& socket = {}, const std::string& backend = {}) {
    std::vector<Entry> e{
        Entry{Value::text("app"), Value::text(app)},
        Entry{Value::text("commitment"), Value::bytes(std::vector<std::uint8_t>(32, 0x5a))},
        Entry{Value::text("pair"), Value::text(pair)},
        Entry{Value::text("socket"), Value::text(socket.empty() ? "v" + pair : socket)},
        Entry{Value::text("state"), Value::text(state)},
    };
    if (backend != "-") e.push_back(Entry{Value::text("backend"), Value::text(backend.empty() ? app + "_" + pair : backend)});
    if (view != "-") e.push_back(Entry{Value::text("view"), Value::text(view.empty() ? "logos_view_" + pair : view)});
    return Value::map(std::move(e));
}

std::vector<std::uint8_t> pairsDoc(std::vector<Value> entries, const char* format = kViewPairsFormat) {
    return logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("format"), Value::text(format)},
        Entry{Value::text("pairs"), Value::array(std::move(entries))},
        Entry{Value::text("revision"), Value::uint(4)},
    }));
}

QString textAt(const Value& m, std::string_view key) {
    const Value* v = m.find(key);
    if (!v || !v->is(Kind::Text)) return {};
    return QString::fromStdString(std::string(v->text_view()));
}

bool writeAll(int fd, const void* data, std::size_t len) {
    const auto* p = static_cast<const std::uint8_t*>(data);
    while (len > 0) {
        const ssize_t n = ::write(fd, p, len);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<std::size_t>(n);
    }
    return true;
}

bool readAll(int fd, void* data, std::size_t len) {
    auto* p = static_cast<std::uint8_t*>(data);
    while (len > 0) {
        const ssize_t n = ::read(fd, p, len);
        if (n <= 0) return false;
        p += n;
        len -= static_cast<std::size_t>(n);
    }
    return true;
}

bool sendReply(int fd, Value outcome) {
    const auto body = logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("outcome"), std::move(outcome)},
        Entry{Value::text("protocol"), Value::text(kCliProtocol)},
    }));
    const std::uint32_t len = static_cast<std::uint32_t>(body.size());
    const std::uint8_t hdr[4] = {std::uint8_t(len >> 24), std::uint8_t(len >> 16), std::uint8_t(len >> 8),
                                 std::uint8_t(len)};
    return writeAll(fd, hdr, 4) && writeAll(fd, body.data(), body.size());
}

// A one-connection `lcn_call`: takes the command with its two pipes, answers `accepted`, writes
// `stdoutText` to the stdout pipe and `stderrText` to the stderr pipe, then `done{exit}`.
struct FakeLcnCall {
    QString path;
    int listenFd = -1;
    std::thread thread;
    // What it saw.
    std::atomic<int> fdsReceived{0};
    Value command;
    QString output;
    std::vector<QString> fdNames;

    bool start(const QString& socketPath) {
        path = socketPath;
        listenFd = ::socket(AF_UNIX, SOCK_STREAM, 0);
        if (listenFd < 0) return false;
        sockaddr_un addr{};
        addr.sun_family = AF_UNIX;
        const QByteArray p = QFile::encodeName(path);
        if (static_cast<std::size_t>(p.size()) >= sizeof(addr.sun_path)) return false;
        std::memcpy(addr.sun_path, p.constData(), static_cast<std::size_t>(p.size()));
        if (::bind(listenFd, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) return false;
        return ::listen(listenFd, 1) == 0;
    }

    void serve(QByteArray stdoutText, QByteArray stderrText, int exitCode) {
        thread = std::thread([this, stdoutText, stderrText, exitCode]() {
            const int c = ::accept(listenFd, nullptr, nullptr);
            if (c < 0) return;
            std::uint8_t hdr[4];
            iovec iov{hdr, 4};
            char control[CMSG_SPACE(sizeof(int) * 8)] = {};
            msghdr msg{};
            msg.msg_iov = &iov;
            msg.msg_iovlen = 1;
            msg.msg_control = control;
            msg.msg_controllen = sizeof(control);
            // The descriptors arrive with the first byte; read just it, then the rest.
            iov.iov_len = 1;
            if (::recvmsg(c, &msg, 0) != 1) {
                ::close(c);
                return;
            }
            std::vector<int> fds;
            for (cmsghdr* cm = CMSG_FIRSTHDR(&msg); cm; cm = CMSG_NXTHDR(&msg, cm)) {
                if (cm->cmsg_level == SOL_SOCKET && cm->cmsg_type == SCM_RIGHTS) {
                    const std::size_t n = (cm->cmsg_len - CMSG_LEN(0)) / sizeof(int);
                    for (std::size_t i = 0; i < n; ++i) {
                        int fd = -1;
                        std::memcpy(&fd, CMSG_DATA(cm) + i * sizeof(int), sizeof(int));
                        fds.push_back(fd);
                    }
                }
            }
            fdsReceived = static_cast<int>(fds.size());
            if (!readAll(c, hdr + 1, 3)) {
                ::close(c);
                return;
            }
            const std::uint32_t len =
                (std::uint32_t(hdr[0]) << 24) | (std::uint32_t(hdr[1]) << 16) | (std::uint32_t(hdr[2]) << 8) | hdr[3];
            std::vector<std::uint8_t> body(len);
            if (!readAll(c, body.data(), len)) {
                ::close(c);
                return;
            }
            auto dec = logos::sdk::cbor::decode(body);
            if (dec && dec->is(Kind::Map)) {
                if (const Value* cmd = dec->find("command")) command = *cmd;
                output = textAt(*dec, "output");
                if (const Value* f = dec->find("fds"); f && f->is(Kind::Array)) {
                    for (const Value& x : f->items())
                        fdNames.push_back(x.is(Kind::Text) ? QString::fromStdString(std::string(x.text_view())) : QString());
                }
            }
            sendReply(c, Value::map({Entry{Value::text("status"), Value::text("accepted")}}));
            if (fds.size() >= 2) {
                writeAll(fds[0], stdoutText.constData(), static_cast<std::size_t>(stdoutText.size()));
                writeAll(fds[1], stderrText.constData(), static_cast<std::size_t>(stderrText.size()));
            }
            for (int fd : fds) ::close(fd);
            sendReply(c, Value::map({
                             Entry{Value::text("exit"), Value::uint(static_cast<std::uint64_t>(exitCode))},
                             Entry{Value::text("status"), Value::text("done")},
                         }));
            ::close(c);
        });
    }

    ~FakeLcnCall() {
        if (thread.joinable()) thread.join();
        if (listenFd >= 0) ::close(listenFd);
    }
};

}  // namespace

class PerAppViewTest : public QObject {
    Q_OBJECT
private slots:
    void pairRecordKeepsWellFormedEntries()
    {
        QStringList dropped;
        QString err;
        const auto pairs = parseViewPairs(
            pairsDoc({
                pairEntry("0a1b2c3d", "wallet_ui", "ready"),
                // Being created: no view instance yet.
                pairEntry("11111111", "chat_ui", "creating", "-"),
                // The view is the backend itself.
                pairEntry("22222222", "notes_ui", "ready", "notes_ui_22222222"),
                // Two entries name one view instance: both go.
                pairEntry("88888888", "song_ui", "ready", "view_x"),
                pairEntry("99999999", "film_ui", "ready", "view_x"),
                // The view's id is the Runtime's, not derived from the pair.
                pairEntry("abcdef01", "todo_ui", "ready", "basecamp_view_7"),
                // The socket names another pair.
                pairEntry("44444444", "maps_ui", "ready", {}, "v55555555"),
                // Not a pair id.
                pairEntry("XYZ", "bad_ui", "ready"),
                // Ready without its backend.
                pairEntry("66666666", "mail_ui", "ready", {}, {}, "-"),
                // A state logosd never writes.
                pairEntry("77777777", "docs_ui", "paused"),
            }),
            &err, &dropped);
        QVERIFY2(pairs.has_value(), qPrintable(err));
        QCOMPARE(pairs->size(), std::size_t(3));
        QCOMPARE(pairs->at(0).app, QStringLiteral("wallet_ui"));
        QCOMPARE(pairs->at(0).backend, QStringLiteral("wallet_ui_0a1b2c3d"));
        QCOMPARE(pairs->at(0).view, QStringLiteral("logos_view_0a1b2c3d"));
        QCOMPARE(pairs->at(0).socket, QStringLiteral("v0a1b2c3d"));
        QCOMPARE(pairs->at(0).commitment.size(), 32);
        QVERIFY(pairs->at(0).ready());
        QVERIFY(!pairs->at(1).ready());
        QVERIFY(pairs->at(1).view.isEmpty());
        QCOMPARE(pairs->at(2).app, QStringLiteral("todo_ui"));
        QCOMPARE(pairs->at(2).view, QStringLiteral("basecamp_view_7"));
        QCOMPARE(dropped, QStringList({QStringLiteral("22222222"), QStringLiteral("44444444"), QStringLiteral("XYZ"),
                                       QStringLiteral("66666666"), QStringLiteral("77777777"),
                                       QStringLiteral("88888888"), QStringLiteral("99999999")}));

        QCOMPARE(viewSocketPath(QStringLiteral("/s/run"), pairs->at(0)), QStringLiteral("/s/run/views/v0a1b2c3d.sock"));
    }

    void pairRecordRefusesOtherDocuments()
    {
        QString err;
        // Only logosd's record, by its format: not a bare list, not another format.
        QVERIFY(!parseViewPairs(logos::sdk::cbor::encode(Value::array({pairEntry("0a1b2c3d", "wallet_ui", "ready")})),
                                &err)
                     .has_value());
        QVERIFY(!parseViewPairs(pairsDoc({}, "logos-core-nim.view-pairs.v2"), &err).has_value());
        const auto empty = parseViewPairs(pairsDoc({}), &err);
        QVERIFY(empty.has_value() && empty->empty());

        QVERIFY(!parseViewPairs(logos::sdk::cbor::encode(Value::text("pairs")), &err).has_value());
        QVERIFY(!err.isEmpty());
        const std::vector<std::uint8_t> junk{0xff, 0x00};
        QVERIFY(!parseViewPairs(junk).has_value());
    }

    void readyPairIsUniquePerApp()
    {
        const auto pairs = parseViewPairs(pairsDoc({
            pairEntry("0a1b2c3d", "wallet_ui", "ready"),
            pairEntry("0a1b2c3e", "wallet_ui", "removing"),
            pairEntry("11111111", "chat_ui", "ready"),
            pairEntry("11111112", "chat_ui", "ready"),
        }));
        QVERIFY(pairs.has_value());
        QString err;
        const auto wallet = readyPairFor(*pairs, QStringLiteral("wallet_ui"), &err);
        QVERIFY(wallet.has_value());
        QCOMPARE(wallet->pair, QStringLiteral("0a1b2c3d"));
        // Two ready pairs for one app: refused, never a guess.
        QVERIFY(!readyPairFor(*pairs, QStringLiteral("chat_ui"), &err).has_value());
        QVERIFY(err.contains(QStringLiteral("more than one")));
        QVERIFY(!readyPairFor(*pairs, QStringLiteral("maps_ui"), &err).has_value());
        QVERIFY(err.contains(QStringLiteral("no view pairing")));
    }

    void pairRecordFileAbsentIsEmpty()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QString err;
        const auto none = readViewPairs(dir.path(), &err);
        QVERIFY(none.has_value());
        QVERIFY(none->empty());

        QVERIFY(QDir(dir.path()).mkpath(QStringLiteral("state")));
        QFile f(QDir(dir.path()).filePath(QLatin1String(kViewPairsFile)));
        QVERIFY(f.open(QIODevice::WriteOnly));
        const auto doc = pairsDoc({pairEntry("0a1b2c3d", "wallet_ui", "ready")});
        f.write(reinterpret_cast<const char*>(doc.data()), static_cast<qint64>(doc.size()));
        f.close();
        const auto one = readViewPairs(dir.path(), &err);
        QVERIFY2(one.has_value(), qPrintable(err));
        QCOMPARE(one->size(), std::size_t(1));
    }

    void uiViewsSettingsFromDaemonConfig()
    {
        const auto cfg = logos::sdk::cbor::encode(Value::map({
            Entry{Value::text("ui_views"),
                  Value::map({
                      Entry{Value::text("in_process"),
                            Value::array({Value::text("app_manager_ui"), Value::text("wallet_ui")})},
                      Entry{Value::text("socket_dir"), Value::text("/run/user/1000/lcn")},
                      Entry{Value::text("system_packages"), Value::array({Value::text("wallet_ui")})},
                  })},
        }));
        QString err;
        const auto s = parseUiViews(cfg, &err);
        QVERIFY2(s.has_value(), qPrintable(err));
        QVERIFY(s->present);
        QCOMPARE(s->inProcess, QStringList({QStringLiteral("app_manager_ui"), QStringLiteral("wallet_ui")}));
        QCOMPARE(s->systemPackages, QStringList({QStringLiteral("wallet_ui")}));
        QCOMPARE(s->socketDir, QStringLiteral("/run/user/1000/lcn"));

        // No section: no views, and nothing may open in the shell's process.
        const auto none = parseUiViews(logos::sdk::cbor::encode(Value::map({})));
        QVERIFY(none.has_value());
        QVERIFY(!none->present);
        QVERIFY(none->inProcess.isEmpty());
    }

    void cliMessageNamesPipesAndJsonOutput()
    {
        const auto body = encodeCliMessage(cliDescribeCommand(QStringLiteral("wallet"), QStringLiteral("wallet_0a1b")),
                                           5000);
        auto dec = logos::sdk::cbor::decode(body);
        QVERIFY(dec.has_value());
        // Deterministic: re-encoding gives the same bytes.
        QCOMPARE(logos::sdk::cbor::encode(*dec), body);
        QCOMPARE(textAt(*dec, "protocol"), QString::fromLatin1(kCliProtocol));
        QCOMPARE(textAt(*dec, "output"), QStringLiteral("json"));
        const Value* fds = dec->find("fds");
        QVERIFY(fds && fds->is(Kind::Array) && fds->items().size() == 2);
        const Value* cmd = dec->find("command");
        QVERIFY(cmd);
        QCOMPARE(textAt(*cmd, "op"), QStringLiteral("describe"));
        const Value* prov = cmd->find("provider");
        QVERIFY(prov);
        QCOMPARE(textAt(*prov, "module"), QStringLiteral("wallet"));
        QCOMPARE(textAt(*prov, "instance"), QStringLiteral("wallet_0a1b"));
        // The instance is left out when it is the module's own.
        QVERIFY(!cliProvider(QStringLiteral("authority"), QStringLiteral("authority")).find("instance"));
    }

    void cliCommandsCarryTheirFields()
    {
        QJsonObject req;
        req.insert(QStringLiteral("n"), 3);
        const Value call = cliCallCommand(QStringLiteral("m"), {}, QStringLiteral("get"), req);
        QCOMPARE(textAt(call, "op"), QStringLiteral("call"));
        QCOMPARE(textAt(call, "method"), QStringLiteral("get"));
        QCOMPARE(textAt(call, "json"), QStringLiteral("{\"n\":3}"));
        QVERIFY(!cliCallCommand(QStringLiteral("m"), {}, QStringLiteral("get"), {}).find("json"));

        const Value revoke = cliGrantRevokeCommand(QStringLiteral("g-1"));
        QCOMPARE(textAt(revoke, "op"), QStringLiteral("grant"));
        QCOMPARE(textAt(revoke, "action"), QStringLiteral("revoke"));
        QCOMPARE(textAt(revoke, "grant_id"), QStringLiteral("g-1"));

        const Value remove = cliPackageCommand(QStringLiteral("remove"), QStringLiteral("wallet_ui"), QStringLiteral("1.2.0"));
        QCOMPARE(textAt(remove, "op"), QStringLiteral("package"));
        QCOMPARE(textAt(remove, "action"), QStringLiteral("remove"));
        QCOMPARE(textAt(remove, "package"), QStringLiteral("wallet_ui"));
        QCOMPARE(textAt(remove, "version"), QStringLiteral("1.2.0"));
    }

    void cliRepliesDecode()
    {
        const auto enc = [](Value outcome, const char* protocol = kCliProtocol) {
            return logos::sdk::cbor::encode(Value::map({
                Entry{Value::text("outcome"), std::move(outcome)},
                Entry{Value::text("protocol"), Value::text(protocol)},
            }));
        };
        auto done = decodeCliReply(enc(Value::map({
            Entry{Value::text("exit"), Value::uint(3)},
            Entry{Value::text("status"), Value::text("done")},
        })));
        QVERIFY(done.has_value());
        QCOMPARE(done->status, QStringLiteral("done"));
        QCOMPARE(done->exit, 3);

        auto refused = decodeCliReply(enc(Value::map({
            Entry{Value::text("message"), Value::text("one command at a time")},
            Entry{Value::text("reason"), Value::text("busy")},
            Entry{Value::text("status"), Value::text("refused")},
        })));
        QVERIFY(refused.has_value());
        QCOMPARE(refused->reason, QStringLiteral("busy"));

        QString err;
        QVERIFY(!decodeCliReply(enc(Value::map({Entry{Value::text("status"), Value::text("done")}})), &err));
        QVERIFY(!decodeCliReply(enc(Value::map({Entry{Value::text("status"), Value::text("accepted")}}), "other.v1"), &err));
    }

    void cliEnvelopeIsTheLastStatusObject()
    {
        const auto whole = parseCliEnvelope("{\"status\":\"ok\",\"result\":{\"a\":1}}\n");
        QVERIFY(whole.has_value());
        QCOMPARE(whole->value(QStringLiteral("status")).toString(), QStringLiteral("ok"));
        const auto lines = parseCliEnvelope("notice: starting\n{\"x\":1}\n{\"status\":\"error\",\"code\":\"E\"}\n");
        QVERIFY(lines.has_value());
        QCOMPARE(lines->value(QStringLiteral("code")).toString(), QStringLiteral("E"));
        QVERIFY(!parseCliEnvelope("not json").has_value());
    }

    void variantsBecomeCliJson()
    {
        QVariantMap m;
        m.insert(QStringLiteral("bytes"), QByteArray::fromHex("00ff"));
        m.insert(QStringLiteral("whole"), 7.0);
        m.insert(QStringLiteral("big"), QVariant::fromValue<qulonglong>(1ull << 40));
        m.insert(QStringLiteral("absent"), QVariant());
        m.insert(QStringLiteral("list"), QVariantList{QByteArray::fromHex("01"), true});
        const QJsonObject o = variantMapToCliJson(m);
        QCOMPARE(o.value(QStringLiteral("bytes")).toString(), QStringLiteral("00ff"));
        QVERIFY(o.value(QStringLiteral("whole")).isDouble());
        QCOMPARE(QJsonDocument(QJsonObject{{QStringLiteral("w"), o.value(QStringLiteral("whole"))}}).toJson(QJsonDocument::Compact),
                 QByteArray("{\"w\":7}"));
        QCOMPARE(o.value(QStringLiteral("big")).toInteger(), qint64(1) << 40);
        QVERIFY(!o.contains(QStringLiteral("absent")));
        QCOMPARE(o.value(QStringLiteral("list")).toArray().at(0).toString(), QStringLiteral("01"));
    }

    void cliClientPassesPipesAndReadsTheEnvelope()
    {
        // A short directory: sun_path holds ~104 bytes.
        QTemporaryDir dir(QStringLiteral("/tmp/pavt-XXXXXX"));
        QVERIFY(dir.isValid());
        FakeLcnCall fake;
        QVERIFY(fake.start(QDir(dir.path()).filePath(QStringLiteral("lcn_call.sock"))));
        fake.serve("{\"status\":\"ok\",\"result\":{\"grants\":[]}}\n", "", 0);

        LcnCallClient client(fake.path);
        const LcnCallResult r = client.run(cliDescribeCommand(QStringLiteral("authority")), 10000);
        fake.thread.join();
        QVERIFY2(r.ok(), qPrintable(r.failureText()));
        QCOMPARE(fake.fdsReceived.load(), 2);
        QCOMPARE(fake.output, QStringLiteral("json"));
        QCOMPARE(fake.fdNames, std::vector<QString>({QStringLiteral("stdout"), QStringLiteral("stderr")}));
        QCOMPARE(textAt(fake.command, "op"), QStringLiteral("describe"));
        QVERIFY(r.result().toObject().value(QStringLiteral("grants")).isArray());
    }

    void cliClientReportsAFailedCommand()
    {
        QTemporaryDir dir(QStringLiteral("/tmp/pavt-XXXXXX"));
        QVERIFY(dir.isValid());
        FakeLcnCall fake;
        QVERIFY(fake.start(QDir(dir.path()).filePath(QStringLiteral("lcn_call.sock"))));
        fake.serve("{\"status\":\"error\",\"code\":\"NOT_FOUND\",\"message\":\"no such grant\"}\n", "", 4);

        LcnCallClient client(fake.path);
        const LcnCallResult r = client.run(cliGrantRevokeCommand(QStringLiteral("g-404")), 10000);
        fake.thread.join();
        QVERIFY(r.transportOk);
        QVERIFY(!r.ok());
        QCOMPARE(r.exit, 4);
        QCOMPARE(r.failureText(), QStringLiteral("NOT_FOUND: no such grant"));
    }

    void cliClientActivatesWhenTheSocketIsAbsent()
    {
        QTemporaryDir dir(QStringLiteral("/tmp/pavt-XXXXXX"));
        QVERIFY(dir.isValid());
        const QString path = QDir(dir.path()).filePath(QStringLiteral("lcn_call.sock"));
        FakeLcnCall fake;
        int activations = 0;
        LcnCallClient client(path);
        // The activator brings lcn_call up, as the logosctl instance's start_module would.
        client.setActivator([&](int, QString*) {
            ++activations;
            if (!fake.start(path)) return false;
            fake.serve("{\"status\":\"ok\",\"result\":{}}\n", "", 0);
            return true;
        });
        const LcnCallResult r = client.run(cliPackageCommand(QStringLiteral("list")), 10000);
        if (fake.thread.joinable()) fake.thread.join();
        QCOMPARE(activations, 1);
        QVERIFY2(r.ok(), qPrintable(r.failureText()));

        // With no activator, an absent socket is an error, not a hang.
        LcnCallClient bare(QDir(dir.path()).filePath(QStringLiteral("absent.sock")));
        const LcnCallResult none = bare.run(cliPackageCommand(QStringLiteral("list")), 2000);
        QVERIFY(!none.transportOk);
        QVERIFY(!none.failureText().isEmpty());
    }
};

QTEST_GUILESS_MAIN(PerAppViewTest)
#include "per_app_view_test.moc"

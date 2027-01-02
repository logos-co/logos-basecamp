// srcdeps: lcn/ViewPairs.cpp lcn/LcnCallClient.cpp lcn/DaemonCtlClient.cpp lcn/BuiltInPairs.cpp
//
// The shell's side of per-app views ([G967 on], G980; tier5-plans/basecamp-per-app-plan.md §2.2–§2.6):
// logosd's `view-pairs` answer and daemon-config `ui_views` it reads, and its clients of
// `logosctl.sock` (`view-pairs`) and `lcn_call.sock` (wire `logos-core-nim.cli.v1`), run against
// fakes that check what was sent.

#include "../app/lcn/BuiltInPairs.h"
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
#include <optional>
#include <cstring>
#include <thread>

#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

using namespace logos::lcn;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

namespace {

// One entry of logosd's `view-pairs` answer; "-" leaves the view (or backend) out, as logosd does
// until it is created. Instance ids are the Runtime's (`m-…`), never derived from the pair.
Value pairEntry(const std::string& pair, const std::string& app, const std::string& state,
                const std::string& view = {}, const std::string& socket = {}, const std::string& backend = {},
                std::optional<bool> usable = true, const std::string& reason = {}) {
    std::vector<Entry> e{
        Entry{Value::text("app"), Value::text(app)},
        Entry{Value::text("pair"), Value::text(pair)},
        Entry{Value::text("socket"), Value::text(socket.empty() ? "/s/run/views/v" + pair + ".sock" : socket)},
        Entry{Value::text("state"), Value::text(state)},
    };
    if (backend != "-") e.push_back(Entry{Value::text("backend"), Value::text(backend.empty() ? "m-b" + pair : backend)});
    if (view != "-") e.push_back(Entry{Value::text("view"), Value::text(view.empty() ? "m-v" + pair : view)});
    if (usable) e.push_back(Entry{Value::text("usable"), Value::boolean(*usable)});
    if (!reason.empty()) e.push_back(Entry{Value::text("reason"), Value::text(reason)});
    return Value::map(std::move(e));
}

std::vector<std::uint8_t> pairsAnswer(std::vector<Value> entries, std::vector<std::string> inProcess = {}) {
    std::vector<Value> apps;
    for (const auto& a : inProcess) apps.push_back(Value::text(a));
    return logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("in_process"), Value::array(std::move(apps))},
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

// A one-connection logosctl.sock: reads one ctl command and answers `outcome`.
struct FakeCtl {
    QString path;
    int listenFd = -1;
    std::thread thread;
    Value command;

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

    void serve(Value outcome) {
        thread = std::thread([this, outcome = std::move(outcome)]() mutable {
            const int c = ::accept(listenFd, nullptr, nullptr);
            if (c < 0) return;
            std::uint8_t hdr[4];
            if (readAll(c, hdr, 4)) {
                const std::uint32_t len = (std::uint32_t(hdr[0]) << 24) | (std::uint32_t(hdr[1]) << 16) |
                                          (std::uint32_t(hdr[2]) << 8) | hdr[3];
                std::vector<std::uint8_t> body(len);
                if (readAll(c, body.data(), len)) {
                    if (auto dec = logos::sdk::cbor::decode(body); dec && dec->is(Kind::Map)) {
                        if (const Value* cmd = dec->find("command")) command = *cmd;
                    }
                    const auto reply = logos::sdk::cbor::encode(Value::map({
                        Entry{Value::text("outcome"), std::move(outcome)},
                        Entry{Value::text("protocol"), Value::text(kCtlProtocol)},
                    }));
                    const std::uint32_t n = static_cast<std::uint32_t>(reply.size());
                    const std::uint8_t rh[4] = {std::uint8_t(n >> 24), std::uint8_t(n >> 16), std::uint8_t(n >> 8),
                                                std::uint8_t(n)};
                    (void)(writeAll(c, rh, 4) && writeAll(c, reply.data(), reply.size()));
                }
            }
            ::close(c);
        });
    }

    // N2: answers each connection, in turn, with the next of `outcomes`; it stops at the last, or when
    // the fake goes.
    std::atomic<int> served{0};
    std::atomic<bool> stopping{false};
    void serveEach(std::vector<Value> outcomes) {
        thread = std::thread([this, outcomes = std::move(outcomes)]() mutable {
            for (Value& outcome : outcomes) {
                pollfd p{listenFd, POLLIN, 0};
                while (!stopping && ::poll(&p, 1, 50) <= 0) {}
                if (stopping) return;
                const int c = ::accept(listenFd, nullptr, nullptr);
                if (c < 0) return;
                std::uint8_t hdr[4];
                if (readAll(c, hdr, 4)) {
                    const std::uint32_t len = (std::uint32_t(hdr[0]) << 24) | (std::uint32_t(hdr[1]) << 16) |
                                              (std::uint32_t(hdr[2]) << 8) | hdr[3];
                    std::vector<std::uint8_t> body(len);
                    if (readAll(c, body.data(), len)) {
                        const auto reply = logos::sdk::cbor::encode(Value::map({
                            Entry{Value::text("outcome"), std::move(outcome)},
                            Entry{Value::text("protocol"), Value::text(kCtlProtocol)},
                        }));
                        const std::uint32_t n = static_cast<std::uint32_t>(reply.size());
                        const std::uint8_t rh[4] = {std::uint8_t(n >> 24), std::uint8_t(n >> 16),
                                                    std::uint8_t(n >> 8), std::uint8_t(n)};
                        (void)(writeAll(c, rh, 4) && writeAll(c, reply.data(), reply.size()));
                    }
                }
                ::close(c);
                ++served;
            }
        });
    }

    ~FakeCtl() {
        stopping = true;
        if (thread.joinable()) thread.join();
        if (listenFd >= 0) ::close(listenFd);
    }
};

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

    void serve(QByteArray stdoutText, QByteArray stderrText, int exitCode, int busyFirst = 0) {
        thread = std::thread([this, stdoutText, stderrText, exitCode, busyFirst]() {
            for (int i = 0; i < busyFirst; ++i) {
                const int c = ::accept(listenFd, nullptr, nullptr);
                char some[4096];
                (void)!::recv(c, some, sizeof some, 0);
                sendReply(c, Value::map({Entry{Value::text("status"), Value::text("refused")}, Entry{Value::text("reason"), Value::text("busy")}}));
                while (::recv(c, some, sizeof some, 0) > 0) {}
                ::close(c);
            }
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
    void viewPairsKeepWellFormedEntries()
    {
        QStringList dropped;
        QString err;
        const auto snap = parseViewPairsResult(
            pairsAnswer(
                {
                    pairEntry("0a1b2c3d", "wallet_ui", "ready"),
                    // Being created: no view instance yet.
                    pairEntry("11111111", "chat_ui", "creating", "-"),
                    // The view is the backend itself.
                    pairEntry("22222222", "notes_ui", "ready", "m-b22222222"),
                    // Two entries name one view instance: both go.
                    pairEntry("88888888", "song_ui", "ready", "view_x"),
                    pairEntry("99999999", "film_ui", "ready", "view_x"),
                    // The view's id is whatever the Runtime gave it.
                    pairEntry("abcdef01", "todo_ui", "ready", "basecamp_view_7"),
                    // The socket names another pair.
                    pairEntry("44444444", "maps_ui", "ready", {}, "/s/run/views/v55555555.sock"),
                    // Not a pair id.
                    pairEntry("XYZ", "bad_ui", "ready"),
                    // Ready without its backend.
                    pairEntry("66666666", "mail_ui", "ready", {}, {}, "-"),
                    // A state logosd never writes.
                    pairEntry("77777777", "docs_ui", "paused"),
                    // A socket that is not an absolute path.
                    pairEntry("33333333", "talk_ui", "ready", {}, "run/views/v33333333.sock"),
                    // No word on whether it is usable.
                    pairEntry("55555555", "news_ui", "ready", {}, {}, {}, std::nullopt),
                    // Ready, but logosd could not provision the view at its start.
                    pairEntry("0b0b0b0b", "keys_ui", "ready", {}, {}, {}, false, "its host still held the lock"),
                },
                {"app_manager_ui", "wallet_ui"}),
            &err, &dropped);
        QVERIFY2(snap.has_value(), qPrintable(err));
        QCOMPARE(snap->revision, std::uint64_t(4));
        QCOMPARE(snap->inProcess, QStringList({QStringLiteral("app_manager_ui"), QStringLiteral("wallet_ui")}));
        const auto& pairs = snap->pairs;
        QCOMPARE(pairs.size(), std::size_t(4));
        QCOMPARE(pairs.at(0).app, QStringLiteral("wallet_ui"));
        QCOMPARE(pairs.at(0).backend, QStringLiteral("m-b0a1b2c3d"));
        QCOMPARE(pairs.at(0).view, QStringLiteral("m-v0a1b2c3d"));
        QCOMPARE(pairs.at(0).socket, QStringLiteral("/s/run/views/v0a1b2c3d.sock"));
        QVERIFY(pairs.at(0).available());
        QVERIFY(!pairs.at(1).ready());
        QVERIFY(pairs.at(1).view.isEmpty());
        QCOMPARE(pairs.at(2).app, QStringLiteral("todo_ui"));
        QCOMPARE(pairs.at(2).view, QStringLiteral("basecamp_view_7"));
        QCOMPARE(pairs.at(3).app, QStringLiteral("keys_ui"));
        QVERIFY(pairs.at(3).ready() && !pairs.at(3).available());
        QCOMPARE(pairs.at(3).reason, QStringLiteral("its host still held the lock"));
        QCOMPARE(dropped, QStringList({QStringLiteral("22222222"), QStringLiteral("44444444"), QStringLiteral("XYZ"),
                                       QStringLiteral("66666666"), QStringLiteral("77777777"),
                                       QStringLiteral("33333333"), QStringLiteral("55555555"),
                                       QStringLiteral("88888888"), QStringLiteral("99999999")}));
    }

    void viewPairsRefuseOtherAnswers()
    {
        QString err;
        // Only logosd's answer: not a bare list, not a map without its revision.
        QVERIFY(!parseViewPairsResult(logos::sdk::cbor::encode(Value::array({pairEntry("0a1b2c3d", "wallet_ui", "ready")})),
                                      &err)
                     .has_value());
        QVERIFY(!parseViewPairsResult(logos::sdk::cbor::encode(Value::map({
                                          Entry{Value::text("pairs"), Value::array({})},
                                      })),
                                      &err)
                     .has_value());
        const auto empty = parseViewPairsResult(pairsAnswer({}), &err);
        QVERIFY(empty.has_value() && empty->pairs.empty() && empty->inProcess.isEmpty());

        QVERIFY(!parseViewPairsResult(logos::sdk::cbor::encode(Value::text("pairs")), &err).has_value());
        QVERIFY(!err.isEmpty());
        const std::vector<std::uint8_t> junk{0xff, 0x00};
        QVERIFY(!parseViewPairsResult(junk).has_value());
    }

    void readyPairIsUniquePerApp()
    {
        const auto snap = parseViewPairsResult(pairsAnswer({
            pairEntry("0a1b2c3d", "wallet_ui", "ready"),
            pairEntry("0a1b2c3e", "wallet_ui", "removing"),
            pairEntry("11111111", "chat_ui", "ready"),
            pairEntry("11111112", "chat_ui", "ready"),
            pairEntry("0b0b0b0b", "keys_ui", "ready", {}, {}, {}, false, "its host still held the lock"),
            pairEntry("0c0c0c0c", "docs_ui", "creating", "-"),
            pairEntry("0d0d0d0d", "film_ui", "removing"),
            pairEntry("0e0e0e0e", "song_ui", "ready", {}, {}, {}, false, "no"),
            pairEntry("0e0e0e0f", "song_ui", "ready"),
        }));
        QVERIFY(snap.has_value());
        const auto& pairs = snap->pairs;
        QString err;
        const auto wallet = readyPairFor(pairs, QStringLiteral("wallet_ui"), &err);
        QVERIFY(wallet.has_value());
        QCOMPARE(wallet->pair, QStringLiteral("0a1b2c3d"));
        // Two ready pairs for one app: refused, never a guess.
        QVERIFY(!readyPairFor(pairs, QStringLiteral("chat_ui"), &err).has_value());
        QVERIFY(err.contains(QStringLiteral("more than one")));
        QVERIFY(!readyPairFor(pairs, QStringLiteral("maps_ui"), &err).has_value());
        QVERIFY(err.contains(QStringLiteral("no view pairing")));
        // Not usable: unavailable, with logosd's reason.
        QVERIFY(!readyPairFor(pairs, QStringLiteral("keys_ui"), &err).has_value());
        QCOMPARE(err, QStringLiteral("keys_ui's view is unavailable: its host still held the lock"));
        QVERIFY(!readyPairFor(pairs, QStringLiteral("docs_ui"), &err).has_value());
        QVERIFY(err.contains(QStringLiteral("still being installed")));
        QVERIFY(!readyPairFor(pairs, QStringLiteral("film_ui"), &err).has_value());
        QVERIFY(err.contains(QStringLiteral("being removed")));
        // The usable one of two ready pairs is the app's.
        const auto song = readyPairFor(pairs, QStringLiteral("song_ui"), &err);
        QVERIFY(song.has_value());
        QCOMPARE(song->pair, QStringLiteral("0e0e0e0f"));
    }

    void viewPairsComeFromLogosdsControlSocket()
    {
        QTemporaryDir dir(QStringLiteral("/tmp/pavt-XXXXXX"));
        QVERIFY(dir.isValid());
        FakeCtl fake;
        QVERIFY(fake.start(QDir(dir.path()).filePath(QStringLiteral("logosctl.sock"))));
        fake.serve(Value::map({
            Entry{Value::text("result"), Value::bytes(pairsAnswer({pairEntry("0a1b2c3d", "wallet_ui", "ready")},
                                                                  {"wallet_ui"}))},
            Entry{Value::text("status"), Value::text("ok")},
        }));
        DaemonCtlClient ctl(fake.path.toStdString());
        CtlViewPairSource source(ctl);
        QString err;
        const auto snap = source.snapshot(&err);
        fake.thread.join();
        QVERIFY2(snap.has_value(), qPrintable(err));
        QCOMPARE(textAt(fake.command, "op"), QStringLiteral("view-pairs"));
        QCOMPARE(snap->pairs.size(), std::size_t(1));
        QCOMPARE(snap->inProcess, QStringList({QStringLiteral("wallet_ui")}));

        // A logosd without the command, or not connected: no pairs, and the shell says why.
        CtlReply refused;
        refused.is_refused = true;
        refused.error_reason = "unknown-op";
        QVERIFY(!viewPairsFromCtlReply(refused, &err).has_value());
        QCOMPARE(err, QStringLiteral("logosd did not answer view-pairs: unknown-op"));
        DaemonCtlClient unbound;
        QVERIFY(!CtlViewPairSource(unbound).snapshot(&err).has_value());
        QCOMPARE(err, QStringLiteral("Not connected to a node"));
    }

    // [G1548] logosd had no worker free, and read nothing: each command is sent again, one that changes something too. What it says
    // otherwise, or a connection that ends, is the answer. The window's own thread does not wait.
    void aBusyNodeIsAskedAgain_data()
    {
        QTest::addColumn<QString>("says");   // and then that it is done
        QTest::addColumn<bool>("onTheWindowsThread");
        QTest::addColumn<int>("asked");
        QTest::newRow("busy, and then free") << QStringLiteral("busy") << false << 3;
        QTest::newRow("on the window's thread") << QStringLiteral("busy") << true << 1;
        QTest::newRow("it ends") << QStringLiteral("closing") << false << 1;
    }
    void aBusyNodeIsAskedAgain()
    {
        QFETCH(const QString, says);
        QFETCH(const bool, onTheWindowsThread);
        QFETCH(const int, asked);
        QTemporaryDir dir(QStringLiteral("/tmp/pavt-XXXXXX"));
        QVERIFY(dir.isValid());
        const Value no = Value::map({Entry{Value::text("status"), Value::text("refused")}, Entry{Value::text("reason"), Value::text(says.toStdString())}});
        const Value yes = Value::map({Entry{Value::text("status"), Value::text("ok")}, Entry{Value::text("result"), Value::bytes(logos::sdk::cbor::encode(Value::map({})))}});
        FakeCtl fake;
        QVERIFY(fake.start(QDir(dir.path()).filePath(QStringLiteral("a.sock"))));
        fake.serveEach({no, no, yes});
        CtlReply reply;
        std::thread([&] {
            if (onTheWindowsThread) neverWaitHere();
            reply = DaemonCtlClient(fake.path.toStdString()).clearPackagePin("a_module");
        }).join();
        fake.stopping = true;
        fake.thread.join();
        QCOMPARE(fake.served.load(), asked);
        QCOMPARE(reply.ok, asked == 3);
        if (!reply.ok) QCOMPARE(QString::fromStdString(reply.error_reason), says);
    }

    // The same for a reading, and busy to the end it fails, saying so.
    void aBusyNodeIsAskedAgainWithinTheRead()
    {
        QTemporaryDir dir(QStringLiteral("/tmp/pavt-XXXXXX"));
        QVERIFY(dir.isValid());
        const Value busy = Value::map({Entry{Value::text("status"), Value::text("refused")},
                                       Entry{Value::text("reason"), Value::text("busy")}});
        const Value good = Value::map({
            Entry{Value::text("result"), Value::bytes(pairsAnswer({pairEntry("0a1b2c3d", "wallet_ui", "ready")}, {}))},
            Entry{Value::text("status"), Value::text("ok")},
        });
        {
            FakeCtl fake;
            QVERIFY(fake.start(QDir(dir.path()).filePath(QStringLiteral("a.sock"))));
            fake.serveEach({busy, busy, good});
            DaemonCtlClient ctl(fake.path.toStdString());
            QString err;
            const auto snap = CtlViewPairSource(ctl).snapshot(&err);
            fake.stopping = true;
            fake.thread.join();
            QVERIFY2(snap.has_value(), qPrintable(err));
            QCOMPARE(fake.served.load(), 3);
            QCOMPARE(snap->pairs.size(), std::size_t(1));
        }
        {
            FakeCtl fake;
            QVERIFY(fake.start(QDir(dir.path()).filePath(QStringLiteral("b.sock"))));
            fake.serveEach(std::vector<Value>(20, busy));
            DaemonCtlClient ctl(fake.path.toStdString());
            QString err;
            QElapsedTimer t;
            t.start();
            const auto snap = CtlViewPairSource(ctl, 1000).snapshot(&err);
            const qint64 took = t.elapsed();
            // The fake counts a reply after it has sent it: done with it first, or the count can be
            // one short of the asks.
            fake.stopping = true;
            fake.thread.join();
            QVERIFY(!snap.has_value());
            QCOMPARE(err, QStringLiteral("logosd did not answer view-pairs: ") + QLatin1String(kStillBusy));
            QVERIFY2(fake.served.load() >= 3 && took < 1500, qPrintable(QStringLiteral("%1 asks in %2 ms")
                                                                          .arg(fake.served.load()).arg(took)));
        }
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
        QCOMPARE(s->systemPackages, QStringList({QStringLiteral("wallet_ui")}));
        QCOMPARE(s->socketDir, QStringLiteral("/run/user/1000/lcn"));

        // No section: no views (and so nothing opens in the shell's process: in_process is logosd's
        // to report, in `view-pairs`).
        const auto none = parseUiViews(logos::sdk::cbor::encode(Value::map({})));
        QVERIFY(none.has_value());
        QVERIFY(!none->present);
    }

    // G984: a built-in app's pair carries `configured: true`; logosd reports it ready, with both
    // instances. A marker that is not a bool, or on a pair that is not ready, drops the entry.
    void viewPairsReadTheConfiguredMarker()
    {
        auto withMarker = [](Value entry, Value marker) {
            std::vector<Entry> es = entry.entries();
            es.push_back(Entry{Value::text("configured"), std::move(marker)});
            return Value::map(std::move(es));
        };
        QStringList dropped;
        QString err;
        const auto snap = parseViewPairsResult(
            pairsAnswer({
                withMarker(pairEntry("0c0c0c0c", "package_manager_ui", "ready", "m-v1", {}, "package_manager_ui_backend"),
                           Value::boolean(true)),
                pairEntry("0d0d0d0d", "wallet_ui", "ready"),
                withMarker(pairEntry("0e0e0e0e", "notes_ui", "ready"), Value::boolean(false)),
                withMarker(pairEntry("0f0f0f0f", "app_manager_ui", "ready"), Value::text("yes")),
                withMarker(pairEntry("10101010", "film_ui", "creating", "-"), Value::boolean(true)),
            }),
            &err, &dropped);
        QVERIFY2(snap.has_value(), qPrintable(err));
        QCOMPARE(snap->pairs.size(), std::size_t(3));
        QVERIFY(snap->pairs.at(0).configured);
        QCOMPARE(snap->pairs.at(0).backend, QStringLiteral("package_manager_ui_backend"));
        QVERIFY(snap->pairs.at(0).available());
        QVERIFY(!snap->pairs.at(1).configured);
        QVERIFY(!snap->pairs.at(2).configured);
        QCOMPARE(dropped, QStringList({QStringLiteral("0f0f0f0f"), QStringLiteral("10101010")}));
    }

    // Q-C (a), G982, G984, G1064 (view-host confinement plan §2.6): a view host whose confinement
    // passed the gate takes any app; before that, only an app the operator stated (listed in-process,
    // or a configured pair); a host that cannot confine (probe below the floor) counts as no host,
    // and then only a listed app opens, in the shell's process.
    void viewOpeningFollowsTheOperator()
    {
        struct Case { bool built; int abi; bool gate, listed, configured, allowed, inHost; };
        const Case cases[] = {
            {true, 8, true, false, false, true, true},     // confined, gate passed: any app
            {true, 4, false, false, false, false, false},  // confined, before the gate, not stated: refused
            {true, 3, false, true, false, true, true},     // before the gate, listed: in the view host
            {true, 8, false, false, true, true, true},     // before the gate, configured pair: in the view host
            {true, 2, false, false, true, false, false},   // below the floor: no host; configured alone: refused
            {true, 0, false, true, false, true, false},    // no Landlock: no host; listed: in-process
            {true, 2, true, false, false, false, false},   // a gate without a host opens nothing
            {false, 8, false, true, true, true, false},    // no host binary (macOS): listed: in-process
            {false, 0, false, false, true, false, false},  // no host, configured but not listed: refused
            {false, 0, false, false, false, false, false},
        };
        for (const Case& c : cases) {
            const ViewOpening o = decideViewOpening(ViewHostFacts{c.built, c.abi, c.gate}, c.listed, c.configured);
            QCOMPARE(o.allowed, c.allowed);
            QCOMPARE(o.processHost, c.inHost);
        }
    }

    // Fable's ruling on A3: the refusal names the mark and what it gives. Planted control: the words
    // are about this app, so the check is not passing on a constant.
    void theRefusalSaysWhatTheMarkGives()
    {
        const QString m = viewNotOpenedMessage(QStringLiteral("chat_ui"));
        QVERIFY2(m.contains(QStringLiteral("its screens are not confined: they can do what you can, such as read and "
                                           "write your files, start programs and reach the network.")),
                 qPrintable(m));
        QVERIFY(m.contains(QStringLiteral("ui_views.in_process")));
        QVERIFY(m.startsWith(QStringLiteral("chat_ui was not opened")));
        QVERIFY(!viewNotOpenedMessage(QStringLiteral("storage_ui")).contains(QStringLiteral("chat_ui")));
        QVERIFY2(!m.contains(QStringLiteral("sandboxed")), qPrintable(m));
    }

    // basecamp-fixes on G1050: the shell reads view-pairs, then loads the app's files. A removal and a
    // new install between the two show once the view has loaded. Planted control: the same record, or
    // a change to another app only, keeps the view.
    void anOpeningIsCheckedAgainOnceTheViewHasLoaded()
    {
        auto pair = [](const char* id, const char* app, const char* backend, const char* view) {
            ViewPair p;
            p.pair = QString::fromLatin1(id);
            p.app = QString::fromLatin1(app);
            p.backend = QString::fromLatin1(backend);
            p.view = QString::fromLatin1(view);
            p.state = QStringLiteral("ready");
            p.usable = true;
            return p;
        };
        ViewPairsSnapshot before;
        before.revision = 7;
        before.inProcess = {QStringLiteral("chat_ui")};
        before.pairs = {pair("0000000a", "chat_ui", "b1", "v1"), pair("0000000b", "storage_ui", "b2", "v2")};
        const QString app = QStringLiteral("chat_ui");

        QVERIFY(openingStillHolds(before, before, app).isEmpty());
        ViewPairsSnapshot other = before;  // another app installed: the revision moves, chat_ui's facts do not
        other.revision = 8;
        other.pairs.push_back(pair("0000000c", "openmetrics_ui", "b3", "v3"));
        QVERIFY(openingStillHolds(before, other, app).isEmpty());

        ViewPairsSnapshot reinstalled = before;  // removed, then another package of the same name
        reinstalled.revision = 9;
        reinstalled.pairs[0] = pair("0000000d", "chat_ui", "b4", "v4");
        const QString why = openingStillHolds(before, reinstalled, app);
        QVERIFY2(why.contains(QStringLiteral("installed again")), qPrintable(why));

        ViewPairsSnapshot gone = before;
        gone.revision = 9;
        gone.pairs.erase(gone.pairs.begin());
        QVERIFY(!openingStillHolds(before, gone, app).isEmpty());

        ViewPairsSnapshot unmarked = before;
        unmarked.revision = 9;
        unmarked.inProcess.clear();
        QVERIFY(openingStillHolds(before, unmarked, app).contains(QStringLiteral("mark")));

        ViewPairsSnapshot appeared = before;  // no pair when it opened, one now
        appeared.pairs.erase(appeared.pairs.begin());
        ViewPairsSnapshot appearedAfter = before;
        appearedAfter.revision = 9;
        QVERIFY(!openingStillHolds(appeared, appearedAfter, app).isEmpty());
    }

    // Re-check open views (Fable, 2026-12-10): each open view keeps what it was opened on; a later
    // view-pairs read names the ones whose opening no longer holds, in words for an open view.
    // Planted control: a change to another app, or the same revision, closes nothing; a closed view
    // is not checked.
    void anOpenViewIsClosedWhenItsPairChanges()
    {
        auto pair = [](const char* id, const char* app, const char* backend, const char* view) {
            ViewPair p;
            p.pair = QString::fromLatin1(id);
            p.app = QString::fromLatin1(app);
            p.backend = QString::fromLatin1(backend);
            p.view = QString::fromLatin1(view);
            p.state = QStringLiteral("ready");
            p.usable = true;
            return p;
        };
        ViewPairsSnapshot on;
        on.revision = 3;
        on.pairs = {pair("0000000a", "chat_ui", "b1", "v1"), pair("0000000b", "storage_ui", "b2", "v2")};
        OpenViewDecisions open;
        QVERIFY(open.empty());
        open.opened(QStringLiteral("chat_ui"), on);
        open.opened(QStringLiteral("storage_ui"), on);
        QVERIFY(open.isOpen(QStringLiteral("chat_ui")));

        QVERIFY(open.noLongerHolding(on).empty());
        ViewPairsSnapshot other = on;  // another app installed
        other.revision = 4;
        other.pairs.push_back(pair("0000000c", "openmetrics_ui", "b3", "v3"));
        QVERIFY(open.noLongerHolding(other).empty());

        ViewPairsSnapshot reinstalled = other;  // chat_ui removed and installed again
        reinstalled.revision = 6;
        reinstalled.pairs[0] = pair("0000000d", "chat_ui", "b4", "v4");
        const auto gone = open.noLongerHolding(reinstalled);
        QCOMPARE(gone.size(), std::size_t(1));
        QCOMPARE(gone[0].first, QStringLiteral("chat_ui"));
        QCOMPARE(gone[0].second, QStringLiteral("chat_ui was removed or installed again while it was open."));

        open.closed(QStringLiteral("chat_ui"));
        QVERIFY(!open.isOpen(QStringLiteral("chat_ui")));
        QVERIFY(open.noLongerHolding(reinstalled).empty());
        open.closed(QStringLiteral("storage_ui"));
        QVERIFY(open.empty());
    }

    // Q9 (Fable's step-1 review): a re-check that cannot read view-pairs. The open views close only
    // after kFailedReadsToClose failures in a row, the first of them kFailingToCloseMs old, with why; a
    // good read starts the count again. Planted controls: fewer failures over a long time, or many in a
    // short one, close nothing; with no view open nothing is counted. N1 (Fable's Q3/Q9 addendum): after
    // an hour with no read (a machine asleep), failures a few seconds apart close nothing (planted
    // control: counted from an hour back, as from the last good read before N1, both close at the third).
    void openViewsCloseAfterReadsFailInARow()
    {
        ViewPairsSnapshot on;
        on.revision = 3;
        OpenViewDecisions open;
        constexpr int n = OpenViewDecisions::kFailedReadsToClose;
        constexpr qint64 window = OpenViewDecisions::kFailingToCloseMs;
        static_assert(n >= 2);

        // No view open: failures are not counted.
        for (int i = 0; i < 2 * n; ++i) QVERIFY(open.readFailed(window * (i + 1), QStringLiteral("down")).empty());

        open.opened(QStringLiteral("chat_ui"), on);
        open.opened(QStringLiteral("storage_ui"), on);
        open.readSucceeded();
        // Many failures in a short time: the window is not passed.
        for (int i = 0; i < 3 * n; ++i) QVERIFY(open.readFailed(1000 + 100 * (i + 1), QStringLiteral("down")).empty());
        // N1: a good read, then an hour with no read at all, then failures 3 s apart: not 30 s of failing.
        open.readSucceeded();
        const qint64 woke = 3600 * 1000;
        for (int i = 0; i < 3 * n && 3000 * i < window; ++i)
            QVERIFY2(open.readFailed(woke + 3000 * i, QStringLiteral("down")).empty(), qPrintable(QString::number(i)));
        // A good read starts it again; then fewer than n failures over a long time.
        open.readSucceeded();
        for (int i = 1; i < n; ++i) QVERIFY(open.readFailed(5000 + i * window, QStringLiteral("down")).empty());
        // The n-th, the first now past the window: both views, with why.
        const auto gone = open.readFailed(5000 + n * window, QStringLiteral("logosd did not answer view-pairs: timeout"));
        QCOMPARE(gone.size(), std::size_t(2));
        QCOMPARE(gone[0].first, QStringLiteral("chat_ui"));
        QCOMPARE(gone[1].first, QStringLiteral("storage_ui"));
        QCOMPARE(gone[0].second,
                 QStringLiteral("Logos Basecamp could not check that chat_ui is still the app it opened, %1 times in "
                                "%2 s: logosd did not answer view-pairs: timeout")
                     .arg(n)
                     .arg((n - 1) * window / 1000));
        // The caller closes them (PluginLoader::viewClosed); none is left to count.
        open.closed(QStringLiteral("chat_ui"));
        open.closed(QStringLiteral("storage_ui"));
        QVERIFY(open.readFailed(5000 + (n + 1) * window, QStringLiteral("down")).empty());
    }

    // N1 across a sleep (Fable's note on the rest of basecamp-ui's work; planning, 2026-12-10). On a
    // clock that counts sleep, one failed read before an hour's sleep and two after are three failures
    // with the first an hour old. A failed read more than kFailingToCloseMs after the one before it
    // starts the run again: nothing closes on waking, and the run that starts then closes the view once
    // it is kFailingToCloseMs old. Planted control (no new run): the second failure after waking closes
    // the view.
    void aFailedReadLongAfterTheOneBeforeStartsTheRunAgain()
    {
        ViewPairsSnapshot on;
        on.revision = 3;
        OpenViewDecisions open;
        constexpr int n = OpenViewDecisions::kFailedReadsToClose;
        constexpr qint64 window = OpenViewDecisions::kFailingToCloseMs;
        static_assert(n <= 11);  // the run below has 11 failures when its window is passed
        open.opened(QStringLiteral("chat_ui"), on);
        open.readSucceeded();

        QVERIFY(open.readFailed(10000, QStringLiteral("down")).empty());  // before the sleep
        const qint64 woke = 10000 + 3600 * 1000;
        // Failures 3 s apart from waking: none closes until the run that started on waking is 30 s old.
        for (int k = 0; 3000 * k < window; ++k)
            QVERIFY2(open.readFailed(woke + 3000 * k, QStringLiteral("down")).empty(),
                     qPrintable(QStringLiteral("closed at failure %1 after waking").arg(k + 1)));
        const auto gone = open.readFailed(woke + window, QStringLiteral("down"));
        QCOMPARE(gone.size(), std::size_t(1));
        QCOMPARE(gone[0].second,
                 QStringLiteral("Logos Basecamp could not check that chat_ui is still the app it opened, "
                                "%1 times in %2 s: down")
                     .arg(window / 3000 + 1)
                     .arg(window / 1000));
    }

    // G1050 (basecamp-fixes): managed mode marks a built-in app in `in_process` only when the bundle
    // completed its pair; logosd refuses an `in_process` name that is no built-in app. Planted
    // control: with both pairs, both are marked, once each, after what the operator listed.
    void managedModeMarksOnlyBuiltInsWithAPair()
    {
        BuiltInAppSpec pm;
        pm.app = QStringLiteral("package_manager_ui");
        const QStringList apps{QStringLiteral("app_manager_ui"), QStringLiteral("package_manager_ui")};
        QCOMPARE(markBuiltInsInProcess({pm}, apps, {}), QStringList{QStringLiteral("package_manager_ui")});
        QCOMPARE(markBuiltInsInProcess({}, apps, {}), QStringList{});

        BuiltInAppSpec am;
        am.app = QStringLiteral("app_manager_ui");
        QCOMPARE(markBuiltInsInProcess({pm, am}, apps, {QStringLiteral("package_manager_ui")}),
                 (QStringList{QStringLiteral("package_manager_ui"), QStringLiteral("app_manager_ui")}));
    }

    // G984: what managed mode writes for the built-in apps: the backends' `modules` entries, the
    // pairs in `ui_views.builtin_apps` and the Package Manager's readers.
    void builtInPairsInTheManagedConfig()
    {
        BuiltInAppSpec pm;
        pm.app = QStringLiteral("package_manager_ui");
        pm.backend = QStringLiteral("package_manager_ui_backend");
        pm.libPath = QStringLiteral("/b/lib/logos-core/libpackage_manager_ui_backend.so");
        pm.libHash.assign(32, 0xAB);
        pm.contractRoot.fill(0x11);
        BuiltInAppSpec am = pm;
        am.app = QStringLiteral("app_manager_ui");
        am.backend = QStringLiteral("app_manager_ui_backend");
        am.libPath = QStringLiteral("/b/lib/logos-core/libapp_manager_ui_backend.so");
        am.contractRoot.fill(0x22);

        const Value mod = builtInBackendModule(pm);
        QCOMPARE(mod.entries().size(), std::size_t(4));  // implementation, instance, module, primary_contract
        QCOMPARE(textAt(mod, "instance"), QStringLiteral("package_manager_ui_backend"));
        const Value* pc = mod.find("primary_contract");
        QVERIFY(pc && pc->is(Kind::Map));
        const Value* pcRoot = pc->find("schema_root");
        QVERIFY(pcRoot && pcRoot->is(Kind::Bytes) && pcRoot->data().size() == 32 && pcRoot->data()[0] == 0x11);
        QCOMPARE(textAt(mod, "module"), QStringLiteral("package_manager_ui_backend"));
        QVERIFY(!mod.find("configuration") && !mod.find("state_assignment") && !mod.find("permissions"));
        const Value* impl = mod.find("implementation");
        QVERIFY(impl && impl->is(Kind::Map));
        QCOMPARE(textAt(*impl, "strategy"), QStringLiteral("hosted_dynamic"));
        QCOMPARE(textAt(*impl, "placement"), QStringLiteral("process"));
        const Value* art = impl->find("artifact");
        QVERIFY(art && art->is(Kind::Map));
        QCOMPARE(textAt(*art, "id"), QStringLiteral("package_manager_ui_backend"));
        QCOMPARE(textAt(*art, "local_path"), pm.libPath);
        QCOMPARE(textAt(*art, "hash_suite"), QStringLiteral("logos.hash-suite.blake3-256"));
        const Value* hash = art->find("hash");
        QVERIFY(hash && hash->is(Kind::Bytes) && hash->data().size() == 32 && hash->data()[0] == 0xAB);

        // G1048: when the bundle carries a configuration declaration, builtInBackendModule writes
        // both `configuration` and `provisioned_configuration` pointing `intents` at the intents instance.
        BuiltInAppSpec pmConfigured = pm;
        pmConfigured.configDecl = {0xa0};
        const Value modCfg = builtInBackendModule(pmConfigured);
        QCOMPARE(modCfg.entries().size(), std::size_t(6));
        const Value* declVal = modCfg.find("configuration");
        QVERIFY(declVal && declVal->is(Kind::Bytes)
                && std::vector<std::uint8_t>(declVal->data().begin(), declVal->data().end()) == pmConfigured.configDecl);
        const Value* provVal = modCfg.find("provisioned_configuration");
        QVERIFY(provVal && provVal->is(Kind::Bytes));
        auto decodedProv = logos::sdk::cbor::decode(provVal->data());
        QVERIFY(decodedProv && decodedProv->is(Kind::Map));
        QCOMPARE(textAt(*decodedProv, "intents"), QStringLiteral("intents"));

        const Value list = builtInAppsList({pm, am});
        QVERIFY(list.is(Kind::Array));
        QCOMPARE(list.items().size(), std::size_t(2));
        const Value& first = list.items().at(0);  // ordered by app
        QCOMPARE(first.entries().size(), std::size_t(3));  // app, backend, contract_root: nothing else
        QCOMPARE(textAt(first, "app"), QStringLiteral("app_manager_ui"));
        QCOMPARE(textAt(first, "backend"), QStringLiteral("app_manager_ui_backend"));
        const Value* root = first.find("contract_root");
        QVERIFY(root && root->is(Kind::Bytes) && root->data().size() == 32 && root->data()[0] == 0x22);
        QCOMPARE(textAt(list.items().at(1), "app"), QStringLiteral("package_manager_ui"));

        const Value readers = packageManagerReaders({pm, am});
        QStringList names;
        for (const Value& r : readers.items()) names << QString::fromStdString(std::string(r.text_view()));
        QCOMPARE(names, QStringList({QStringLiteral("app_manager_ui_backend"), QStringLiteral("basecamp_shell"),
                                     QStringLiteral("lcn_call"), QStringLiteral("package_manager_ui_backend")}));

        // G985: intents_module's settings, `intents_config.config`: the shell's relay instance
        // presents, and the built-in backends ask the confirmations.
        const Value intents = intentsConfiguration({pm, am});
        QCOMPARE(intents.entries().size(), std::size_t(3));
        QCOMPARE(textAt(intents, "presenter"), QStringLiteral("basecamp_shell"));
        const Value* req = intents.find("confirm_requesters");
        QVERIFY(req && req->is(Kind::Array));
        QStringList requesters;
        for (const Value& r : req->items()) requesters << QString::fromStdString(std::string(r.text_view()));
        QCOMPARE(requesters, QStringList({QStringLiteral("app_manager_ui_backend"),
                                          QStringLiteral("package_manager_ui_backend")}));
        // basecamp.apps.launch is App Manager's backend's alone, and only when App Manager is configured.
        const Value* restricted = intents.find("restricted_intents");
        QVERIFY(restricted && restricted->is(Kind::Array) && restricted->items().size() == 1);
        const Value& launch = restricted->items().at(0);
        QCOMPARE(textAt(launch, "intent"), QStringLiteral("basecamp.apps.launch"));
        const Value* launchers = launch.find("requesters");
        QVERIFY(launchers && launchers->items().size() == 1);
        QCOMPARE(QString::fromStdString(std::string(launchers->items().at(0).text_view())),
                 QStringLiteral("app_manager_ui_backend"));
        QVERIFY(!intentsConfiguration({pm}).find("restricted_intents"));
        // Fable's smaller point on 70b4d0a: a built-in app that does not install (a third one, Wallet)
        // is no confirmation requester. Planted control: App Manager and Package Manager are, above.
        BuiltInAppSpec wallet = pm;
        wallet.app = QStringLiteral("wallet_ui");
        wallet.backend = QStringLiteral("wallet_ui_backend");
        const Value three = intentsConfiguration({pm, am, wallet});
        QStringList threeRequesters;
        for (const Value& r : three.find("confirm_requesters")->items())
            threeRequesters << QString::fromStdString(std::string(r.text_view()));
        QCOMPARE(threeRequesters, QStringList({QStringLiteral("app_manager_ui_backend"),
                                               QStringLiteral("package_manager_ui_backend")}));
        const Value walletOnly = intentsConfiguration({wallet});
        QVERIFY(walletOnly.find("confirm_requesters")->items().empty());
        const Value none = intentsConfiguration({});
        QVERIFY(none.find("confirm_requesters") && none.find("confirm_requesters")->items().empty());
        QVERIFY(!none.find("restricted_intents"));
    }

    // A built-in app the bundle does not complete gets no pair.
    // G985: intents_module's description (its package's lcnbd and root): basecamp_shell's
    // `ui_views.intents` and the built-in backends' intents rules, every root from it.
    void intentsTargetAndRulesFromTheModulesDescription()
    {
        auto root = [](std::uint8_t b) { return std::vector<std::uint8_t>(32, b); };
        auto decl = [&](const char* kind, const std::string& name, std::uint8_t b) {
            return Value::map({Entry{Value::text("kind"), Value::text(kind)},
                               Entry{Value::text("name"), Value::text(name)},
                               Entry{Value::text("subtree"), Value::bytes(root(b))}});
        };
        auto describe = [&](std::vector<Value> decls, const char* format = "logos-binding-description") {
            std::vector<Value> docs;
            // An imported document first: the primary is found by its `place`, not its position.
            docs.push_back(Value::map({Entry{Value::text("place"), Value::text("import")},
                                       Entry{Value::text("namespace"), Value::text("intents")},
                                       Entry{Value::text("root"), Value::bytes(root(0xee))},
                                       Entry{Value::text("declarations"),
                                             Value::array({decl("method", "intents.register_presenter", 0xe1)})}}));
            docs.push_back(Value::map({Entry{Value::text("place"), Value::text("primary")},
                                       Entry{Value::text("namespace"), Value::text("intents")},
                                       Entry{Value::text("root"), Value::bytes(root(0xc0))},
                                       Entry{Value::text("declarations"), Value::array(std::move(decls))}}));
            return logos::sdk::cbor::encode(Value::map({Entry{Value::text("format"), Value::text(format)},
                                                        Entry{Value::text("version"), Value::uint(1)},
                                                        Entry{Value::text("documents"), Value::array(std::move(docs))}}));
        };
        auto full = [&]() {
            return std::vector<Value>{
                decl("method", "intents.respond_intent", 0x03),      decl("method", "intents.register_presenter", 0x01),
                decl("method", "intents.list_pending_intents", 0x02), decl("method-request", "intents.invoke_intent_request", 0x50),
                decl("method", "intents.invoke_intent", 0x26),        decl("method", "intents.confirm_install", 0x21),
                decl("method", "intents.confirm_upgrade", 0x22),      decl("method", "intents.confirm_uninstall", 0x23),
                decl("method", "intents.get_intent_result", 0x24),    decl("method", "intents.cancel_intent", 0x25),
                decl("method", "intents.register_handler", 0x30),
                decl("event", "intents.intent_resolved_event", 0x12), decl("event", "intents.intent_requested_event", 0x11),
            };
        };
        const QString rootHex = QString::fromLatin1(QByteArray(32, char(0xc0)).toHex()) + QLatin1Char('\n');
        QString why;
        const auto d = readIntentsDescription(describe(full()), rootHex, &why);
        QVERIFY2(d.has_value(), qUtf8Printable(why));
        QCOMPARE(d->contractRoot[0], std::uint8_t{0xc0});

        // The shell: three presenter methods and two events, sorted, and its own requests'
        // (invoke_intent, get_intent_result, cancel_intent: G1032), never a confirmation method.
        const auto uv = uiViewsIntents(*d, QStringLiteral("intents"), true, &why);
        QVERIFY2(uv.has_value(), qUtf8Printable(why));
        QCOMPARE(uv->entries().size(), std::size_t(5));
        QCOMPARE(textAt(*uv, "instance"), QStringLiteral("intents"));
        const Value* cr = uv->find("contract_root");
        QVERIFY(cr && cr->is(Kind::Bytes) && cr->data().size() == 32 && cr->data()[0] == 0xc0);
        auto firstBytes = [](const Value* arr) {
            std::vector<int> out;
            if (arr && arr->is(Kind::Array))
                for (const Value& r : arr->items()) out.push_back(r.is(Kind::Bytes) && r.data().size() == 32 ? r.data()[0] : -1);
            return out;
        };
        QCOMPARE(firstBytes(uv->find("presenter_methods")), (std::vector<int>{0x01, 0x02, 0x03}));
        QCOMPARE(firstBytes(uv->find("presenter_events")), (std::vector<int>{0x11, 0x12}));
        QCOMPARE(firstBytes(uv->find("requester_methods")), (std::vector<int>{0x24, 0x25, 0x26}));
        // Off: the same target with no requester methods at all (the field absent, not empty).
        const auto presenterOnly = uiViewsIntents(*d, QStringLiteral("intents"), false, &why);
        QVERIFY2(presenterOnly.has_value(), qUtf8Printable(why));
        QCOMPARE(presenterOnly->entries().size(), std::size_t(4));
        QVERIFY(!presenterOnly->find("requester_methods"));

        // The backends: one allow each at the intents instance; App Manager's alone also invokes.
        BuiltInAppSpec pm, am;
        pm.app = QStringLiteral("package_manager_ui");
        pm.backend = QStringLiteral("package_manager_ui_backend");
        am.app = QStringLiteral("app_manager_ui");
        am.backend = QStringLiteral("app_manager_ui_backend");
        const auto rules = builtInIntentsRules(*d, QStringLiteral("intents"), {pm, am}, &why);
        QVERIFY2(rules.has_value(), qUtf8Printable(why));
        QCOMPARE(rules->size(), std::size_t(2));
        auto methodsOf = [&](const QString& backend) {
            for (const Value& r : *rules) {
                const Value* subj = r.find("subject");
                const Value* inst = subj ? subj->find("instances") : nullptr;
                if (!inst || inst->items().size() != 1 ||
                    QString::fromStdString(std::string(inst->items().at(0).text_view())) != backend)
                    continue;
                if (textAt(r, "kind") != QLatin1String("allow")) return std::vector<int>{-2};
                const Value* scopes = r.find("scopes");
                if (!scopes || scopes->items().size() != 2) return std::vector<int>{-3};
                for (const Value& sc : scopes->items()) {
                    if (textAt(sc, "kind") != QLatin1String("provider-access")) return std::vector<int>{-4};
                    const Value* c = sc.find("contract");
                    const Value* sr = c ? c->find("schema_root") : nullptr;
                    if (!sr || sr->data().size() != 32 || sr->data()[0] != 0xc0) return std::vector<int>{-5};
                    const Value* acts = sc.find("actions");
                    if (acts->items().size() == 1) {  // discover: no provider, no access
                        if (acts->items().at(0).text_view() != "discover" || sc.find("providers") || sc.find("access"))
                            return std::vector<int>{-6};
                        continue;
                    }
                    const Value* provs = sc.find("providers");
                    const Value* pi = provs ? provs->find("instances") : nullptr;
                    if (!pi || pi->items().size() != 1 || pi->items().at(0).text_view() != "intents")
                        return std::vector<int>{-7};
                    const Value* access = sc.find("access");
                    return firstBytes(access ? access->find("methods") : nullptr);
                }
            }
            return std::vector<int>{-1};
        };
        QCOMPARE(methodsOf(pm.backend), (std::vector<int>{0x21, 0x22, 0x23, 0x24, 0x25}));
        QCOMPARE(methodsOf(am.backend), (std::vector<int>{0x21, 0x22, 0x23, 0x24, 0x25, 0x26}));
        QVERIFY(builtInIntentsRules(*d, QStringLiteral("intents"), {}, &why)->empty());

        // Fail closed: another root in the package's root file, no root file, a presenter method or
        // event missing (or only as another kind), a requester method missing, another format, junk.
        QVERIFY(!readIntentsDescription(describe(full()), QString::fromLatin1(QByteArray(32, char(0xc1)).toHex()), &why));
        QVERIFY2(why.contains(QStringLiteral("not the package's")), qUtf8Printable(why));
        QVERIFY(!readIntentsDescription(describe(full()), QString(), &why));
        auto without = [&](const std::string& name, const char* asKind = nullptr) {
            std::vector<Value> v;
            for (Value& x : full())
                if (x.find("name")->text_view() != name) v.push_back(std::move(x));
            if (asKind) v.push_back(decl(asKind, name, 0x77));
            return *readIntentsDescription(describe(std::move(v)), rootHex, &why);
        };
        QVERIFY(!uiViewsIntents(without("intents.list_pending_intents", "event"), QStringLiteral("intents"), true, &why));
        QVERIFY2(why.contains(QStringLiteral("list_pending_intents")), qUtf8Printable(why));
        QVERIFY(!uiViewsIntents(without("intents.intent_resolved_event"), QStringLiteral("intents"), true, &why));
        QVERIFY(!uiViewsIntents(without("intents.invoke_intent"), QStringLiteral("intents"), true, &why));
        QVERIFY(uiViewsIntents(without("intents.invoke_intent"), QStringLiteral("intents"), false, &why));
        QVERIFY(!builtInIntentsRules(without("intents.cancel_intent"), QStringLiteral("intents"), {pm}, &why));
        QVERIFY(builtInIntentsRules(without("intents.invoke_intent"), QStringLiteral("intents"), {pm}, &why));
        QVERIFY(!builtInIntentsRules(without("intents.invoke_intent"), QStringLiteral("intents"), {am}, &why));
        QVERIFY(!readIntentsDescription(describe(full(), "logos-contract"), rootHex, &why));
        const std::vector<std::uint8_t> junk{0xff, 0x00};
        QVERIFY(!readIntentsDescription(junk, rootHex, &why));
    }

    void builtInAppNeedsItsLibraryAndContract()
    {
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        const QString lib = dir.filePath(QStringLiteral("libpackage_manager_ui_backend.so"));
        const QString lcnbd = dir.filePath(QStringLiteral("package_manager_ui_backend.lcnbd"));
        QFile lf(lib);
        QVERIFY(lf.open(QIODevice::WriteOnly));
        lf.write("not really a library");
        lf.close();
        QString why;
        QVERIFY(!builtInAppFromBundle(QStringLiteral("package_manager_ui"), {}, lcnbd, &why));
        QVERIFY2(why.contains(QStringLiteral("no library")), qPrintable(why));
        QVERIFY(!builtInAppFromBundle(QStringLiteral("package_manager_ui"), lib, lcnbd, &why));
        QVERIFY2(why.contains(QStringLiteral("cannot be read")), qPrintable(why));
        QFile cf(lcnbd);
        QVERIFY(cf.open(QIODevice::WriteOnly));
        cf.write("not a contract description");
        cf.close();
        QVERIFY(!builtInAppFromBundle(QStringLiteral("package_manager_ui"), lib, lcnbd, &why));
        QVERIFY2(why.contains(QStringLiteral("not a contract description")), qPrintable(why));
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

    // [G1548] As of logosd.
    void aBusyCliIsAskedAgain()
    {
        QTemporaryDir dir(QStringLiteral("/tmp/pavt-XXXXXX"));
        QVERIFY(dir.isValid());
        FakeLcnCall fake;
        QVERIFY(fake.start(QDir(dir.path()).filePath(QStringLiteral("lcn_call.sock"))));
        fake.serve("{\"status\":\"ok\",\"result\":{}}\n", "", 0, 2);
        const LcnCallResult r = LcnCallClient(fake.path).run(cliPackageCommand(QStringLiteral("remove"), QStringLiteral("p"), QStringLiteral("1.0.0")), 10000);
        fake.thread.join();
        QVERIFY2(r.ok(), qPrintable(r.failureText()));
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

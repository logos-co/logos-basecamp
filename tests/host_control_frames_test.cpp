// srcdeps: views/ShellViewHost.cpp views/ShellPromptDialog.cpp views/ShellFileFrames.cpp views/HostControlFrames.cpp qml_host/ControlHostServices.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp
// libdeps: Qt6::GuiPrivate
//
// `Host` out of process (QML surface design §3.1, §3.8; step 1): the view host's ControlHostServices
// and the shell's ShellFileFrames joined line by line, as the control descriptor joins them, with the
// shell's ShellViewHost against a fake view instance. The shell decides: the view host has no notion
// of being in front, and a forged line asks for no more than the view's own Host could.

#include "../app/lcn/ViewConnection.h"
#include "../app/qml_host/ControlHostServices.h"
#include "../app/views/HostControlFrames.h"
#include "../app/views/ShellFileFrames.h"
#include "../app/views/ShellViewHost.h"
#include "fake_view_instance.h"

#include <QElapsedTimer>
#include <QFile>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <algorithm>
#include <csignal>
#include <optional>
#include <atomic>
#include <chrono>
#include <thread>
#include <vector>

#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace qv = logos::qt::view;
using fakeview::FakeViewInstance;
using logos::views::ControlHostServices;
using logos::views::ControlReader;
using logos::views::SaveRecords;
using logos::views::ShellFileDialogs;
using logos::views::ShellFileFrames;
using logos::views::ShellViewHost;

namespace {

QByteArray fileBytes(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
}

struct Chooser {
    std::optional<ShellFileDialogs::Chosen> pending;
    std::optional<ShellFileDialogs::Typed> typing;
    int opened = 0;
    qv::PromptRequest lastPrompt;
    ShellFileDialogs dialogs()
    {
        ShellFileDialogs d;
        // The host's closes (Q5) answer as a cancel, as the platform's dialogs do.
        d.prompt = [this](QWidget*, const QString&, const qv::PromptRequest& r,
                          ShellFileDialogs::Typed t) -> ShellFileDialogs::Close {
            ++opened;
            lastPrompt = r;
            typing = std::move(t);
            return [this] {
                if (!typing) return;
                auto t = std::move(*typing);
                typing.reset();
                t(nullptr);
            };
        };
        d.pick = [this](QWidget*, const qv::PickRequest&, ShellFileDialogs::Chosen c) -> ShellFileDialogs::Close {
            ++opened;
            pending = std::move(c);
            return cancelPending();
        };
        d.save = [this](QWidget*, const qv::SaveRequest&, ShellFileDialogs::Chosen c) -> ShellFileDialogs::Close {
            ++opened;
            pending = std::move(c);
            return cancelPending();
        };
        return d;
    }
    ShellFileDialogs::Close cancelPending()
    {
        return [this] {
            if (!pending) return;
            auto c = std::move(*pending);
            pending.reset();
            c(QString());
        };
    }
    void answer(const QString& path)
    {
        auto c = std::move(*pending);
        pending.reset();
        c(path);
    }
    void type(const QList<QByteArray>& values)
    {
        auto t = std::move(*typing);
        typing.reset();
        qv::SecretValues v;
        for (const QByteArray& b : values) v.emplace_back(b.begin(), b.end());
        t(&v);
    }
};

bool holds(const std::vector<std::uint8_t>& buffer, const QByteArray& needle)
{
    return std::search(buffer.begin(), buffer.end(), needle.begin(), needle.end()) != buffer.end();
}

QByteArray secretPayload(const QList<QByteArray>& values)
{
    QByteArray out;
    for (const QByteArray& v : values) {
        const quint32 n = quint32(v.size());
        out.append(char(n >> 24)).append(char(n >> 16)).append(char(n >> 8)).append(char(n));
        out.append(v);
    }
    return out;
}

}  // namespace

class HostControlFramesTest : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::unique_ptr<FakeViewInstance> m_fake;
    std::shared_ptr<logos::lcn::ViewConnection> m_connection;
    std::unique_ptr<SaveRecords> m_records;
    Chooser m_chooser;
    std::unique_ptr<ShellViewHost> m_shellHost;
    std::unique_ptr<ShellFileFrames> m_shellFrames;
    std::unique_ptr<ControlHostServices> m_viewHost;
    QStringList m_toShell;  // every line the view host sent
    QStringList m_toView;   // every line the shell sent
    std::unique_ptr<ControlReader> m_viewReader;  // the view host's reader, for secret frames
    int m_secretFrames = 0;

    void drainView()
    {
        QVERIFY(m_viewReader->drain([this](const QString& line) { QVERIFY(m_viewHost->handleLine(line)); },
                                    [this](quint64 seq, const std::uint8_t* data, std::size_t size) {
                                        m_viewHost->takeSecret(seq, data, size);
                                    }));
    }

private slots:
    void init()
    {
        QVERIFY(m_dir.isValid());
        m_fake = std::make_unique<FakeViewInstance>("view:demo");
        QVERIFY(m_fake->listen());
        QString err;
        m_connection = logos::lcn::ViewConnection::open(QStringLiteral("demo"), m_fake->path(),
                                                        QStringLiteral("view:demo"), 3000, &err);
        QVERIFY2(m_connection, qPrintable(err));
        m_records = std::make_unique<SaveRecords>(m_dir.filePath(QStringLiteral("state/view-saves.json")));
        m_chooser = {};
        m_toShell.clear();
        m_toView.clear();
        m_shellHost = std::make_unique<ShellViewHost>(QStringLiteral("demo"), m_connection, m_records.get(),
                                                      m_chooser.dialogs());
        // Each side's lines reach the other on a later turn of the loop, as over the descriptor.
        m_viewReader = std::make_unique<ControlReader>();
        m_secretFrames = 0;
        m_shellFrames = std::make_unique<ShellFileFrames>(
            m_shellHost.get(),
            [this](const QString& line) {
                m_toView << line;
                QMetaObject::invokeMethod(this, [this, line] {
                    if (m_viewHost) QVERIFY(m_viewHost->handleLine(line));
                }, Qt::QueuedConnection);
            },
            // The secret frame goes as bytes into the view host's own reader, as over the descriptor.
            [this](const std::vector<std::uint8_t>& frame) {
                ++m_secretFrames;
                QCOMPARE(m_viewReader->feed(reinterpret_cast<const char*>(frame.data()), frame.size()),
                         ControlReader::Read::Some);
                QMetaObject::invokeMethod(this, [this] { if (m_viewHost) drainView(); }, Qt::QueuedConnection);
            });
        m_viewHost = std::make_unique<ControlHostServices>([this](const QString& line) {
            m_toShell << line;
            QMetaObject::invokeMethod(this, [this, line] {
                if (m_shellFrames) QVERIFY(m_shellFrames->handle(line));
            }, Qt::QueuedConnection);
        });
    }

    void cleanup()
    {
        m_viewReader.reset();
        m_viewHost.reset();
        m_shellFrames.reset();
        m_shellHost.reset();
        m_connection.reset();
        m_fake.reset();
        m_records.reset();
    }

    void aPickIsTheShellsToAllow()
    {
        const QString picked = m_dir.filePath(QStringLiteral("notes.txt"));
        {
            QFile f(picked);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("12345");
        }
        qv::PickRequest req;
        req.filters = {qv::FileFilter{QStringLiteral("Text"), {QStringLiteral("*.txt")}}};

        // Not in front: the view host asks anyway (it cannot tell), the shell refuses.
        std::optional<qv::HostError> refused;
        m_viewHost->pickFile(req, [&](std::optional<qv::PickedFile> f, qv::HostError e) {
            QVERIFY(!f);
            refused = e;
        });
        QTRY_VERIFY(refused);
        QCOMPARE(refused->code, QStringLiteral("NOT_ACTIVE"));
        QCOMPARE(m_chooser.opened, 0);

        m_shellHost->setActive(true);
        std::optional<qv::PickedFile> got;
        m_viewHost->pickFile(req, [&](std::optional<qv::PickedFile> f, qv::HostError e) {
            QVERIFY2(f, qPrintable(e.code));
            got = f;
        });
        QTRY_COMPARE(m_chooser.opened, 1);
        // A second while the first is open: BUSY, from the shell.
        std::optional<qv::HostError> busy;
        m_viewHost->pickFile(req, [&](std::optional<qv::PickedFile>, qv::HostError e) { busy = e; });
        QTRY_VERIFY(busy);
        QCOMPARE(busy->code, QStringLiteral("BUSY"));
        m_chooser.answer(picked);
        QTRY_VERIFY(got);
        QCOMPARE(got->name, QStringLiteral("notes.txt"));
        QCOMPARE(got->size, std::uint64_t{5});
        QCOMPARE(got->id, m_fake->opened().at(0).id);

        m_viewHost->closeFile(got->id);
        QTRY_COMPARE(m_fake->closed(), std::vector<std::uint64_t>{got->id});
    }

    void aSaveIsCommittedByTheShell()
    {
        const QString chosen = m_dir.filePath(QStringLiteral("out.bin"));
        qv::SaveRequest req;
        req.name = QStringLiteral("out.bin");
        // §7 l.708 (Fable's step-1 review: only the pick and the prompt had it out of process): not in
        // front, the view host asks anyway and the shell refuses, before any dialog or new file.
        std::optional<qv::HostError> refused;
        m_viewHost->saveFile(req, [&](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
            QVERIFY(!t);
            refused = e;
        });
        QTRY_VERIFY(refused);
        QCOMPARE(refused->code, QStringLiteral("NOT_ACTIVE"));
        QCOMPARE(m_chooser.opened, 0);
        QVERIFY(m_records->recorded().isEmpty());
        QVERIFY(m_fake->opened().empty());

        m_shellHost->setActive(true);
        std::optional<qv::SaveTargetInfo> target;
        m_viewHost->saveFile(req, [&](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
            QVERIFY2(t, qPrintable(e.code));
            target = t;
        });
        QTRY_COMPARE(m_chooser.opened, 1);
        m_chooser.answer(chosen);
        QTRY_VERIFY(target);
        QCOMPARE(target->name, QStringLiteral("out.bin"));
        const QString temp = m_shellHost->pendingSavePath(target->id);
        QVERIFY(QFile::exists(temp));
        QVERIFY(m_fake->writeInto(target->id, "downloaded"));

        std::optional<qv::HostError> committed;
        m_viewHost->commitSave(target->id, [&](qv::HostError e) { committed = e; });
        QTRY_VERIFY(committed);
        QVERIFY2(!committed->isError(), qPrintable(committed->code + QLatin1Char(' ') + committed->message));
        QCOMPARE(fileBytes(chosen), QByteArray("downloaded"));
        QVERIFY(!QFile::exists(temp));

        // A second save that fails: SAVE_FAILED removes its new file, the chosen one stays.
        std::optional<qv::SaveTargetInfo> second;
        m_viewHost->saveFile(req, [&](std::optional<qv::SaveTargetInfo> t, qv::HostError) { second = t; });
        QTRY_COMPARE(m_chooser.opened, 2);
        m_chooser.answer(chosen);
        QTRY_VERIFY(second);
        const QString temp2 = m_shellHost->pendingSavePath(second->id);
        QVERIFY(QFile::exists(temp2));
        m_viewHost->abortSave(second->id);
        QTRY_VERIFY(!QFile::exists(temp2));
        QCOMPARE(fileBytes(chosen), QByteArray("downloaded"));
        QVERIFY(m_records->recorded().isEmpty());
    }

    // A prompt out of process (§3.9): the shell draws it and decides; the values cross as one raw
    // frame read in place by the view host's reader, never as a text line, and are wiped there.
    void aPromptCrossesAsARawFrame()
    {
        qv::PromptRequest req;
        req.title = QStringLiteral("Unlock");
        req.fields = {qv::PromptField{QStringLiteral("passphrase"), QStringLiteral("Passphrase"), true, 64, 8},
                      qv::PromptField{QStringLiteral("pin"), QStringLiteral("PIN"), false, 0}};
        std::optional<qv::HostError> refused;
        m_viewHost->prompt(req, [&](qv::SecretValues* v, qv::HostError e) {
            QVERIFY(!v);
            refused = e;
        });
        QTRY_VERIFY(refused);
        QCOMPARE(refused->code, QStringLiteral("NOT_ACTIVE"));

        m_shellHost->setActive(true);
        QList<QByteArray> got;
        bool answered = false;
        m_viewHost->prompt(req, [&](qv::SecretValues* v, qv::HostError e) {
            answered = true;
            QVERIFY2(v, qPrintable(e.code));
            for (const auto& x : *v) got << QByteArray(reinterpret_cast<const char*>(x.data()), qsizetype(x.size()));
        });
        QTRY_VERIFY(m_chooser.typing);
        // The fields' sizes crossed too (Q4): the shell's sheet holds both ends.
        QCOMPARE(m_chooser.lastPrompt.fields.size(), 2);
        QCOMPARE(m_chooser.lastPrompt.fields[0].maxBytes, 64u);
        QCOMPARE(m_chooser.lastPrompt.fields[0].minBytes, 8u);
        QCOMPARE(m_chooser.lastPrompt.fields[1].minBytes, 0u);
        const QByteArray secret = QStringLiteral("pässwörd-0451").toUtf8();
        m_chooser.type({secret, QByteArray("8642")});
        QTRY_VERIFY(answered);
        QCOMPARE(got, (QList<QByteArray>{secret, QByteArray("8642")}));
        QCOMPARE(m_secretFrames, 1);
        // Wiped at the shell's end too: the buffer the frame was built in holds only zeros now.
        QVERIFY(!m_shellFrames->lastSecretFrame().empty());
        QVERIFY(std::all_of(m_shellFrames->lastSecretFrame().begin(), m_shellFrames->lastSecretFrame().end(),
                            [](std::uint8_t b) { return b == 0; }));
        // No text line carried it, plain or base64; the reader holds nothing, and no copy of it.
        const QString all = m_toView.join(QLatin1Char('\n'));
        QVERIFY(!all.contains(QString::fromUtf8(secret)));
        QVERIFY(!all.contains(QString::fromLatin1(secret.toBase64())));
        QCOMPARE(m_viewReader->buffered(), std::size_t{0});
        QVERIFY(!holds(m_viewReader->raw(), secret));
        QVERIFY(!holds(m_viewReader->raw(), QByteArray("8642")));
    }

    // The view host's reader: lines and a secret frame split anywhere, in order; a frame it cannot
    // take empties and wipes the buffer.
    void theReaderTakesSplitFramesAndWipesThem()
    {
        ControlReader r;
        QStringList lines;
        QList<QPair<quint64, QByteArray>> secrets;
        const auto drain = [&] {
            return r.drain([&](const QString& l) { lines << l; },
                           [&](quint64 seq, const std::uint8_t* d, std::size_t n) {
                               secrets << qMakePair(seq, QByteArray(reinterpret_cast<const char*>(d), qsizetype(n)));
                           });
        };
        const QByteArray payload = secretPayload({QByteArray("abcde-secret")});
        const QByteArray stream = QByteArray("PING:1\nHOST_SECRET:5:") + QByteArray::number(payload.size()) + "\n" +
                                  payload + "PONG:2\n";
        // Fed a byte at a time: nothing is handed out before it is whole.
        for (int i = 0; i < stream.size(); ++i) {
            QCOMPARE(r.feed(stream.constData() + i, 1), ControlReader::Read::Some);
            QVERIFY(drain());
            if (i < stream.indexOf("HOST_SECRET") ) QVERIFY(secrets.isEmpty());
        }
        QCOMPARE(lines, (QStringList{QStringLiteral("PING:1"), QStringLiteral("PONG:2")}));
        QCOMPARE(secrets.size(), 1);
        QCOMPARE(secrets[0].first, quint64{5});
        QCOMPARE(secrets[0].second, payload);
        QCOMPARE(r.buffered(), std::size_t{0});
        QVERIFY(!holds(r.raw(), QByteArray("abcde-secret")));

        // A payload over the bound, with secret bytes behind it: refused, all of it wiped.
        const QByteArray over = QByteArray("HOST_SECRET:6:") +
                                QByteArray::number(logos::views::frames::kMaxSecretPayload + 1) + "\nzz-secret-zz";
        QCOMPARE(r.feed(over.constData(), std::size_t(over.size())), ControlReader::Read::Some);
        QVERIFY(!drain());
        QCOMPARE(r.buffered(), std::size_t{0});
        QVERIFY(std::all_of(r.raw().begin(), r.raw().end(), [](std::uint8_t b) { return b == 0; }));

        // More than the buffer holds with no whole frame: Overflow, nothing taken.
        const QByteArray big(int(r.raw().size()) + 1, 'x');
        QCOMPARE(r.feed(big.constData(), std::size_t(big.size())), ControlReader::Read::Overflow);
    }

    // A secret frame whose values do not match the prompt is not handed to the view.
    void aMalformedSecretIsRefused()
    {
        qv::PromptRequest req;
        req.fields = {qv::PromptField{QStringLiteral("a"), QString(), false, 0},
                      qv::PromptField{QStringLiteral("b"), QString(), false, 0}};
        m_shellFrames.reset();  // the test answers instead of the shell
        std::optional<qv::HostError> e;
        m_viewHost->prompt(req, [&](qv::SecretValues* v, qv::HostError err) {
            QVERIFY(!v);
            e = err;
        });
        quint64 seq = 0;
        QVERIFY(logos::views::frames::splitSeq(m_toShell.at(0).mid(QStringLiteral("HOST_PROMPT:").size()), &seq, nullptr));
        const QByteArray one = secretPayload({QByteArray("only-one")});
        m_viewHost->takeSecret(seq, reinterpret_cast<const std::uint8_t*>(one.constData()), std::size_t(one.size()));
        QVERIFY(e);
        QCOMPARE(e->code, QStringLiteral("UNAVAILABLE"));
    }

    // Lines a hostile view host may write straight to the descriptor.
    void forgedLinesGetNoMoreThanTheViewsHost()
    {
        m_shellHost->setActive(true);
        const auto answerTo = [this](const QString& line) {
            m_toView.clear();
            const bool taken = m_shellFrames->handle(line);
            return taken ? m_toView.join(QLatin1Char('|')) : QStringLiteral("<not taken>");
        };
        const QString b64 = QString::fromLatin1(QByteArray("{\"filters\":[{\"name\":\"T\",\"patterns\":[\"*\"]}]}").toBase64());
        QVERIFY(answerTo(QStringLiteral("HOST_PICK:7:") + b64).startsWith(QStringLiteral("HOST_FAILED:7:INVALID_PARAMS:")));
        QVERIFY(answerTo(QStringLiteral("HOST_PICK:8:%%%")).startsWith(QStringLiteral("HOST_FAILED:8:INVALID_PARAMS:")));
        const QString wrongType = QString::fromLatin1(QByteArray("{\"title\":5}").toBase64());
        QVERIFY(answerTo(QStringLiteral("HOST_PICK:9:") + wrongType).startsWith(QStringLiteral("HOST_FAILED:9:INVALID_PARAMS:")));
        const QString path = QString::fromLatin1(QByteArray("{\"name\":\"../../x\"}").toBase64());
        QVERIFY(answerTo(QStringLiteral("HOST_SAVE:10:") + path).startsWith(QStringLiteral("HOST_FAILED:10:INVALID_PARAMS:")));
        // An id the shell never gave as a save target.
        QVERIFY(answerTo(QStringLiteral("SAVED:11:999")).startsWith(QStringLiteral("HOST_FAILED:11:BAD_FILE:")));
        QVERIFY(answerTo(QStringLiteral("SAVED:12:x")).startsWith(QStringLiteral("HOST_FAILED:12:INVALID_PARAMS:")));
        // Not one of these frames: left to the caller.
        QCOMPARE(answerTo(QStringLiteral("PING:1")), QStringLiteral("<not taken>"));
        QCOMPARE(m_chooser.opened, 0);
        m_shellHost->setActive(false);
        const QString ok = QString::fromLatin1(QByteArray("{}").toBase64());
        QVERIFY(answerTo(QStringLiteral("HOST_PICK:13:") + ok).startsWith(QStringLiteral("HOST_FAILED:13:NOT_ACTIVE:")));
    }

    // The view host takes only answers to its own requests, and the shell's words for errors.
    void theViewHostTakesOnlyItsOwnAnswers()
    {
        // Answers to nothing pending: taken (they are these frames) and dropped.
        QVERIFY(m_viewHost->handleLine(QStringLiteral("HOST_PICKED:99:") +
                                       QString::fromLatin1(QByteArray("{\"id\":\"1\",\"name\":\"a\",\"size\":\"1\"}").toBase64())));
        QVERIFY(m_viewHost->handleLine(QStringLiteral("HOST_COMMITTED:98")));
        QVERIFY(!m_viewHost->handleLine(QStringLiteral("PICKED:1:e30=")));

        std::optional<qv::HostError> e1;
        std::optional<qv::HostError> e2;
        std::optional<qv::HostError> e3;
        // Sent, but the test answers instead of the shell.
        m_shellFrames.reset();
        m_viewHost->pickFile({}, [&](std::optional<qv::PickedFile> f, qv::HostError e) {
            QVERIFY(!f);
            e1 = e;
        });
        m_viewHost->pickFile({}, [&](std::optional<qv::PickedFile> f, qv::HostError e) {
            QVERIFY(!f);
            e2 = e;
        });
        m_viewHost->commitSave(5, [&](qv::HostError e) { e3 = e; });
        quint64 s1 = 0, s2 = 0;
        QVERIFY(logos::views::frames::splitSeq(m_toShell.at(0).mid(QStringLiteral("HOST_PICK:").size()), &s1, nullptr));
        QVERIFY(logos::views::frames::splitSeq(m_toShell.at(1).mid(QStringLiteral("HOST_PICK:").size()), &s2, nullptr));
        QCOMPARE(m_toShell.at(2).left(6), QStringLiteral("SAVED:"));
        QVERIFY(m_viewHost->handleLine(logos::views::frames::failedLine(s1, qv::HostError{QStringLiteral("CANCELLED"), {}})));
        QCOMPARE(e1->code, QStringLiteral("CANCELLED"));
        // A malformed answer is UNAVAILABLE, not a file.
        QVERIFY(m_viewHost->handleLine(QStringLiteral("HOST_PICKED:%1:%2").arg(s2).arg(QStringLiteral("e30="))));
        QCOMPARE(e2->code, QStringLiteral("UNAVAILABLE"));
        // The descriptor ends: what waits is UNAVAILABLE.
        m_viewHost->failPending(QStringLiteral("gone"));
        QVERIFY(e3);
        QCOMPARE(e3->code, QStringLiteral("UNAVAILABLE"));
    }

    // Q3: the shell's one writer of the control descriptor writes a line or frame whole, or says it
    // could not. A peer that reads takes 1 MiB whole; a peer that stopped reading gets whole lines until
    // the socket is full, then NoRoom after the wait, and every line before it arrived whole; a closed
    // peer is Gone. (In the shell, NoRoom stops the view host: wayland_isolation_test, subtest N.)
    void theControlWriterWritesWholeOrSaysItCouldNot()
    {
        namespace frames = logos::views::frames;
        ::signal(SIGPIPE, SIG_IGN);  // as the shell does (main.cpp): macOS has no MSG_NOSIGNAL
        int sv[2] = {-1, -1};
        QCOMPARE(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
        const auto closeBoth = qScopeGuard([&] {
            for (int fd : sv)
                if (fd >= 0) ::close(fd);
        });
        QVERIFY(::fcntl(sv[0], F_SETFL, ::fcntl(sv[0], F_GETFL) | O_NONBLOCK) == 0);

        std::vector<std::uint8_t> big(1 << 20);
        for (std::size_t i = 0; i < big.size(); ++i) big[i] = static_cast<std::uint8_t>(i % 251);
        std::vector<std::uint8_t> got;
        std::thread reader([&] {
            std::uint8_t buf[65536];
            while (got.size() < big.size()) {
                const ssize_t n = ::read(sv[1], buf, sizeof buf);
                if (n <= 0) break;
                got.insert(got.end(), buf, buf + n);
            }
        });
        int budget = 2000;
        QCOMPARE(frames::writeWhole(sv[0], big.data(), big.size(), budget), frames::Write::Written);
        reader.join();
        QVERIFY(got == big);

        const QByteArray line = QByteArray(1000, 'x') + '\n';
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(line.constData());
        int whole = 0;
        frames::Write w = frames::Write::Written;
        qint64 lastMs = 0;
        while (whole < 100000) {
            QElapsedTimer t;
            t.start();
            int each = 300;
            w = frames::writeWhole(sv[0], bytes, static_cast<std::size_t>(line.size()), each);
            lastMs = t.elapsed();
            if (w != frames::Write::Written) break;
            ++whole;
        }
        QCOMPARE(w, frames::Write::NoRoom);
        QVERIFY(whole > 0);
        QVERIFY2(lastMs >= 250, qPrintable(QString::number(lastMs)));
        QVERIFY(::fcntl(sv[1], F_SETFL, ::fcntl(sv[1], F_GETFL) | O_NONBLOCK) == 0);
        QByteArray drained;
        char buf[65536];
        for (ssize_t n; (n = ::read(sv[1], buf, sizeof buf)) > 0;) drained.append(buf, n);
        QCOMPARE(drained.count('\n'), whole);  // every line before the one that did not fit, whole
        QVERIFY(drained.size() - qsizetype(whole) * line.size() < line.size());

        ::close(sv[1]);
        sv[1] = -1;
        int last = 300;
        QCOMPARE(frames::writeWhole(sv[0], bytes, static_cast<std::size_t>(line.size()), last), frames::Write::Gone);
    }

    // W1 (Fable's Q3/Q9 addendum): the wait for room is one budget for a view host's run, and only
    // waiting spends it. A peer that leaves the socket full and takes one line at 1 s, then one every
    // 1.5 s, is sent ten lines out of one 2 s budget: the first waits about 1 s, the second runs the
    // budget out and is NoRoom, about 2 s in all. Planted control (a fresh 2 s for each line, as Q3 had
    // it): all ten are written, about 14.5 s.
    // The peer keeps a fixed schedule from the start. A sleeping thread wakes late in a busy or
    // background-QoS process (the Mac's Nix build runs its tests so): fifteen 100 ms sleeps once added
    // up past the 2 s, and nothing was written. Here only the last wake before each read is late.
    void theWaitForRoomIsOneBudgetForTheHostsRun()
    {
        namespace frames = logos::views::frames;
        ::signal(SIGPIPE, SIG_IGN);
        int sv[2] = {-1, -1};
        QCOMPARE(::socketpair(AF_UNIX, SOCK_STREAM, 0, sv), 0);
        const auto closeBoth = qScopeGuard([&] {
            for (int fd : sv)
                if (fd >= 0) ::close(fd);
        });
        QVERIFY(::fcntl(sv[0], F_SETFL, ::fcntl(sv[0], F_GETFL) | O_NONBLOCK) == 0);
        const QByteArray line = QByteArray(1000, 'x') + '\n';
        const auto* bytes = reinterpret_cast<const std::uint8_t*>(line.constData());
        const auto n = static_cast<std::size_t>(line.size());
        // The socket full, with nothing waited for.
        int fill = 0;
        while (frames::writeWhole(sv[0], bytes, n, fill) == frames::Write::Written) {}
        QCOMPARE(fill, 0);
        // A peer that takes one line at 1 s, then one every 1.5 s.
        std::atomic<bool> done{false};
        using Clock = std::chrono::steady_clock;
        const Clock::time_point start = Clock::now();
        std::thread slow([&] {
            char buf[1001];
            for (int k = 0; !done; ++k) {
                const Clock::time_point at = start + std::chrono::milliseconds(1000 + 1500 * k);
                for (Clock::time_point now = Clock::now(); !done && now < at; now = Clock::now())
                    std::this_thread::sleep_for(std::min<Clock::duration>(at - now, std::chrono::milliseconds(100)));
                if (done) break;
                std::size_t got = 0;
                while (got < sizeof buf) {
                    const ssize_t r = ::read(sv[1], buf + got, sizeof buf - got);
                    if (r <= 0) return;
                    got += static_cast<std::size_t>(r);
                }
            }
        });
        const auto stop = qScopeGuard([&] {
            done = true;
            slow.join();
        });
        int budget = frames::kWriteWaitMs;
        int written = 0;
        frames::Write w = frames::Write::Written;
        QElapsedTimer t;
        t.start();
        for (int i = 0; i < 10; ++i) {
            w = frames::writeWhole(sv[0], bytes, n, budget);
            if (w != frames::Write::Written) break;
            ++written;
        }
        const qint64 took = t.elapsed();
        const QString seen = QStringLiteral("%1 written, budget left %2 ms, %3 ms").arg(written).arg(budget).arg(took);
        QCOMPARE(w, frames::Write::NoRoom);
        QVERIFY2(written >= 1 && written <= 2, qPrintable(seen));  // the peer's read made room once
        QVERIFY2(budget <= 0 && took >= 1900 && took < 3500, qPrintable(seen));
    }
};

QTEST_MAIN(HostControlFramesTest)
#include "host_control_frames_test.moc"

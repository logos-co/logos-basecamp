// srcdeps: views/ShellViewHost.cpp views/ShellPromptDialog.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp views/HostControlFrames.cpp
// libdeps: Qt6::GuiPrivate
//
// Basecamp's `Host` services (QML surface design §3.1, §3.8; step 1), against a fake view instance on a
// unix socket that takes the shell connection's `file` and `close_file` frames, receives each
// descriptor by SCM_RIGHTS, and writes into a write file as the relay would for a download:
// - the in-front rule: NOT_ACTIVE unless in front, BUSY while one of the same kind is open, CANCELLED;
// - an open dialog closes, as cancelled, when the view leaves the front or its host goes (Q5);
// - a pick passes the chosen file read-only and answers its id, name and size;
// - a save target is a new file beside the chosen one, owner-only from its open (whatever the umask),
//   size 0, one link, passed O_WRONLY, recorded before the open; its commit closes the write id first,
//   then replaces the chosen file; an abort removes it; a new file swapped for another is refused and
//   the other is left alone;
// - the cleanup at start removes only recorded files that are still the shell's;
// - the dialog's filter text keeps no pattern a view smuggles in a filter's name;
// - ViewConnection retries a hello the relay refuses NOT_READY (a role still taken after a close),
//   for both roles, until its time runs out; any other refusal is final.

#include "../app/lcn/ViewConnection.h"
#include "../app/lcn/ViewPairs.h"
#include "../app/views/ShellViewHost.h"
#include "fake_view_instance.h"

#include <logos/qt/ui_view_client.hpp>
#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <deque>
#include <mutex>
#include <functional>
#include <optional>
#include <thread>

namespace uv = logos::qt::uiview;
namespace qv = logos::qt::view;
using fakeview::FakeViewInstance;
using logos::views::SaveRecords;
using logos::views::ShellFileDialogs;
using logos::views::ShellViewHost;

namespace {

QByteArray fileBytes(const QString& path)
{
    QFile f(path);
    return f.open(QIODevice::ReadOnly) ? f.readAll() : QByteArray("<missing>");
}

void put(const QString& path, const QByteArray& bytes)
{
    QFile f(path);
    QVERIFY(f.open(QIODevice::WriteOnly | QIODevice::Truncate));
    f.write(bytes);
}

// Dialogs the test answers: each request waits until answer() is called.
qv::PromptRequest onePassphrase()
{
    qv::PromptRequest r;
    r.title = QStringLiteral("Unlock");
    r.fields = {qv::PromptField{QStringLiteral("passphrase"), QStringLiteral("Passphrase"), false, 64}};
    return r;
}

struct ScriptedDialogs {
    std::optional<ShellFileDialogs::Chosen> pending;
    std::optional<ShellFileDialogs::Typed> typing;
    int opened = 0;
    int prompts = 0;
    int closed = 0;  // dialogs the host closed (Q5), each answering as a cancel
    QString lastAppLabel;
    qv::PickRequest lastPick;
    qv::SaveRequest lastSave;
    qv::PromptRequest lastPrompt;

    ShellFileDialogs dialogs()
    {
        ShellFileDialogs d;
        d.pick = [this](QWidget*, const qv::PickRequest& r, ShellFileDialogs::Chosen c) -> ShellFileDialogs::Close {
            ++opened;
            lastPick = r;
            pending = std::move(c);
            return closeFile();
        };
        d.save = [this](QWidget*, const qv::SaveRequest& r, ShellFileDialogs::Chosen c) -> ShellFileDialogs::Close {
            ++opened;
            lastSave = r;
            pending = std::move(c);
            return closeFile();
        };
        d.prompt = [this](QWidget*, const QString& app, const qv::PromptRequest& r,
                          ShellFileDialogs::Typed t) -> ShellFileDialogs::Close {
            ++prompts;
            lastAppLabel = app;
            lastPrompt = r;
            typing = std::move(t);
            return [this] {
                ++closed;
                if (typing) type(std::nullopt);
            };
        };
        return d;
    }
    ShellFileDialogs::Close closeFile()
    {
        return [this] {
            ++closed;
            if (pending) answer(QString());
        };
    }
    // The person types `values` (or cancels, with none); they are wiped after, as the sheet does.
    void type(std::optional<QStringList> values)
    {
        QVERIFY(typing);
        auto t = std::move(*typing);
        typing.reset();
        if (!values) return t(nullptr);
        qv::SecretValues v;
        for (const QString& s : *values) {
            const QByteArray b = s.toUtf8();
            v.emplace_back(b.begin(), b.end());
        }
        t(&v);
        for (auto& x : v) std::fill(x.begin(), x.end(), 0);
    }
    void answer(const QString& path)
    {
        QVERIFY(pending);
        auto c = std::move(*pending);
        pending.reset();
        c(path);
    }
};

struct PickResult {
    bool called = false;
    std::optional<qv::PickedFile> file;
    qv::HostError error;
};
struct SaveResult {
    bool called = false;
    std::optional<qv::SaveTargetInfo> target;
    qv::HostError error;
};

}  // namespace

class ShellViewHostTest : public QObject {
    Q_OBJECT

    std::unique_ptr<FakeViewInstance> m_fake;
    std::shared_ptr<logos::lcn::ViewConnection> m_connection;
    QTemporaryDir m_dir;
    std::unique_ptr<SaveRecords> m_records;

    PickResult pick(ShellViewHost& host, const qv::PickRequest& r = {})
    {
        PickResult out;
        host.pickFile(r, [&out](std::optional<qv::PickedFile> f, qv::HostError e) {
            out.called = true;
            out.file = f;
            out.error = e;
        });
        return out;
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
    }

    void cleanup()
    {
        m_connection.reset();
        m_fake.reset();
        m_records.reset();
    }

    void theInFrontRule()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());

        PickResult r = pick(host);
        QVERIFY(r.called);
        QCOMPARE(r.error.code, QStringLiteral("NOT_ACTIVE"));
        QCOMPARE(script.opened, 0);

        host.setActive(true);
        PickResult first;
        host.pickFile({}, [&first](std::optional<qv::PickedFile> f, qv::HostError e) {
            first.called = true;
            first.file = f;
            first.error = e;
        });
        QCOMPARE(script.opened, 1);
        QVERIFY(!first.called);
        // A second while one is open.
        r = pick(host);
        QCOMPARE(r.error.code, QStringLiteral("BUSY"));
        QCOMPARE(script.opened, 1);
        // The person cancels.
        script.answer(QString());
        QVERIFY(first.called);
        QCOMPARE(first.error.code, QStringLiteral("CANCELLED"));
        QVERIFY(!first.file);

        // The same for saves; a prompt too, while not in front.
        host.setActive(false);
        SaveResult s;
        host.saveFile({}, [&s](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
            s.called = true;
            s.target = t;
            s.error = e;
        });
        QCOMPARE(s.error.code, QStringLiteral("NOT_ACTIVE"));
        bool prompted = false;
        host.prompt(onePassphrase(), [&prompted](qv::SecretValues* v, qv::HostError e) {
            prompted = true;
            QVERIFY(!v);
            QCOMPARE(e.code, QStringLiteral("NOT_ACTIVE"));
        });
        QVERIFY(prompted);
        QCOMPARE(script.opened, 1);
        QVERIFY(m_fake->opened().empty());
    }

    void aPickPassesTheFileReadOnly()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const QString picked = m_dir.filePath(QStringLiteral("photo.png"));
        put(picked, "0123456789");

        qv::PickRequest req;
        req.title = QStringLiteral("Choose");
        req.filters = {qv::FileFilter{QStringLiteral("Images"), {QStringLiteral("*.png")}}};
        PickResult r;
        host.pickFile(req, [&r](std::optional<qv::PickedFile> f, qv::HostError e) {
            r.called = true;
            r.file = f;
            r.error = e;
        });
        QCOMPARE(script.lastPick.title, QStringLiteral("Choose"));
        script.answer(picked);
        QTRY_VERIFY(r.called);
        QVERIFY2(!r.error.isError(), qPrintable(r.error.code + QLatin1Char(' ') + r.error.message));
        QVERIFY(r.file);
        QCOMPARE(r.file->name, QStringLiteral("photo.png"));
        QCOMPARE(r.file->size, std::uint64_t{10});
        const auto opened = m_fake->opened();
        QCOMPARE(opened.size(), std::size_t{1});
        QCOMPARE(r.file->id, opened[0].id);
        QVERIFY(!opened[0].write);
        QCOMPARE(opened[0].accessMode, O_RDONLY);

        host.closeFile(r.file->id);
        QTRY_COMPARE(m_fake->closed(), std::vector<std::uint64_t>{opened[0].id});
    }

    void aSaveIsANewFileRenamedOverTheChosenOne()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const QString chosen = m_dir.filePath(QStringLiteral("report.txt"));
        put(chosen, "old");

        // A umask that leaves group and other bits: the new file is owner-only from its open anyway.
        const mode_t oldMask = ::umask(0002);
        SaveResult s;
        qv::SaveRequest req;
        req.name = QStringLiteral("report.txt");
        host.saveFile(req, [&s](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
            s.called = true;
            s.target = t;
            s.error = e;
        });
        QCOMPARE(script.lastSave.name, QStringLiteral("report.txt"));
        script.answer(chosen);
        ::umask(oldMask);
        QTRY_VERIFY(s.called);
        QVERIFY2(!s.error.isError(), qPrintable(s.error.code + QLatin1Char(' ') + s.error.message));
        QVERIFY(s.target);
        QCOMPARE(s.target->name, QStringLiteral("report.txt"));

        const QString temp = host.pendingSavePath(s.target->id);
        QVERIFY(SaveRecords::isSaveFileName(QFileInfo(temp).fileName()));
        QCOMPARE(QFileInfo(temp).absolutePath(), QFileInfo(chosen).absolutePath());
        QVERIFY(QFileInfo(temp).fileName().startsWith(QStringLiteral(".report.txt.logos-basecamp-save-")));
        QCOMPARE(m_records->recorded(), QStringList{temp});
        const auto opened = m_fake->opened();
        QCOMPARE(opened.size(), std::size_t{1});
        QVERIFY(opened[0].write);
        QCOMPARE(opened[0].accessMode, O_WRONLY);
        QVERIFY(S_ISREG(opened[0].st.st_mode));
        QCOMPARE(opened[0].st.st_mode & 0777, mode_t(0600));
        QCOMPARE(opened[0].st.st_nlink, nlink_t(1));
        QCOMPARE(opened[0].st.st_size, off_t(0));
        QCOMPARE(fileBytes(chosen), QByteArray("old"));

        QVERIFY(m_fake->writeInto(s.target->id, "new bytes"));
        bool committed = false;
        qv::HostError ce;
        host.commitSave(s.target->id, [&](qv::HostError e) {
            committed = true;
            ce = e;
        });
        QTRY_VERIFY(committed);
        QVERIFY2(!ce.isError(), qPrintable(ce.code + QLatin1Char(' ') + ce.message));
        QCOMPARE(fileBytes(chosen), QByteArray("new bytes"));
        QVERIFY(!QFile::exists(temp));
        QVERIFY(m_records->recorded().isEmpty());
        // The write id was closed (and answered) before the rename.
        QCOMPARE(m_fake->closed(), std::vector<std::uint64_t>{s.target->id});
        QVERIFY(host.pendingSavePath(s.target->id).isEmpty());
    }

    void anAbortRemovesTheNewFile()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const QString chosen = m_dir.filePath(QStringLiteral("keep.txt"));
        put(chosen, "kept");
        SaveResult s;
        host.saveFile({}, [&s](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
            s.target = t;
            s.error = e;
        });
        script.answer(chosen);
        QTRY_VERIFY(s.target);
        const QString temp = host.pendingSavePath(s.target->id);
        QVERIFY(QFile::exists(temp));
        m_fake->writeInto(s.target->id, "partial");
        host.abortSave(s.target->id);
        QVERIFY(!QFile::exists(temp));
        QCOMPARE(fileBytes(chosen), QByteArray("kept"));
        QVERIFY(m_records->recorded().isEmpty());
        QTRY_COMPARE(m_fake->closed(), std::vector<std::uint64_t>{s.target->id});

        // The host going away aborts what is left.
        SaveResult s2;
        {
            ShellViewHost other(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
            other.setActive(true);
            other.saveFile({}, [&s2](std::optional<qv::SaveTargetInfo> t, qv::HostError) { s2.target = t; });
            script.answer(chosen);
            QTRY_VERIFY(s2.target);
            QVERIFY(QFile::exists(other.pendingSavePath(s2.target->id)));
        }
        QVERIFY(m_records->recorded().isEmpty());
        QCOMPARE(QDir(m_dir.path()).entryList(QDir::Files | QDir::Hidden).filter(QStringLiteral("logos-basecamp-save")),
                 QStringList());
    }

    // Planted: the new file's name now holds another file. The commit is refused, the chosen file is
    // unchanged, and the other file is not removed (it is not the shell's). Control: the commit above.
    void aSwappedNewFileIsRefused()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const QString chosen = m_dir.filePath(QStringLiteral("target.txt"));
        put(chosen, "original");
        SaveResult s;
        host.saveFile({}, [&s](std::optional<qv::SaveTargetInfo> t, qv::HostError) { s.target = t; });
        script.answer(chosen);
        QTRY_VERIFY(s.target);
        const QString temp = host.pendingSavePath(s.target->id);
        const QString other = m_dir.filePath(QStringLiteral("planted.txt"));
        put(other, "planted");
        QCOMPARE(::rename(QFile::encodeName(other).constData(), QFile::encodeName(temp).constData()), 0);

        qv::HostError ce;
        bool called = false;
        host.commitSave(s.target->id, [&](qv::HostError e) {
            called = true;
            ce = e;
        });
        QTRY_VERIFY(called);
        QCOMPARE(ce.code, QStringLiteral("BAD_FILE"));
        QCOMPARE(fileBytes(chosen), QByteArray("original"));
        QCOMPARE(fileBytes(temp), QByteArray("planted"));
        QVERIFY(m_records->recorded().isEmpty());
        QFile::remove(temp);
    }

    // Relay-write-frame draft 3 (Fable's W2): the shell renames only a file whose write did not fail
    // and whose length by its own descriptor is what the instance wrote. Planted, each: a failed
    // write, a length the file does not have, and an end the relay no longer keeps. The chosen file
    // stays, and the new file goes. Control: aSaveIsANewFileRenamedOverTheChosenOne.
    void aSaveIsRenamedOnlyWhole()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const QString chosen = m_dir.filePath(QStringLiteral("whole.txt"));
        put(chosen, "original");
        const auto plant = [&](const std::function<void(std::uint64_t)>& how, const QString& expected) {
            SaveResult s;
            host.saveFile({}, [&s](std::optional<qv::SaveTargetInfo> t, qv::HostError) { s.target = t; });
            script.answer(chosen);
            QTRY_VERIFY(s.target);
            const QString temp = host.pendingSavePath(s.target->id);
            QVERIFY(m_fake->writeInto(s.target->id, "partial download"));
            how(s.target->id);
            qv::HostError ce;
            host.commitSave(s.target->id, [&](qv::HostError e) { ce = e; });
            QTRY_COMPARE(ce.code, QStringLiteral("BAD_FILE"));
            QVERIFY2(ce.message.contains(expected), qPrintable(ce.message));
            QCOMPARE(fileBytes(chosen), QByteArray("original"));
            QVERIFY(!QFile::exists(temp));
            QVERIFY(m_records->recorded().isEmpty());
            QVERIFY(host.pendingSavePath(s.target->id).isEmpty());
        };
        plant([this](std::uint64_t id) { m_fake->markFailed(id); }, QStringLiteral("failed"));
        plant([this](std::uint64_t id) { m_fake->claimWritten(id, 4); }, QStringLiteral("holds 16 bytes, but the view instance wrote 4"));
        plant([this](std::uint64_t id) { m_fake->forgetEnd(id); }, QStringLiteral("did not say how long"));
    }

    // Q7 (Fable's QML step-1 review): the window never waits on the app's view instance. Planted: an
    // instance that holds its answers. Each step returns at once and the shell stays BUSY; the answers,
    // let go, finish each one. Control: the rows above, answered at once.
    void theWindowNeverWaitsOnTheViewInstance()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const QString chosen = m_dir.filePath(QStringLiteral("held.txt"));
        put(chosen, "before");
        QElapsedTimer t;

        // The new file passed for a save: file_opened held.
        m_fake->hold();
        SaveResult s;
        host.saveFile({}, [&s](std::optional<qv::SaveTargetInfo> target, qv::HostError e) {
            s.called = true;
            s.target = target;
            s.error = e;
        });
        t.start();
        script.answer(chosen);
        QVERIFY2(t.elapsed() < 1000, qPrintable(QStringLiteral("the window waited %1 ms for file_opened").arg(t.elapsed())));
        QVERIFY(!s.called);
        SaveResult busy;
        host.saveFile({}, [&busy](std::optional<qv::SaveTargetInfo>, qv::HostError e) {
            busy.called = true;
            busy.error = e;
        });
        QCOMPARE(busy.error.code, QStringLiteral("BUSY"));
        m_fake->release();
        QTRY_VERIFY(s.called);
        QVERIFY2(s.target, qPrintable(s.error.code + QLatin1Char(' ') + s.error.message));
        const std::uint64_t id = s.target->id;

        // The commit's close: file_closed held. A second commit of the file is BUSY, and an abort
        // while it waits leaves the file to the commit.
        QVERIFY(m_fake->writeInto(id, "after"));
        m_fake->hold();
        bool committed = false;
        qv::HostError ce;
        t.restart();
        host.commitSave(id, [&](qv::HostError e) {
            committed = true;
            ce = e;
        });
        QVERIFY2(t.elapsed() < 1000, qPrintable(QStringLiteral("the window waited %1 ms for file_closed").arg(t.elapsed())));
        QVERIFY(!committed);
        qv::HostError again;
        host.commitSave(id, [&again](qv::HostError e) { again = e; });
        QCOMPARE(again.code, QStringLiteral("BUSY"));
        host.abortSave(id);
        m_fake->release();
        QTRY_VERIFY(committed);
        QVERIFY2(!ce.isError(), qPrintable(ce.code + QLatin1Char(' ') + ce.message));
        QCOMPARE(fileBytes(chosen), QByteArray("after"));
        QVERIFY(m_records->recorded().isEmpty());

        // A file passed for a pick, held, and the view gone before the answer: the instance closes
        // what it opened, and nobody is answered.
        const QString picked = m_dir.filePath(QStringLiteral("held-pick.txt"));
        put(picked, "x");
        m_fake->hold();
        PickResult r;
        {
            ShellViewHost gone(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
            gone.setActive(true);
            gone.pickFile({}, [&r](std::optional<qv::PickedFile> f, qv::HostError e) {
                r.called = true;
                r.file = f;
                r.error = e;
            });
            t.restart();
            script.answer(picked);
            QVERIFY2(t.elapsed() < 1000, qPrintable(QStringLiteral("the window waited %1 ms for a pick").arg(t.elapsed())));
        }
        QTRY_COMPARE(m_fake->opened().size(), std::size_t{2});
        const std::uint64_t pickedId = m_fake->opened().back().id;
        m_fake->release();
        const auto closedIt = [this, pickedId] {
            const auto c = m_fake->closed();
            return std::find(c.begin(), c.end(), pickedId) != c.end();
        };
        QTRY_VERIFY(closedIt());
        QVERIFY(!r.called);
    }

    // V5 (Fable's confinement review): a view's closes take one of the pool's eight threads at a time.
    // A view whose instance holds its answers asks to close 200 ids. Another app's pick, on its own
    // instance, is answered at once, and one close of the first view is on the wire. Let go, the
    // closes run in order, each id once, up to the 64 that wait; the rest are dropped. Planted control
    // (each close straight to the pool, as Q7 had it): the other app's pick waits behind the held
    // closes and is not answered within 3 s; the test fails there. The bound is per view: eight slow
    // views open at once can still hold the pool (a known limit, written at ViewCloses).
    void aViewsClosesTakeOneOfThePoolsThreads()
    {
        ScriptedDialogs script;
        ShellViewHost slow(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        m_fake->hold();
        slow.closeFile(1);
        QTRY_COMPARE(m_fake->closed().size(), std::size_t{1});
        for (std::uint64_t id = 2; id <= 200; ++id) slow.closeFile(id);
        slow.closeFile(2);  // waiting already: asked once

        FakeViewInstance other("view:other");
        QVERIFY(other.listen());
        QString err;
        auto otherConnection = logos::lcn::ViewConnection::open(QStringLiteral("other"), other.path(),
                                                                QStringLiteral("view:other"), 3000, &err);
        QVERIFY2(otherConnection, qPrintable(err));
        ScriptedDialogs otherScript;
        ShellViewHost host(QStringLiteral("other"), otherConnection, m_records.get(), otherScript.dialogs());
        host.setActive(true);
        const QString picked = m_dir.filePath(QStringLiteral("other.txt"));
        put(picked, "x");
        PickResult r;
        host.pickFile({}, [&r](std::optional<qv::PickedFile> f, qv::HostError e) {
            r.called = true;
            r.file = f;
            r.error = e;
        });
        QElapsedTimer t;
        t.start();
        otherScript.answer(picked);
        QTRY_VERIFY_WITH_TIMEOUT(r.called, 3000);
        QVERIFY2(r.file, qPrintable(r.error.code + QLatin1Char(' ') + r.error.message));
        qWarning().noquote() << "the other app's pick, with the first view's closes held:" << t.elapsed() << "ms";
        QCOMPARE(m_fake->closed().size(), std::size_t{1});

        m_fake->release();
        QTRY_COMPARE(m_fake->closed().size(), std::size_t{65});
        QTest::qWait(300);
        const auto closed = m_fake->closed();
        QCOMPARE(closed.size(), std::size_t{65});
        for (std::size_t i = 0; i < closed.size(); ++i) QCOMPARE(closed[i], std::uint64_t{i + 1});
    }

    void theCleanupAtStartRemovesOnlyTheShellsFiles()
    {
        const QString ours = m_dir.filePath(QStringLiteral(".a.txt.logos-basecamp-save-0123456789ab"));
        const QString linked = m_dir.filePath(QStringLiteral(".b.txt.logos-basecamp-save-0123456789ab"));
        const QString secondName = m_dir.filePath(QStringLiteral("b-second-name.txt"));
        const QString otherName = m_dir.filePath(QStringLiteral("notes.txt"));
        const QString folder = m_dir.filePath(QStringLiteral(".c.logos-basecamp-save-0123456789ab"));
        // §7 l.705's control (Fable's step-1 review): a file with the pattern that the shell never
        // recorded is not the shell's, and stays.
        const QString unrecorded = m_dir.filePath(QStringLiteral(".d.txt.logos-basecamp-save-0123456789ab"));
        put(unrecorded, "w");
        QVERIFY(SaveRecords::isSaveFileName(QFileInfo(unrecorded).fileName()));
        put(ours, "x");
        put(linked, "y");
        QCOMPARE(::link(QFile::encodeName(linked).constData(), QFile::encodeName(secondName).constData()), 0);
        put(otherName, "z");
        QVERIFY(QDir().mkpath(folder));
        for (const QString& p : {ours, linked, otherName, folder}) QVERIFY(m_records->add(p));

        const QStringList removed = m_records->cleanupAtStart();
        QCOMPARE(removed, QStringList{ours});
        QVERIFY(!QFile::exists(ours));
        QVERIFY(QFile::exists(linked));
        QVERIFY(QFile::exists(otherName));
        QVERIFY(QFileInfo(folder).isDir());
        QVERIFY(QFile::exists(unrecorded));
        QVERIFY(m_records->recorded().isEmpty());
    }

    // The shell checks the shape again (a view host out of process may send anything), before the
    // in-front rule and before any dialog.
    void theShellChecksTheShapeAgain()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const auto pickCode = [&host](const qv::PickRequest& r) {
            QString code = QStringLiteral("<none>");
            host.pickFile(r, [&code](std::optional<qv::PickedFile>, qv::HostError e) { code = e.code; });
            return code;
        };
        const auto saveCode = [&host](const qv::SaveRequest& r) {
            QString code = QStringLiteral("<none>");
            host.saveFile(r, [&code](std::optional<qv::SaveTargetInfo>, qv::HostError e) { code = e.code; });
            return code;
        };
        const auto filter = [](QString name, QStringList patterns) { return qv::FileFilter{name, patterns}; };
        qv::PickRequest p;
        p.filters = {filter(QStringLiteral("Text"), {QStringLiteral("*.tx t")})};
        QCOMPARE(pickCode(p), QStringLiteral("INVALID_PARAMS"));
        p.filters = {filter(QStringLiteral("Text"), {})};
        QCOMPARE(pickCode(p), QStringLiteral("INVALID_PARAMS"));
        p.filters = {filter(QStringLiteral("Text"), {QStringLiteral("*")})};
        QCOMPARE(pickCode(p), QStringLiteral("INVALID_PARAMS"));
        p.filters = {};
        p.title = QString(129, QLatin1Char('x'));
        QCOMPARE(pickCode(p), QStringLiteral("INVALID_PARAMS"));
        p.title = QStringLiteral("a\nb");
        QCOMPARE(pickCode(p), QStringLiteral("INVALID_PARAMS"));
        for (int i = 0; i < 9; ++i) p.filters << filter(QStringLiteral("F"), {QStringLiteral("*.a")});
        p.title.clear();
        QCOMPARE(pickCode(p), QStringLiteral("INVALID_PARAMS"));
        qv::SaveRequest s;
        s.name = QStringLiteral("../x.txt");
        QCOMPARE(saveCode(s), QStringLiteral("INVALID_PARAMS"));
        s.name = QStringLiteral("a\\b.txt");
        QCOMPARE(saveCode(s), QStringLiteral("INVALID_PARAMS"));
        QCOMPARE(script.opened, 0);
        // Control: the largest allowed shape reaches the dialog.
        p.filters.removeLast();
        p.title = QString(128, QLatin1Char('x'));
        QCOMPARE(pickCode(p), QStringLiteral("<none>"));
        QCOMPARE(script.opened, 1);
        script.answer(QString());
    }

    // The shell-drawn prompt (§3.9): its shape checked again, the in-front rule, one at a time, the app
    // named by the shell, a cancel, and the values handed over only for the call.
    void thePromptIsTheShells()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);
        const auto codeOf = [&host](const qv::PromptRequest& r) {
            QString code = QStringLiteral("<none>");
            host.prompt(r, [&code](qv::SecretValues* v, qv::HostError e) {
                code = v ? QStringLiteral("<values>") : e.code;
            });
            return code;
        };
        qv::PromptRequest r = onePassphrase();
        r.fields.clear();
        QCOMPARE(codeOf(r), QStringLiteral("INVALID_PARAMS"));
        r = onePassphrase();
        for (int i = 0; i < 4; ++i) r.fields << qv::PromptField{QStringLiteral("f%1").arg(i), QString(), false, 0};
        QCOMPARE(codeOf(r), QStringLiteral("INVALID_PARAMS"));
        r = onePassphrase();
        r.fields << r.fields.first();
        QCOMPARE(codeOf(r), QStringLiteral("INVALID_PARAMS"));
        r = onePassphrase();
        r.fields[0].label = QString(65, QLatin1Char('x'));
        QCOMPARE(codeOf(r), QStringLiteral("INVALID_PARAMS"));
        r = onePassphrase();
        r.text = QString(1025, QLatin1Char('x'));
        QCOMPARE(codeOf(r), QStringLiteral("INVALID_PARAMS"));
        r = onePassphrase();
        r.title = QString::fromLatin1("a\x1b" "b");
        QCOMPARE(codeOf(r), QStringLiteral("INVALID_PARAMS"));
        QCOMPARE(script.prompts, 0);

        host.setActive(false);
        QCOMPARE(codeOf(onePassphrase()), QStringLiteral("NOT_ACTIVE"));
        host.setActive(true);

        // Typed: the call gets the values, as bytes, while it runs.
        QByteArray seen;
        bool answered = false;
        host.prompt(onePassphrase(), [&](qv::SecretValues* v, qv::HostError e) {
            answered = true;
            QVERIFY2(v, qPrintable(e.code));
            QCOMPARE(v->size(), std::size_t{1});
            seen = QByteArray(reinterpret_cast<const char*>(v->at(0).data()), static_cast<qsizetype>(v->at(0).size()));
        });
        QCOMPARE(script.prompts, 1);
        QCOMPARE(script.lastAppLabel, QStringLiteral("demo"));
        QCOMPARE(script.lastPrompt.title, QStringLiteral("Unlock"));
        QCOMPARE(codeOf(onePassphrase()), QStringLiteral("BUSY"));
        script.type(QStringList{QStringLiteral("correct horse")});
        QVERIFY(answered);
        QCOMPARE(seen, QByteArray("correct horse"));

        // Cancelled; and a sheet that gives the wrong number of values.
        QString code;
        host.prompt(onePassphrase(), [&](qv::SecretValues*, qv::HostError e) { code = e.code; });
        script.type(std::nullopt);
        QCOMPARE(code, QStringLiteral("CANCELLED"));
        host.prompt(onePassphrase(), [&](qv::SecretValues*, qv::HostError e) { code = e.code; });
        script.type(QStringList{QStringLiteral("a"), QStringLiteral("b")});
        QCOMPARE(code, QStringLiteral("UNAVAILABLE"));
    }

    // Q5 (Fable's step-1 review): a dialog left open when the view stops being in front would be answered
    // for a view the person no longer sees, and one left open when its host goes answers nobody. Each
    // closes, as cancelled. Planted controls: staying in front closes nothing; a dialog that answered
    // is not closed again.
    void anOpenDialogClosesWhenTheViewLeavesTheFront()
    {
        ScriptedDialogs script;
        ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
        host.setActive(true);

        PickResult picked;
        host.pickFile({}, [&picked](std::optional<qv::PickedFile> f, qv::HostError e) {
            picked.called = true;
            picked.file = f;
            picked.error = e;
        });
        QString prompted = QStringLiteral("<none>");
        host.prompt(onePassphrase(), [&prompted](qv::SecretValues* v, qv::HostError e) {
            prompted = v ? QStringLiteral("<values>") : e.code;
        });
        QCOMPARE(script.opened, 1);
        QCOMPARE(script.prompts, 1);
        host.setActive(true);  // still in front: nothing closes
        QCOMPARE(script.closed, 0);
        QVERIFY(!picked.called);

        host.setActive(false);
        QCOMPARE(script.closed, 2);
        QVERIFY(picked.called);
        QCOMPARE(picked.error.code, QStringLiteral("CANCELLED"));
        QCOMPARE(prompted, QStringLiteral("CANCELLED"));

        // In front again, the view may ask again: neither kind is BUSY.
        host.setActive(true);
        SaveResult saved;
        host.saveFile({}, [&saved](std::optional<qv::SaveTargetInfo> t, qv::HostError e) {
            saved.called = true;
            saved.target = t;
            saved.error = e;
        });
        QCOMPARE(script.opened, 2);
        QVERIFY(!saved.called);
        host.setActive(false);
        QCOMPARE(script.closed, 3);
        QCOMPARE(saved.error.code, QStringLiteral("CANCELLED"));
        QVERIFY(m_records->recorded().isEmpty());

        // A dialog the person answered is not closed again.
        host.setActive(true);
        host.prompt(onePassphrase(), [&prompted](qv::SecretValues* v, qv::HostError e) {
            prompted = v ? QStringLiteral("<values>") : e.code;
        });
        script.type(QStringList{QStringLiteral("pw")});
        QCOMPARE(prompted, QStringLiteral("<values>"));
        host.setActive(false);
        QCOMPARE(script.closed, 3);
    }

    void anOpenDialogClosesWhenItsHostGoes()
    {
        ScriptedDialogs script;
        bool answered = false;
        {
            ShellViewHost host(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
            host.setActive(true);
            host.prompt(onePassphrase(), [&answered](qv::SecretValues*, qv::HostError) { answered = true; });
            QCOMPARE(script.prompts, 1);
            QCOMPARE(script.closed, 0);
        }
        QCOMPARE(script.closed, 1);  // the sheet is gone
        QVERIFY(!script.typing);
        QVERIFY(!answered);  // and its cancel answered nobody: the host had gone
    }

    void theFilterTextKeepsNoSmuggledPattern()
    {
        const QStringList text = ShellFileDialogs::nameFilters(
            {qv::FileFilter{QStringLiteral("Images (*);;All (*)"), {QStringLiteral("*.png"), QStringLiteral("*.jpg")}},
             qv::FileFilter{QString(), {QStringLiteral("*.txt")}}});
        QCOMPARE(text, (QStringList{QStringLiteral("Images *All * (*.png *.jpg)"), QStringLiteral("*.txt (*.txt)")}));
    }

    // The relay answers a hello NOT_READY while the role is still taken after a close: it tears the
    // last connection down first, up to 5 s with calls in flight (logosd DAEMON.md §7c). "Restart View"
    // greets right after killing the old host. Both roles' hellos are retried, each on a new
    // connection, until the role is free (Fable's logosd v0.6.2 review, addendum).
    void aRoleStillTakenIsRetried()
    {
        FakeViewInstance held("view:held");
        QVERIFY(held.listen());
        held.refuseHellos(3);
        QString err;
        auto vc = logos::lcn::ViewConnection::open(QStringLiteral("held"), held.path(), QStringLiteral("view:held"),
                                                   logos::lcn::ViewConnection::kRoleFreeMs, &err);
        QVERIFY2(vc, qPrintable(err));
        QCOMPARE(held.hellos(), 4);  // the shell hello: three refused, the fourth ready

        held.refuseHellos(2);
        const int fd = vc->greetedViewFd(QByteArray(), logos::lcn::ViewConnection::kRoleFreeMs, &err);
        QVERIFY2(fd >= 0, qPrintable(err));
        ::close(fd);
        QCOMPARE(held.hellos(), 7);  // the view hello: two refused, the third ready
        QVERIFY(vc->isOpen());       // a passing refusal ends nothing
    }

    // Any other refusal is final at once: one hello, no retry, and its message is kept.
    void anotherRefusalIsFinal()
    {
        FakeViewInstance busy("view:busy");
        QVERIFY(busy.listen());
        busy.refuseHellos(1, /*code=*/4);
        QString err;
        QElapsedTimer t;
        t.start();
        auto vc = logos::lcn::ViewConnection::open(QStringLiteral("busy"), busy.path(), QStringLiteral("view:busy"),
                                                   logos::lcn::ViewConnection::kRoleFreeMs, &err);
        QVERIFY(!vc);
        QVERIFY2(err.contains(QStringLiteral("refused")), qPrintable(err));
        QCOMPARE(busy.hellos(), 1);
        QVERIFY2(t.elapsed() < 2000, qPrintable(QString::number(t.elapsed())));
    }

    // A role still taken when the caller's time runs out fails with the relay's own answer.
    void aRoleTakenPastTheDeadlineFails()
    {
        FakeViewInstance stuck("view:stuck");
        QVERIFY(stuck.listen());
        stuck.refuseHellos(1000);
        QString err;
        QElapsedTimer t;
        t.start();
        auto vc = logos::lcn::ViewConnection::open(QStringLiteral("stuck"), stuck.path(), QStringLiteral("view:stuck"),
                                                   400, &err);
        QVERIFY(!vc);
        QVERIFY2(err.contains(QStringLiteral("already open")), qPrintable(err));
        QVERIFY(stuck.hellos() > 1);
        QVERIFY2(t.elapsed() < 3000, qPrintable(QString::number(t.elapsed())));
    }
};

QTEST_MAIN(ShellViewHostTest)
#include "shell_view_host_test.moc"

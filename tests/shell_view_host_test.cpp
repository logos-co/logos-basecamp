// srcdeps: views/ShellViewHost.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp
//
// Basecamp's `Host` services (QML surface design §3.1, §3.8; step 1), against a fake view instance on a
// unix socket that takes the shell connection's `file` and `close_file` frames, receives each
// descriptor by SCM_RIGHTS, and writes into a write file as the relay would for a download:
// - the in-front rule: NOT_ACTIVE unless in front, BUSY while one of the same kind is open, CANCELLED;
// - a pick passes the chosen file read-only and answers its id, name and size;
// - a save target is a new file beside the chosen one, owner-only from its open (whatever the umask),
//   size 0, one link, passed O_WRONLY, recorded before the open; its commit closes the write id first,
//   then replaces the chosen file; an abort removes it; a new file swapped for another is refused and
//   the other is left alone;
// - the cleanup at start removes only recorded files that are still the shell's;
// - the dialog's filter text keeps no pattern a view smuggles in a filter's name.

#include "../app/lcn/ViewConnection.h"
#include "../app/lcn/ViewPairs.h"
#include "../app/views/ShellViewHost.h"

#include <logos/qt/ui_view_client.hpp>
#include <logos/sdk/cbor.hpp>

#include <QDir>
#include <QFile>
#include <QTemporaryDir>
#include <QtTest>

#include <fcntl.h>
#include <poll.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>

#include <atomic>
#include <deque>
#include <mutex>
#include <optional>
#include <thread>

namespace uv = logos::qt::uiview;
namespace qv = logos::qt::view;
using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;
using logos::views::SaveRecords;
using logos::views::ShellFileDialogs;
using logos::views::ShellViewHost;

namespace {

Value t(std::string_view s) { return Value::text(s); }
Value u(std::uint64_t n) { return Value::uint(n); }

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
    };

    explicit FakeViewInstance(std::string instance) : m_instance(std::move(instance)) {}
    ~FakeViewInstance()
    {
        m_stop = true;
        if (m_thread.joinable()) m_thread.join();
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
            if (o.id == id && o.fd >= 0)
                return ::pwrite(o.fd, bytes.constData(), bytes.size(), 0) == bytes.size();
        return false;
    }

private:
    bool send(int fd, Value msg)
    {
        const auto body = logos::sdk::cbor::encode(
            Value::map({Entry{t("msg"), std::move(msg)}, Entry{t("protocol"), t(uv::kProtocol)}}));
        const auto bytes = uv::withLengthPrefix(body);
        return ::write(fd, bytes.data(), bytes.size()) == static_cast<ssize_t>(bytes.size());
    }

    void handle(int conn, const Value& msg)
    {
        const Value* op = msg.find("op");
        const std::string o = op && op->is(Kind::Text) ? std::string(op->text_view()) : std::string();
        const Value* req = msg.find("req_id");
        const std::uint64_t reqId = req ? req->arg() : 0;
        if (o == "hello") {
            send(conn, Value::map({Entry{t("ev"), t("ready")}, Entry{t("role"), t("shell")},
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
            send(conn, Value::map({Entry{t("ev"), t("file_opened")}, Entry{t("req_id"), u(reqId)},
                                   Entry{t("file_id"), u(rec.id)}, Entry{t("size"), u(rec.st.st_size)}}));
        } else if (o == "close_file") {
            const Value* id = msg.find("file_id");
            const std::uint64_t fileId = id ? id->arg() : 0;
            {
                std::lock_guard<std::mutex> l(m_mu);
                m_closed.push_back(fileId);
                for (auto& rec : m_opened)
                    if (rec.id == fileId && rec.fd >= 0) {
                        ::close(rec.fd);
                        rec.fd = -1;
                    }
            }
            send(conn, Value::map({Entry{t("ev"), t("file_closed")}, Entry{t("req_id"), u(reqId)},
                                   Entry{t("file_id"), u(fileId)}}));
        }
    }

    void serve(int conn)
    {
        std::vector<std::uint8_t> rx;
        while (!m_stop) {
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
                if (dec && dec->is(Kind::Map) && dec->find("msg")) handle(conn, *dec->find("msg"));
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
            serve(conn);
            ::close(conn);
        }
    }

    std::string m_instance;
    std::string m_dir;
    std::string m_path;
    int m_listen = -1;
    std::thread m_thread;
    std::atomic<bool> m_stop{false};
    std::mutex m_mu;
    std::deque<int> m_fds;
    std::vector<Opened> m_opened;
    std::vector<std::uint64_t> m_closed;
    std::uint64_t m_next = 41;
};

// Dialogs the test answers: each request waits until answer() is called.
struct ScriptedDialogs {
    std::optional<ShellFileDialogs::Chosen> pending;
    int opened = 0;
    qv::PickRequest lastPick;
    qv::SaveRequest lastSave;

    ShellFileDialogs dialogs()
    {
        ShellFileDialogs d;
        d.pick = [this](QWidget*, const qv::PickRequest& r, ShellFileDialogs::Chosen c) {
            ++opened;
            lastPick = r;
            pending = std::move(c);
        };
        d.save = [this](QWidget*, const qv::SaveRequest& r, ShellFileDialogs::Chosen c) {
            ++opened;
            lastSave = r;
            pending = std::move(c);
        };
        return d;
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
        host.prompt({}, [&prompted](qv::SecretValues* v, qv::HostError e) {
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
        QVERIFY(r.called);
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
        QCOMPARE(m_fake->closed(), std::vector<std::uint64_t>{opened[0].id});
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
        QVERIFY(s.called);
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
        QVERIFY(committed);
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
        QVERIFY(s.target);
        const QString temp = host.pendingSavePath(s.target->id);
        QVERIFY(QFile::exists(temp));
        m_fake->writeInto(s.target->id, "partial");
        host.abortSave(s.target->id);
        QVERIFY(!QFile::exists(temp));
        QCOMPARE(fileBytes(chosen), QByteArray("kept"));
        QVERIFY(m_records->recorded().isEmpty());
        QCOMPARE(m_fake->closed(), std::vector<std::uint64_t>{s.target->id});

        // The host going away aborts what is left.
        SaveResult s2;
        {
            ShellViewHost other(QStringLiteral("demo"), m_connection, m_records.get(), script.dialogs());
            other.setActive(true);
            other.saveFile({}, [&s2](std::optional<qv::SaveTargetInfo> t, qv::HostError) { s2.target = t; });
            script.answer(chosen);
            QVERIFY(s2.target);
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
        QVERIFY(s.target);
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
        QVERIFY(called);
        QCOMPARE(ce.code, QStringLiteral("BAD_FILE"));
        QCOMPARE(fileBytes(chosen), QByteArray("original"));
        QCOMPARE(fileBytes(temp), QByteArray("planted"));
        QVERIFY(m_records->recorded().isEmpty());
        QFile::remove(temp);
    }

    void theCleanupAtStartRemovesOnlyTheShellsFiles()
    {
        const QString ours = m_dir.filePath(QStringLiteral(".a.txt.logos-basecamp-save-0123456789ab"));
        const QString linked = m_dir.filePath(QStringLiteral(".b.txt.logos-basecamp-save-0123456789ab"));
        const QString secondName = m_dir.filePath(QStringLiteral("b-second-name.txt"));
        const QString otherName = m_dir.filePath(QStringLiteral("notes.txt"));
        const QString folder = m_dir.filePath(QStringLiteral(".c.logos-basecamp-save-0123456789ab"));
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

    void theFilterTextKeepsNoSmuggledPattern()
    {
        const QStringList text = ShellFileDialogs::nameFilters(
            {qv::FileFilter{QStringLiteral("Images (*);;All (*)"), {QStringLiteral("*.png"), QStringLiteral("*.jpg")}},
             qv::FileFilter{QString(), {QStringLiteral("*.txt")}}});
        QCOMPARE(text, (QStringList{QStringLiteral("Images *All * (*.png *.jpg)"), QStringLiteral("*.txt (*.txt)")}));
    }
};

QTEST_MAIN(ShellViewHostTest)
#include "shell_view_host_test.moc"

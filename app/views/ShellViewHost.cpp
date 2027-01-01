#include "views/ShellViewHost.h"

#include "lcn/ViewConnection.h"
#include <lcn/qt/SandboxImages.h>
#include "views/DialogFolder.h"
#include "views/ShellPromptDialog.h"

#include <logos/sdk/wipe.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSaveFile>
#include <QThreadPool>
#include <QWidget>

#include <algorithm>
#include <cerrno>
#include <cstring>
#include <deque>
#include <mutex>
#include <utility>

#if defined(Q_OS_UNIX)
#define SHELL_VIEW_HOST_HAS_POSIX 1
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace logos::views {

namespace qv = logos::qt::view;

namespace {

QString errnoText() { return QString::fromLocal8Bit(std::strerror(errno)); }

qv::HostError hostError(const char* code, const QString& message = QString())
{
    return qv::HostError{QString::fromLatin1(code), message};
}

#ifdef SHELL_VIEW_HOST_HAS_POSIX
// `path` is still the file `fd` opened: same device and inode, a regular file with one link.
bool sameFile(int fd, const QString& path)
{
    struct stat byFd{};
    struct stat byName{};
    if (::fstat(fd, &byFd) != 0) return false;
    if (::lstat(QFile::encodeName(path).constData(), &byName) != 0) return false;
    return S_ISREG(byName.st_mode) && byName.st_nlink == 1 && byFd.st_dev == byName.st_dev &&
           byFd.st_ino == byName.st_ino;
}
#endif

SaveRecords* g_shared = nullptr;

// The waits on the app's view instance (a file passed, a new file passed for a save, a close) run
// here, never on the window's thread (Fable's QML step-1 review, Q7): the instance answers for the
// app's own module, which in a confined host is an outside app's. One pool for the process; ending a
// view connection fails its waits at once, so the pool's end at exit does not wait long.
QThreadPool* instanceWaits()
{
    static QThreadPool pool;
    static const bool sized = [] {
        pool.setMaxThreadCount(8);
        return true;
    }();
    (void)sized;
    return &pool;
}

// Runs `work` off the window's thread and then `then(result)` on it (the application object's
// thread), whether or not the ShellViewHost that asked still exists: `then` checks that itself.
template <typename Work, typename Then>
void offTheWindowThread(Work work, Then then)
{
    instanceWaits()->start([work = std::move(work), then = std::move(then)]() mutable {
        auto result = work();
        QCoreApplication* app = QCoreApplication::instance();
        if (!app) return;
        QMetaObject::invokeMethod(app, [then, result]() mutable { then(result); }, Qt::QueuedConnection);
    });
}

}  // namespace

// V5 (Fable's confinement review): a view's closes on its instance. A view's close frame may name
// any id, and each close waits up to 5 s on the app's instance; sent straight to the pool, a view
// whose instance is slow could take all eight threads, so another app's pass or commit waited
// behind them, and queue closes without end. Now at most one close of a view is on the pool at a
// time, the next going to the back of the pool's queue after it; at most kWaitingCloses more wait,
// each id once [IMPL]. A close past that is dropped: the instance keeps that id open until the
// view's connection ends, which closes every id.
// A known limit (planning, 2026-12-10, on Fable's note): the bound is per view. Eight views open at
// once whose instances are all slow, each with its one close on the pool, still take all eight
// threads, and another app's pass or commit waits behind them, up to 5 s for each.
struct ViewCloses {
    static constexpr std::size_t kWaitingCloses = 64;

    QString appName;
    std::shared_ptr<logos::lcn::ViewConnection> connection;
    std::mutex mu;
    std::deque<std::uint64_t> waiting;
    bool onThePool = false;
    bool toldOfDrops = false;
};

namespace {

void runOneClose(const std::shared_ptr<ViewCloses>& closes)
{
    std::uint64_t id = 0;
    {
        std::lock_guard<std::mutex> l(closes->mu);
        if (closes->waiting.empty()) {
            closes->onThePool = false;
            return;
        }
        id = closes->waiting.front();
        closes->waiting.pop_front();
    }
    closes->connection->closeFile(id);
    {
        std::lock_guard<std::mutex> l(closes->mu);
        if (closes->waiting.empty()) {
            closes->onThePool = false;
            return;
        }
    }
    instanceWaits()->start([closes] { runOneClose(closes); });
}

// A wait whose answer nobody needs: the view instance closes a file id, after the view's closes
// before it.
void closeOnTheInstance(const std::shared_ptr<ViewCloses>& closes, std::uint64_t id)
{
    if (!closes || !closes->connection) return;
    {
        std::lock_guard<std::mutex> l(closes->mu);
        if (std::find(closes->waiting.begin(), closes->waiting.end(), id) != closes->waiting.end()) return;
        if (closes->waiting.size() >= ViewCloses::kWaitingCloses) {
            if (!closes->toldOfDrops) {
                closes->toldOfDrops = true;
                qWarning().noquote() << "basecamp:" << closes->appName << "asked to close more than"
                                     << ViewCloses::kWaitingCloses
                                     << "files while its view instance was slow to answer; the rest stay open"
                                        " until its view connection ends";
            }
            return;
        }
        closes->waiting.push_back(id);
        if (closes->onThePool) return;
        closes->onThePool = true;
    }
    instanceWaits()->start([closes] { runOneClose(closes); });
}

#ifdef SHELL_VIEW_HOST_HAS_POSIX
// A save's new file goes: removed if it is still the shell's, its descriptor closed, its record
// forgotten.
void removeNewFile(int fd, const QString& tempPath, SaveRecords* records)
{
    if (sameFile(fd, tempPath)) ::unlink(QFile::encodeName(tempPath).constData());
    ::close(fd);
    if (records) records->remove(tempPath);
}
#endif

QString checkText(const QString& text, int maxBytes, const char* what)
{
    if (text.toUtf8().size() > maxBytes) return QStringLiteral("%1 is over %2 bytes").arg(QLatin1String(what)).arg(maxBytes);
    for (const QChar c : text)
        if (c.category() == QChar::Other_Control) return QStringLiteral("%1 holds a control character").arg(QLatin1String(what));
    return {};
}

QString checkFilters(const QList<qv::FileFilter>& filters)
{
    static const QRegularExpression pattern(QStringLiteral("^\\*\\.[A-Za-z0-9]{1,16}$"));
    if (filters.size() > 8) return QStringLiteral("more than 8 filters");
    for (const qv::FileFilter& f : filters) {
        if (QString why = checkText(f.name, 64, "a filter's name"); !why.isEmpty()) return why;
        if (f.patterns.isEmpty() || f.patterns.size() > 8) return QStringLiteral("a filter needs 1 to 8 patterns");
        for (const QString& p : f.patterns)
            if (!pattern.match(p).hasMatch()) return QStringLiteral("a pattern is not *. and 1 to 16 letters or digits");
    }
    return {};
}

}  // namespace

QString ShellViewHost::checkPick(const qv::PickRequest& request)
{
    if (QString why = checkText(request.title, 128, "the title"); !why.isEmpty()) return why;
    return checkFilters(request.filters);
}

QString ShellViewHost::checkSave(const qv::SaveRequest& request)
{
    if (QString why = checkText(request.title, 128, "the title"); !why.isEmpty()) return why;
    // A file name, the last element only [IMPL: at most 255 bytes, the common file-name limit].
    if (QString why = checkText(request.name, 255, "the name"); !why.isEmpty()) return why;
    if (request.name.contains(QLatin1Char('/')) || request.name.contains(QLatin1Char('\\')))
        return QStringLiteral("the name is not a last path element");
    return checkFilters(request.filters);
}

// ── Dialogs ──────────────────────────────────────────────────────────────────

QStringList ShellFileDialogs::nameFilters(const QList<qv::FileFilter>& filters)
{
    static const QRegularExpression notInAName(QStringLiteral("[()\\[\\];\\r\\n\\t]"));
    QStringList out;
    for (const qv::FileFilter& f : filters) {
        QString name = QString(f.name).remove(notInAName).simplified();
        if (name.isEmpty()) name = f.patterns.join(QLatin1Char(' '));
        out << QStringLiteral("%1 (%2)").arg(name, f.patterns.join(QLatin1Char(' ')));
    }
    return out;
}

namespace {

// Closes `dialog` as a cancel, if it is still open.
ShellFileDialogs::Close closerOf(QDialog* dialog)
{
    return [dialog = QPointer<QDialog>(dialog)] {
        if (dialog) dialog->reject();
    };
}

ShellFileDialogs::Close openDialog(QFileDialog* dialog, ShellFileDialogs::Chosen chosen)
{
    dialog->setAttribute(Qt::WA_DeleteOnClose);
    dialog->setWindowModality(Qt::WindowModal);
    auto answered = std::make_shared<bool>(false);
    QObject::connect(dialog, &QFileDialog::fileSelected, dialog, [chosen, answered](const QString& path) {
        if (*answered) return;
        *answered = true;
        chosenInDialog(path);
        chosen(path);
    });
    QObject::connect(dialog, &QDialog::finished, dialog, [chosen, answered](int) {
        if (*answered) return;
        *answered = true;
        chosen(QString());
    });
    dialog->open();
    return closerOf(dialog);
}

}  // namespace

ShellFileDialogs ShellFileDialogs::platform()
{
    ShellFileDialogs d;
    d.pick = [](QWidget* parent, const qv::PickRequest& r, Chosen chosen) {
        auto* dialog = new QFileDialog(parent ? parent->window() : nullptr,
                                       r.title.isEmpty() ? QObject::tr("Open") : r.title, dialogFolder());
        dialog->setAcceptMode(QFileDialog::AcceptOpen);
        dialog->setFileMode(QFileDialog::ExistingFile);
        if (const QStringList filters = nameFilters(r.filters); !filters.isEmpty()) dialog->setNameFilters(filters);
        return openDialog(dialog, std::move(chosen));
    };
    d.save = [](QWidget* parent, const qv::SaveRequest& r, Chosen chosen) {
        auto* dialog = new QFileDialog(parent ? parent->window() : nullptr,
                                       r.title.isEmpty() ? QObject::tr("Save") : r.title, dialogFolder(/*saves=*/true));
        dialog->setAcceptMode(QFileDialog::AcceptSave);
        dialog->setFileMode(QFileDialog::AnyFile);
        if (const QStringList filters = nameFilters(r.filters); !filters.isEmpty()) dialog->setNameFilters(filters);
        if (!r.name.isEmpty()) dialog->selectFile(r.name);
        return openDialog(dialog, std::move(chosen));
    };
    d.prompt = [](QWidget* parent, const QString& appLabel, const qv::PromptRequest& r, Typed typed) {
        auto* dialog = new ShellPromptDialog(parent ? parent->window() : nullptr, appLabel, r);
        dialog->setAttribute(Qt::WA_DeleteOnClose);
        dialog->setWindowModality(Qt::WindowModal);
        // Once: a second reject (the host's close after the person's) finishes the sheet again.
        auto answered = std::make_shared<bool>(false);
        QObject::connect(dialog, &QDialog::finished, dialog, [dialog, typed, answered](int result) {
            if (*answered) return;
            *answered = true;
            if (result != QDialog::Accepted) return typed(nullptr);
            qv::SecretValues values = dialog->takeValues();
            typed(&values);
            for (auto& v : values) ::logos::sdk::wipe(v);
        });
        dialog->open();
        return closerOf(dialog);
    };
    return d;
}

// ── SaveRecords ──────────────────────────────────────────────────────────────

SaveRecords::SaveRecords(QString stateFile) : m_file(std::move(stateFile)) {}

QStringList SaveRecords::recorded() const
{
    QFile f(m_file);
    if (!f.open(QIODevice::ReadOnly)) return {};
    QStringList out;
    for (const QJsonValue& v : QJsonDocument::fromJson(f.readAll()).array())
        if (v.isString()) out << v.toString();
    return out;
}

bool SaveRecords::store(const QStringList& paths) const
{
    QDir().mkpath(QFileInfo(m_file).absolutePath());
    QSaveFile f(m_file);
    if (!f.open(QIODevice::WriteOnly)) return false;
    f.write(QJsonDocument(QJsonArray::fromStringList(paths)).toJson(QJsonDocument::Compact));
    return f.commit();
}

bool SaveRecords::add(const QString& path)
{
    QStringList paths = recorded();
    if (!paths.contains(path)) paths << path;
    return store(paths);
}

void SaveRecords::remove(const QString& path)
{
    QStringList paths = recorded();
    if (paths.removeAll(path) > 0) store(paths);
}

bool SaveRecords::isSaveFileName(const QString& fileName)
{
    static const QRegularExpression re(QStringLiteral("^\\..+\\.logos-basecamp-save-[0-9a-f]{12}$"));
    return re.match(fileName).hasMatch();
}

QStringList SaveRecords::cleanupAtStart()
{
    QStringList removed;
    for (const QString& path : recorded()) {
        if (!isSaveFileName(QFileInfo(path).fileName())) continue;
#ifdef SHELL_VIEW_HOST_HAS_POSIX
        struct stat st{};
        const QByteArray encoded = QFile::encodeName(path);
        if (::lstat(encoded.constData(), &st) != 0 || !S_ISREG(st.st_mode) || st.st_nlink != 1) continue;
        if (::unlink(encoded.constData()) == 0) removed << path;
#endif
    }
    store({});
    return removed;
}

SaveRecords* SaveRecords::shared() { return g_shared; }
void SaveRecords::setShared(SaveRecords* records) { g_shared = records; }

// ── ShellViewHost ────────────────────────────────────────────────────────────

ShellViewHost::ShellViewHost(QString appName, std::shared_ptr<logos::lcn::ViewConnection> connection,
                             SaveRecords* records, ShellFileDialogs dialogs, QObject* parent)
    : QObject(parent),
      m_appName(std::move(appName)),
      m_connection(std::move(connection)),
      m_closes(std::make_shared<ViewCloses>()),
      m_records(records),
      m_dialogs(std::move(dialogs))
{
    m_closes->appName = m_appName;
    m_closes->connection = m_connection;
}

ShellViewHost::~ShellViewHost()
{
    *m_alive = false;  // first: the dialogs' cancels below answer nobody
    closeDialogs();
    while (!m_saves.empty()) dropSave(m_saves.begin()->first);
}

void ShellViewHost::closeDialogs()
{
    // Moved out first: a close answers at once, and its answer clears the member.
    for (ShellFileDialogs::Close* member : {&m_closePick, &m_closeSave, &m_closePrompt})
        if (ShellFileDialogs::Close close = std::exchange(*member, nullptr)) close();
}

void ShellViewHost::setDialogParent(QWidget* widget) { m_dialogParent = widget; }
void ShellViewHost::setImages(::lcn::qt::sandbox::SandboxImages* images) { m_images = images; }

void ShellViewHost::setActive(bool active)
{
    if (m_active == active) return;
    m_active = active;
    // Q5 (Fable's step-1 review): the in-front rule held when the request came; a dialog left open
    // when the view stops being in front would be answered for a view the person no longer sees.
    if (!active) closeDialogs();
    emit activeChanged(active);
}

void ShellViewHost::pickFile(const qv::PickRequest& request, PickDone done)
{
    if (QString why = checkPick(request); !why.isEmpty()) return done(std::nullopt, hostError("INVALID_PARAMS", why));
    if (!m_active) return done(std::nullopt, hostError("NOT_ACTIVE", QStringLiteral("the view is not in front")));
    if (m_picking) return done(std::nullopt, hostError("BUSY", QStringLiteral("a file dialog of this view is open")));
    if (!m_dialogs.pick || !m_connection)
        return done(std::nullopt, hostError("UNAVAILABLE", QStringLiteral("no file dialog for this view")));
    m_picking = true;
    std::weak_ptr<bool> alive = m_alive;
    // Whether the dialog has answered, apart from m_picking: after a path, the pass keeps the view BUSY
    // (Q7) while the dialog is already closed (Q5 keeps only an open dialog's close).
    auto answered = std::make_shared<bool>(false);
    ShellFileDialogs::Close close = m_dialogs.pick(m_dialogParent, request, [this, alive, done, answered](const QString& path) {
        *answered = true;
        if (auto a = alive.lock(); !a || !*a) return;
        m_closePick = nullptr;
        if (path.isEmpty()) {
            m_picking = false;
            return done(std::nullopt, hostError("CANCELLED"));
        }
        // The pass waits on the view instance: off the window's thread (Q7). BUSY until it answers.
        struct Passed {
            QVariantMap file;
            QString error;
        };
        auto connection = m_connection;
        auto closes = m_closes;
        offTheWindowThread(
            [connection, path] {
                Passed p;
                p.file = connection->passPickedFile(path, &p.error);
                return p;
            },
            [this, alive, done, closes](const Passed& p) {
                const auto a = alive.lock();
                const std::uint64_t id = p.file.value(QStringLiteral("fileId")).toString().toULongLong();
                if (!a || !*a) {
                    // Nobody asks for it now: the instance closes it.
                    if (!p.file.isEmpty()) closeOnTheInstance(closes, id);
                    return;
                }
                m_picking = false;
                if (p.file.isEmpty()) return done(std::nullopt, hostError("BAD_FILE", p.error));
                qv::PickedFile file;
                file.id = id;
                file.name = p.file.value(QStringLiteral("filename")).toString();
                file.size = static_cast<std::uint64_t>(p.file.value(QStringLiteral("totalBytes")).toLongLong());
                done(file, {});
            });
    });
    if (!*answered) m_closePick = std::move(close);  // not when it answered at once
}

void ShellViewHost::saveFile(const qv::SaveRequest& request, SaveDone done)
{
    if (QString why = checkSave(request); !why.isEmpty()) return done(std::nullopt, hostError("INVALID_PARAMS", why));
    if (!m_active) return done(std::nullopt, hostError("NOT_ACTIVE", QStringLiteral("the view is not in front")));
    if (m_saving) return done(std::nullopt, hostError("BUSY", QStringLiteral("a save dialog of this view is open")));
    if (!m_dialogs.save || !m_connection || !m_records)
        return done(std::nullopt, hostError("UNAVAILABLE", QStringLiteral("no save dialog for this view")));
    m_saving = true;
    std::weak_ptr<bool> alive = m_alive;
    auto answered = std::make_shared<bool>(false);  // as in pickFile
    ShellFileDialogs::Close close = m_dialogs.save(m_dialogParent, request, [this, alive, done, answered](const QString& chosen) {
        *answered = true;
        if (auto a = alive.lock(); !a || !*a) return;
        // Every answer given here, before the instance is asked, ends the BUSY.
        m_saving = false;
        m_closeSave = nullptr;
        if (chosen.isEmpty()) return done(std::nullopt, hostError("CANCELLED"));
#ifndef SHELL_VIEW_HOST_HAS_POSIX
        return done(std::nullopt, hostError("UNAVAILABLE", QStringLiteral("saving from a view needs a POSIX system")));
#else
        const QFileInfo target(chosen);
        const QString name = target.fileName();
        if (name.isEmpty()) return done(std::nullopt, hostError("BAD_FILE", QStringLiteral("no file name was chosen")));
        const QString suffix =
            QString::number(QRandomGenerator::system()->generate64(), 16).rightJustified(16, QLatin1Char('0')).left(12);
        const QString temp = target.absolutePath() + QStringLiteral("/.") + name +
                             QStringLiteral(".logos-basecamp-save-") + suffix;
        // Recorded before the open, so a crash between the two still leaves a record.
        if (!m_records->add(temp))
            return done(std::nullopt, hostError("BAD_FILE", QStringLiteral("the shell cannot record the new file")));
        // Owner-only in the open itself: never an fchmod afterwards (relay-write-frame draft 2).
        const int fd = ::open(QFile::encodeName(temp).constData(), O_WRONLY | O_CREAT | O_EXCL | O_CLOEXEC, 0600);
        if (fd < 0) {
            const QString why = errnoText();
            m_records->remove(temp);
            return done(std::nullopt, hostError("BAD_FILE", QStringLiteral("cannot create the new file: ") + why));
        }
        // Passing it waits on the view instance: off the window's thread (Q7). BUSY until it answers.
        m_saving = true;
        auto connection = m_connection;
        auto closes = m_closes;
        SaveRecords* records = m_records;
        const QString chosenPath = target.absoluteFilePath();
        offTheWindowThread([connection, fd] { return connection->sendWriteFile(fd); },
                           [this, alive, done, closes, records, fd, temp, chosenPath,
                            name](const logos::qt::uiview::FileOpened& opened) {
                               const auto a = alive.lock();
                               const bool here = a && *a;
                               if (!opened.ok) {
                                   removeNewFile(fd, temp, records);
                                   if (!here) return;
                                   m_saving = false;
                                   const QString code =
                                       opened.code ? QString::fromLatin1(logos::qt::abi_error_name(opened.code).data())
                                                   : QStringLiteral("UNAVAILABLE");
                                   return done(std::nullopt, qv::HostError{code, QString::fromStdString(opened.message)});
                               }
                               if (!here) {
                                   // The view went while the instance opened it: nothing will be saved.
                                   closeOnTheInstance(closes, opened.file_id);
                                   removeNewFile(fd, temp, records);
                                   return;
                               }
                               m_saving = false;
                               m_saves[opened.file_id] = Save{fd, temp, chosenPath};
                               qv::SaveTargetInfo info;
                               info.id = opened.file_id;
                               info.name = name;
                               done(info, {});
                           });
#endif
    });
    if (!*answered) m_closeSave = std::move(close);
}

void ShellViewHost::commitSave(std::uint64_t id, CommitDone done)
{
#ifndef SHELL_VIEW_HOST_HAS_POSIX
    (void)id;
    done(hostError("UNAVAILABLE"));
#else
    const auto it = m_saves.find(id);
    if (it == m_saves.end()) return done(hostError("BAD_FILE", QStringLiteral("no save in progress for this file")));
    if (it->second.committing) return done(hostError("BUSY", QStringLiteral("this file is being saved")));
    it->second.committing = true;
    const Save s = it->second;
    // The order of relay-write-frame draft 3 ("The shell's order at SAVED"), off the window's thread:
    // step 1 waits on the view instance (Q7). The descriptor and the new file are the commit's alone
    // until it answers (dropSave leaves a committing save to it).
    struct Committed {
        bool ok = false;
        QString why;
        QString folderWarning;
    };
    auto connection = m_connection;
    SaveRecords* records = m_records;
    const QString appName = m_appName;
    std::weak_ptr<bool> alive = m_alive;
    offTheWindowThread(
        [connection, s, id] {
            Committed c;
            const auto fail = [&c](const QString& why) {
                c.why = why;
                return c;
            };
            // 1. The write id closed, `file_closed` answered within the shell's deadline: no write
            //    lands after it (every close is a barrier; Fable's W3).
            QString err;
            logos::qt::uiview::FileEnd end;
            if (!connection->closeFile(id, &err, &end))
                return fail(QStringLiteral("the view instance did not close the new file: ") + err);
            // 2. Whole, as the instance wrote it (Fable's W2): not failed, and its length by the
            //    shell's own descriptor is what the instance says it wrote.
            if (end.failed) return fail(QStringLiteral("a write into the new file failed"));
            if (!end.has_written) return fail(QStringLiteral("the view instance did not say how long the new file is"));
            struct stat st{};
            if (::fstat(s.fd, &st) != 0) return fail(QStringLiteral("cannot read the new file's length: ") + errnoText());
            if (static_cast<std::uint64_t>(st.st_size) != end.written)
                return fail(QStringLiteral("the new file holds %1 bytes, but the view instance wrote %2")
                                .arg(static_cast<qulonglong>(st.st_size))
                                .arg(static_cast<qulonglong>(end.written)));
            // 3. The new file is still the one the shell made (fstat of its descriptor against lstat
            //    of the name).
            if (!sameFile(s.fd, s.tempPath)) return fail(QStringLiteral("the new file is no longer the shell's own"));
            // 4. Its bytes on the disk.
#ifdef F_FULLFSYNC
            if (::fcntl(s.fd, F_FULLFSYNC) != 0 && ::fsync(s.fd) != 0)
#else
            if (::fsync(s.fd) != 0)
#endif
                return fail(QStringLiteral("cannot sync the new file: ") + errnoText());
            // 5. Over the chosen file.
            if (::rename(QFile::encodeName(s.tempPath).constData(), QFile::encodeName(s.chosenPath).constData()) != 0)
                return fail(QStringLiteral("cannot replace the chosen file: ") + errnoText());
            c.ok = true;
            // 6. The folder's entry on the disk.
            const int dir = ::open(QFile::encodeName(QFileInfo(s.chosenPath).absolutePath()).constData(),
                                   O_RDONLY | O_CLOEXEC | O_DIRECTORY);
            if (dir < 0 || ::fsync(dir) != 0) c.folderWarning = errnoText();
            if (dir >= 0) ::close(dir);
            return c;
        },
        [this, alive, done, s, id, records, appName](const Committed& c) {
            if (!c.folderWarning.isEmpty())
                qWarning().noquote() << "ShellViewHost:" << appName << "saved" << s.chosenPath
                                     << "but could not sync its folder:" << c.folderWarning;
            // A failed commit removes the new file (if it is still the shell's); a done one was renamed.
            // The write id was closed in step 1, or its close failed: it is not closed again.
            if (c.ok) {
                ::close(s.fd);
                if (records) records->remove(s.tempPath);
            } else {
                removeNewFile(s.fd, s.tempPath, records);
            }
            const auto a = alive.lock();
            if (!a || !*a) return;
            m_saves.erase(id);
            done(c.ok ? qv::HostError{} : hostError("BAD_FILE", c.why));
        });
#endif
}

void ShellViewHost::abortSave(std::uint64_t id) { dropSave(id); }

void ShellViewHost::dropSave(std::uint64_t id)
{
    const auto it = m_saves.find(id);
    if (it == m_saves.end()) return;
    const Save s = it->second;
    m_saves.erase(it);
    // A commit under way has the file: it removes it, or renames it, when the instance answers.
    if (s.committing) return;
    // The instance's close is not waited for (Q7): the new file goes now, and a write the instance
    // still makes lands in a file no name leads to.
    closeOnTheInstance(m_closes, id);
#ifdef SHELL_VIEW_HOST_HAS_POSIX
    removeNewFile(s.fd, s.tempPath, m_records);
#else
    if (m_records) m_records->remove(s.tempPath);
#endif
}

void ShellViewHost::closeFile(std::uint64_t id)
{
    if (m_saves.count(id)) return dropSave(id);
    closeOnTheInstance(m_closes, id);
}

void ShellViewHost::prompt(const qv::PromptRequest& request, PromptDone done)
{
    if (QString why = ShellPromptDialog::checkRequest(request); !why.isEmpty())
        return done(nullptr, hostError("INVALID_PARAMS", why));
    if (!m_active) return done(nullptr, hostError("NOT_ACTIVE", QStringLiteral("the view is not in front")));
    if (m_prompting) return done(nullptr, hostError("BUSY", QStringLiteral("a prompt of this view is open")));
    if (!m_dialogs.prompt) return done(nullptr, hostError("UNAVAILABLE", QStringLiteral("no prompt for this view")));
    m_prompting = true;
    std::weak_ptr<bool> alive = m_alive;
    const int fields = static_cast<int>(request.fields.size());
    // The values are the dialog's: they are wiped after this returns, whoever got them.
    auto typed = [this, alive, done, fields](qv::SecretValues* values) {
        if (auto a = alive.lock(); !a || !*a) return;
        m_prompting = false;
        m_closePrompt = nullptr;
        if (!values) return done(nullptr, hostError("CANCELLED"));
        if (static_cast<int>(values->size()) != fields)
            return done(nullptr, hostError("UNAVAILABLE", QStringLiteral("the prompt gave the wrong number of values")));
        done(values, {});
    };
    ShellFileDialogs::Close close = m_dialogs.prompt(m_dialogParent, m_appName, request, std::move(typed));
    if (m_prompting) m_closePrompt = std::move(close);
}

QString ShellViewHost::imageSource(const QString& dataUrl)
{
    return m_images ? m_images->sourceFor(dataUrl) : QString();
}

void ShellViewHost::releaseImage(const QString& source)
{
    if (m_images) m_images->release(source);
}

QString ShellViewHost::pendingSavePath(std::uint64_t id) const
{
    const auto it = m_saves.find(id);
    return it == m_saves.end() ? QString() : it->second.tempPath;
}

}  // namespace logos::views

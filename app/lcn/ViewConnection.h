#pragma once

// The shell's link to one app's view instance ([G967 on];
// tier5-plans/basecamp-per-app-plan.md §2.3, §2.5). The instance serves one `view` connection
// (calls, subscriptions, `read`) and one `shell` connection (`file`, `close_file`):
// - the view connection is opened and greeted here, before any view host exists (G974 rule 2): its
//   listener's uid checked, `ready` checked (the instance's own id is the pair's view, G975; one
//   target, of the app's contract), and only then is the descriptor handed on, to a view host that
//   inherits it or to an in-process view; neither sends a `hello`, so neither chooses a role. Its
//   holder can reach only the app's own backend; it names no target, app or instance;
// - the shell connection stays here, greeted at once, and passes the files the user picks: the
//   descriptor goes as SCM_RIGHTS, the view reads it by the `file_id` it gets. Every id ends with
//   the view connection or the shell connection, so a view host that is restarted starts with none.
// A view socket that answers as another instance, or with another contract than the app's, ends
// both connections for good: the app is shown as unavailable, and no view host is spawned.

#include <logos/qt/ui_view_client.hpp>

#include <QByteArray>
#include <QString>
#include <QVariantMap>

#include <cstdint>
#include <memory>
#include <mutex>

namespace logos::lcn {

class ViewConnection {
public:
    // How long a caller lets a hello be retried: a little longer than the relay holds a role after a
    // close. logosd's relay tears the last connection down first, waiting up to 5 s for its calls
    // (DAEMON.md §7c, CloseWaitMs), and answers a hello in that time NOT_READY. Fable's logosd v0.6.2
    // review, addendum.
    static constexpr int kRoleFreeMs = 7000;

    // Checks that `socketPath` is reachable, greeting the shell connection. Null with `errorOut`
    // set when the instance does not answer as the pair's view instance `viewInstance` (its own id
    // in `ready`, one target) would.
    // Both roles' hellos are retried while the relay refuses them NOT_READY, on a new connection
    // each time and with a growing pause, until `timeoutMs` runs out (pass kRoleFreeMs or more);
    // any other refusal is final at once.
    static std::shared_ptr<ViewConnection> open(const QString& appName, const QString& socketPath,
                                                const QString& viewInstance, int timeoutMs,
                                                QString* errorOut = nullptr);
    ~ViewConnection();
    ViewConnection(const ViewConnection&) = delete;
    ViewConnection& operator=(const ViewConnection&) = delete;

    const QString& appName() const { return m_appName; }
    const QString& socketPath() const { return m_socketPath; }
    const QString& viewInstance() const { return m_viewInstance; }

    // A fresh view connection, greeted and checked here: its listener runs as this user, `ready`
    // names the pair's view instance and one target, whose contract root is `expectedRoot` when
    // that is 32 bytes. The caller owns the descriptor (close-on-exec set: clear it for the child
    // only). -1 on failure.
    // A mismatch closes the shell connection too, and the ViewConnection stays refused.
    int greetedViewFd(const QByteArray& expectedRoot, int timeoutMs, QString* errorOut = nullptr);
    // The same connection resumed in this process: the route session to the app's backend.
    std::shared_ptr<logos::qt::uiview::RouteSession> openInProcessSession(const QByteArray& expectedRoot,
                                                                          int timeoutMs,
                                                                          QString* errorOut = nullptr);

    // Whether the shell connection is open and the instance was never refused.
    bool isOpen() const;
    // Passes `fileFd` (a regular file open for reading; the caller keeps and closes its copy).
    logos::qt::uiview::FileOpened sendFile(int fileFd, int timeoutMs = 10000);
    // Passes `fileFd` as a write file (`file` with `write`, relay-write-frame draft 2, G1051): a new
    // regular file of size 0 the shell made owner-only, one link, open O_WRONLY. The relay checks all
    // but the mode (draft 3, Fable's W1); the caller keeps its copy and renames the file only after
    // `closeFile` answered, and only as its `end` allows.
    logos::qt::uiview::FileOpened sendWriteFile(int fileFd, int timeoutMs = 10000);
    // Waits for `file_closed` at most 5 s, the shell's own deadline (draft 3, Fable's W3). `end`, when
    // given, gets what it says of a file to write: its length and whether a write on it failed.
    bool closeFile(std::uint64_t fileId, QString* errorOut = nullptr, logos::qt::uiview::FileEnd* end = nullptr);
    // Opens `path` read-only (a regular file only: a FIFO, device or directory is refused without
    // blocking on it), passes it, and answers what a view's pick returns: `fileId` (decimal
    // text, exact past 2^53), `filename` (the last path element only) and `totalBytes`.
    QVariantMap passPickedFile(const QString& path, QString* errorOut = nullptr);

    void close();

private:
    ViewConnection(QString appName, QString socketPath, QString viewInstance);
    bool ensureShell(int timeoutMs, QString* errorOut);
    // Ends both connections for good, with `why` as the reason every later use gives.
    void refuse(const QString& why);

    QString m_appName;
    QString m_socketPath;
    QString m_viewInstance;
    mutable std::mutex m_mu;
    std::shared_ptr<logos::qt::uiview::Connection> m_shell;
    QString m_refused;  // non-empty once the instance answered as another, or with another contract
};

}  // namespace logos::lcn

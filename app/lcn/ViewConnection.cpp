#include "ViewConnection.h"

#include "DaemonCtlClient.h"

#include <QFile>
#include <QFileInfo>

#include <algorithm>
#include <chrono>
#include <optional>
#include <thread>
#include <vector>

#if defined(__unix__) || defined(__APPLE__)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#define VIEW_CONNECTION_HAS_POSIX 1
#endif

namespace logos::lcn {

namespace uv = logos::qt::uiview;

namespace {

constexpr std::uint8_t kCodeNotReady = 8;

// Connects to `path` and greets it as `role` (with the reader started when `startReader`), retrying
// while the relay refuses the hello NOT_READY: the role is still taken while it tears the last
// connection down (up to 5 s; DAEMON.md §7c), every slot is in use, or the instance cannot name
// itself yet. Each try is a new connection, after a pause of 20 ms doubling to 500 ms, as
// ShellClient's. A failed connect, any other refusal or answer, and a timeout are final.
// [IMPL; Fable's logosd v0.6.2 review, addendum]
std::shared_ptr<uv::Connection> greetRetrying(const std::string& path, uv::Role role, int timeoutMs, bool startReader,
                                              std::string* errorOut) {
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(std::max(timeoutMs, 1));
    auto left = [&]() {
        return static_cast<int>(std::max<long long>(
            0, std::chrono::duration_cast<std::chrono::milliseconds>(deadline - std::chrono::steady_clock::now())
                   .count()));
    };
    int backoffMs = 20;
    for (;;) {
        const int fd = connectOwnerSocket(path, std::max(left(), 1), errorOut);
        if (fd < 0) return {};
        auto conn = uv::Connection::adopt(fd, /*verifyPeer=*/true);
        if (!conn) {
            if (errorOut) *errorOut = "the view socket's connection could not be adopted";
            return {};
        }
        const bool ok = startReader ? conn->open(role, std::max(left(), 1), errorOut)
                                    : conn->greet(role, std::max(left(), 1), errorOut);
        if (ok) return conn;
        const std::optional<std::uint8_t> refused = conn->helloRefusal();
        conn->close();
        if (!refused || *refused != kCodeNotReady || left() <= 0) return {};
        std::this_thread::sleep_for(std::chrono::milliseconds(std::min(backoffMs, std::max(left(), 1))));
        backoffMs = std::min(backoffMs * 2, 500);
        if (left() <= 0) return {};
    }
}

}  // namespace

ViewConnection::ViewConnection(QString appName, QString socketPath, QString viewInstance)
    : m_appName(std::move(appName)), m_socketPath(std::move(socketPath)), m_viewInstance(std::move(viewInstance)) {}

ViewConnection::~ViewConnection() { close(); }

std::shared_ptr<ViewConnection> ViewConnection::open(const QString& appName, const QString& socketPath,
                                                     const QString& viewInstance, int timeoutMs, QString* errorOut) {
    if (viewInstance.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("%1's pair names no view instance").arg(appName);
        return {};
    }
    std::shared_ptr<ViewConnection> vc(new ViewConnection(appName, socketPath, viewInstance));
    if (!vc->ensureShell(timeoutMs, errorOut)) return {};
    return vc;
}

bool ViewConnection::isOpen() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_refused.isEmpty() && m_shell && m_shell->isOpen();
}

void ViewConnection::refuse(const QString& why) {
    std::shared_ptr<uv::Connection> shell;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        if (m_refused.isEmpty()) m_refused = why;
        shell = std::move(m_shell);
    }
    if (shell) shell->close();
}

bool ViewConnection::ensureShell(int timeoutMs, QString* errorOut) {
    std::lock_guard<std::mutex> lock(m_mu);
    if (!m_refused.isEmpty()) {
        if (errorOut) *errorOut = QStringLiteral("%1's view is unavailable: %2").arg(m_appName, m_refused);
        return false;
    }
    if (m_shell && m_shell->isOpen()) return true;
    m_shell.reset();
    std::string err;
    auto conn = greetRetrying(m_socketPath.toStdString(), uv::Role::Shell, timeoutMs, /*startReader=*/true, &err);
    if (!conn) {
        if (errorOut) *errorOut = QStringLiteral("%1's view instance: %2").arg(m_appName, QString::fromStdString(err));
        return false;
    }
    // A view instance has exactly one target, its app's backend, and names itself (G975): the
    // socket answers as the pair's view or it is not this app's.
    if (conn->targets().size() != 1 || QString::fromStdString(conn->instance()) != m_viewInstance) {
        conn->close();
        m_refused = QStringLiteral("its view socket answers as %1, not as the pair's view %2")
                        .arg(QString::fromStdString(conn->instance()), m_viewInstance);
        if (errorOut) *errorOut = QStringLiteral("%1's view is unavailable: %2").arg(m_appName, m_refused);
        return false;
    }
    m_shell = std::move(conn);
    return true;
}

int ViewConnection::greetedViewFd(const QByteArray& expectedRoot, int timeoutMs, QString* errorOut) {
    auto fail = [&](const QString& why) {
        if (errorOut) *errorOut = QStringLiteral("%1's view instance: %2").arg(m_appName, why);
        return -1;
    };
    // Both connections end, and the app is unavailable: no view host is spawned for it (G975).
    auto mismatch = [&](const QString& why) {
        refuse(why);
        if (errorOut) *errorOut = QStringLiteral("%1's view is unavailable: %2").arg(m_appName, why);
        return -1;
    };
    {
        std::lock_guard<std::mutex> lock(m_mu);
        if (!m_refused.isEmpty()) {
            if (errorOut) *errorOut = QStringLiteral("%1's view is unavailable: %2").arg(m_appName, m_refused);
            return -1;
        }
    }
    std::string err;
    auto conn = greetRetrying(m_socketPath.toStdString(), uv::Role::View, timeoutMs, /*startReader=*/false, &err);
    if (!conn) return fail(QString::fromStdString(err));
    if (QString::fromStdString(conn->instance()) != m_viewInstance) {
        conn->close();
        return mismatch(QStringLiteral("its view socket answers as %1, not as the pair's view %2")
                            .arg(QString::fromStdString(conn->instance()), m_viewInstance));
    }
    // greet() refused anything but one target. It must be the contract this app was built for.
    if (expectedRoot.size() == 32) {
        // targets() returns a copy: keep it alive for the comparison.
        const std::vector<uv::TargetInfo> targets = conn->targets();
        const auto& root = targets.front().contract_root;
        if (!std::equal(root.begin(), root.end(), reinterpret_cast<const std::uint8_t*>(expectedRoot.constData()))) {
            conn->close();
            return mismatch(QStringLiteral("its view reaches another contract than the app's"));
        }
    }
    const int out = conn->releaseFd();
    if (out < 0) {
        conn->close();
        return fail(QStringLiteral("the greeted connection could not be handed on"));
    }
    return out;
}

std::shared_ptr<uv::RouteSession> ViewConnection::openInProcessSession(const QByteArray& expectedRoot, int timeoutMs,
                                                                       QString* errorOut) {
    const int fd = greetedViewFd(expectedRoot, timeoutMs, errorOut);
    if (fd < 0) return {};
    std::string err;
    auto session = uv::resumeViewSession(fd, &err, /*verifyPeer=*/true);
    if (!session && errorOut) {
        *errorOut = QStringLiteral("%1's view instance: %2").arg(m_appName, QString::fromStdString(err));
    }
    return session;
}

uv::FileOpened ViewConnection::sendFile(int fileFd, int timeoutMs) {
    QString err;
    if (!ensureShell(timeoutMs, &err)) {
        uv::FileOpened r;
        r.code = 7;  // UNAVAILABLE
        r.message = err.toStdString();
        return r;
    }
    std::shared_ptr<uv::Connection> shell;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        shell = m_shell;
    }
    return shell->sendFile(fileFd, timeoutMs);
}

uv::FileOpened ViewConnection::sendWriteFile(int fileFd, int timeoutMs) {
    QString err;
    if (!ensureShell(timeoutMs, &err)) {
        uv::FileOpened r;
        r.code = 7;  // UNAVAILABLE
        r.message = err.toStdString();
        return r;
    }
    std::shared_ptr<uv::Connection> shell;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        shell = m_shell;
    }
    return shell->sendWriteFile(fileFd, std::nullopt, timeoutMs);
}

bool ViewConnection::closeFile(std::uint64_t fileId, QString* errorOut, uv::FileEnd* end) {
    std::shared_ptr<uv::Connection> shell;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        shell = m_shell;
    }
    if (!shell || !shell->isOpen()) {
        if (errorOut) *errorOut = QStringLiteral("no shell connection to %1's view instance").arg(m_appName);
        return false;
    }
    std::string err;
    const bool ok = shell->closeFile(fileId, 5000, &err, end);
    if (!ok && errorOut) *errorOut = QString::fromStdString(err);
    return ok;
}

QVariantMap ViewConnection::passPickedFile(const QString& path, QString* errorOut) {
#ifndef VIEW_CONNECTION_HAS_POSIX
    (void)path;
    if (errorOut) *errorOut = QStringLiteral("passing a file to a view needs a POSIX system");
    return {};
#else
    const QByteArray encoded = QFile::encodeName(path);
    // O_NONBLOCK so that a FIFO never blocks the open; only a regular file goes on, and the relay
    // checks the same (fstat, F_GETFL) on its side (G974).
    const int fd = ::open(encoded.constData(), O_RDONLY | O_CLOEXEC | O_NOCTTY | O_NONBLOCK);
    if (fd < 0) {
        if (errorOut) *errorOut = QStringLiteral("cannot open the file: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
        return {};
    }
    struct stat st{};
    if (::fstat(fd, &st) != 0 || !S_ISREG(st.st_mode)) {
        ::close(fd);
        if (errorOut) *errorOut = QStringLiteral("only a regular file can be given to an app");
        return {};
    }
    if (const int fl = ::fcntl(fd, F_GETFL); fl >= 0) (void)::fcntl(fd, F_SETFL, fl & ~O_NONBLOCK);
    const uv::FileOpened opened = sendFile(fd, 10000);
    ::close(fd);
    if (!opened.ok) {
        if (errorOut) {
            *errorOut = opened.message.empty() ? QStringLiteral("the view instance refused the file (code %1)").arg(opened.code)
                                               : QString::fromStdString(opened.message);
        }
        return {};
    }
    return QVariantMap{
        {QStringLiteral("fileId"), QString::number(opened.file_id)},
        {QStringLiteral("filename"), QFileInfo(path).fileName()},
        {QStringLiteral("totalBytes"), static_cast<qulonglong>(opened.size)},
    };
#endif
}

void ViewConnection::close() {
    // Ending the shell connection ends every file id it gave (G974).
    std::shared_ptr<uv::Connection> shell;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        shell = std::move(m_shell);
    }
    if (shell) shell->close();
}

}  // namespace logos::lcn

#include "ViewConnection.h"

#include "DaemonCtlClient.h"

#include <QFile>
#include <QFileInfo>

#if defined(__unix__) || defined(__APPLE__)
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <unistd.h>
#define VIEW_CONNECTION_HAS_POSIX 1
#endif

namespace logos::lcn {

namespace uv = logos::qt::uiview;

ViewConnection::ViewConnection(QString appName, QString socketPath)
    : m_appName(std::move(appName)), m_socketPath(std::move(socketPath)) {}

ViewConnection::~ViewConnection() { close(); }

std::shared_ptr<ViewConnection> ViewConnection::open(const QString& appName, const QString& socketPath,
                                                     int timeoutMs, QString* errorOut) {
    std::shared_ptr<ViewConnection> vc(new ViewConnection(appName, socketPath));
    if (!vc->ensureShell(timeoutMs, errorOut)) return {};
    return vc;
}

bool ViewConnection::ensureShell(int timeoutMs, QString* errorOut) {
    std::lock_guard<std::mutex> lock(m_mu);
    if (m_shell && m_shell->isOpen()) return true;
    m_shell.reset();
    std::string err;
    const int fd = connectOwnerSocket(m_socketPath.toStdString(), timeoutMs, &err);
    if (fd < 0) {
        if (errorOut) *errorOut = QStringLiteral("%1's view instance: %2").arg(m_appName, QString::fromStdString(err));
        return false;
    }
    auto conn = uv::Connection::adopt(fd, /*verifyPeer=*/true);
    if (!conn || !conn->open(uv::Role::Shell, timeoutMs, &err)) {
        if (conn) conn->close();
        if (errorOut) *errorOut = QStringLiteral("%1's view instance: %2").arg(m_appName, QString::fromStdString(err));
        return false;
    }
    // A view instance has exactly one target, its app's backend; anything else is not one.
    if (conn->targets().size() != 1) {
        conn->close();
        if (errorOut) *errorOut = QStringLiteral("%1's view socket is not a view instance's").arg(m_appName);
        return false;
    }
    m_shell = std::move(conn);
    return true;
}

int ViewConnection::connectViewFd(int timeoutMs, QString* errorOut) const {
    std::string err;
    const int fd = connectOwnerSocket(m_socketPath.toStdString(), timeoutMs, &err);
    if (fd < 0 && errorOut) {
        *errorOut = QStringLiteral("%1's view instance: %2").arg(m_appName, QString::fromStdString(err));
    }
    return fd;
}

std::shared_ptr<uv::RouteSession> ViewConnection::openInProcessSession(int timeoutMs, QString* errorOut) const {
    const int fd = connectViewFd(timeoutMs, errorOut);
    if (fd < 0) return {};
    std::string err;
    auto session = uv::openViewSession(fd, timeoutMs, &err, /*verifyPeer=*/true);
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

bool ViewConnection::closeFile(std::uint64_t fileId, QString* errorOut) {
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
    const bool ok = shell->closeFile(fileId, 5000, &err);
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
    const int fd = ::open(encoded.constData(), O_RDONLY | O_CLOEXEC | O_NOCTTY);
    if (fd < 0) {
        if (errorOut) *errorOut = QStringLiteral("cannot open the file: %1").arg(QString::fromLocal8Bit(std::strerror(errno)));
        return {};
    }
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
    std::shared_ptr<uv::Connection> shell;
    {
        std::lock_guard<std::mutex> lock(m_mu);
        shell = std::move(m_shell);
    }
    if (shell) shell->close();
}

}  // namespace logos::lcn

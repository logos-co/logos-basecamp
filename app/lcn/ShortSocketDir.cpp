#include "ShortSocketDir.h"

#include <logos/installer/core/Blake3.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QStandardPaths>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace logos::lcn {

namespace {

#ifdef Q_OS_UNIX
// Makes `path` a 0700 directory owned by the current user. An existing entry must already be a
// directory (not a link) owned by the user.
bool ensurePrivateDir0700(const QString& path, QString* errorOut) {
    const QByteArray native = QFile::encodeName(path);
    struct stat st {};
    if (::lstat(native.constData(), &st) == 0) {
        if (!S_ISDIR(st.st_mode)) {
            if (errorOut) *errorOut = QStringLiteral("Path exists and is not a directory: %1").arg(path);
            return false;
        }
        if (st.st_uid != ::geteuid()) {
            if (errorOut) *errorOut = QStringLiteral("Directory is not owned by current user: %1").arg(path);
            return false;
        }
        if ((st.st_mode & 0777) != 0700 && ::chmod(native.constData(), 0700) != 0) {
            if (errorOut) {
                *errorOut = QStringLiteral("Failed to chmod 0700 on %1: %2")
                                .arg(path, QString::fromLocal8Bit(std::strerror(errno)));
            }
            return false;
        }
        return true;
    }
    if (::mkdir(native.constData(), 0700) != 0 && errno != EEXIST) {
        if (errorOut) {
            *errorOut = QStringLiteral("Failed to create 0700 directory %1: %2")
                            .arg(path, QString::fromLocal8Bit(std::strerror(errno)));
        }
        return false;
    }
    if (::lstat(native.constData(), &st) != 0 || !S_ISDIR(st.st_mode) || st.st_uid != ::geteuid()) {
        if (errorOut) *errorOut = QStringLiteral("Directory owner verification failed for %1").arg(path);
        return false;
    }
    if ((st.st_mode & 0777) != 0700 && ::chmod(native.constData(), 0700) != 0) {
        if (errorOut) *errorOut = QStringLiteral("Failed to enforce 0700 on %1").arg(path);
        return false;
    }
    return true;
}
#endif

}  // namespace

bool fitsSunPath(const QString& socketPath, bool macOsLimit) {
    const std::size_t limit = macOsLimit ? kMacOsMaxSunPathBytes : kLinuxMaxSunPathBytes;
    const QByteArray bytes = QFile::encodeName(socketPath);
    // sun_path must fit the NUL terminator as well.
    return static_cast<std::size_t>(bytes.size()) + 1 <= limit;
}

bool sessionDirFitsSockets(const QString& sessionDir) {
    if (sessionDir.isEmpty()) return false;
    for (const char* suffix : {kEndpointFloorSuffix, kInspectorSocketSuffix, kCtlSocketSuffix}) {
        if (!fitsSunPath(sessionDir + QString::fromLatin1(suffix))) return false;
    }
    return true;
}

QString computeShortSessionDir(const QString& dataDir) {
    const std::string keyUtf8 = dataDir.toStdString();
    const auto digest = logos::installer::hash::blake3_256(keyUtf8);
    const std::string hex = logos::installer::hash::to_hex_lower(
        std::span<const std::uint8_t>(digest.data(), 4));  // 8 hex chars

#ifdef Q_OS_UNIX
    // e.g. /Users/someone/.lcn-bc/01234567 (31 bytes).
    return QDir::homePath() + QStringLiteral("/.lcn-bc/") + QString::fromStdString(hex);
#else
    return QDir::cleanPath(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) +
                           QStringLiteral("/lcn-bc/") + QString::fromStdString(hex));
#endif
}

ShortSessionDirResult ensureShortSessionDir(const QString& dataDir) {
    ShortSessionDirResult res;
    const QString sessionDir = computeShortSessionDir(dataDir);
    const QString parentDir = QFileInfo(sessionDir).path();

    if (!sessionDirFitsSockets(sessionDir)) {
        res.error = QStringLiteral(
                        "The node's session directory would be %1 (%2 bytes), too long for its Unix "
                        "sockets. Start Logos Basecamp with --user-dir on a shorter path.")
                        .arg(sessionDir)
                        .arg(QFile::encodeName(sessionDir).size());
        return res;
    }

#ifdef Q_OS_UNIX
    QString err;
    if (!ensurePrivateDir0700(parentDir, &err)) {
        res.error = err;
        return res;
    }
#else
    if (!QDir().mkpath(parentDir)) {
        res.error = QStringLiteral("Failed to create directory: %1").arg(parentDir);
        return res;
    }
#endif

    res.ok = true;
    res.sessionDir = sessionDir;
    return res;
}

}  // namespace logos::lcn

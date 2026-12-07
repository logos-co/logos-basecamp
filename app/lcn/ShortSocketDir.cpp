#include "ShortSocketDir.h"

#include <logos/installer/core/Blake3.hpp>

#include <QDir>
#include <QFile>
#include <QFileInfo>

#ifdef Q_OS_UNIX
#include <cerrno>
#include <cstring>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace logos::lcn {

namespace {

#ifdef Q_OS_UNIX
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
        if ((st.st_mode & 0777) != 0700) {
            if (::chmod(native.constData(), 0700) != 0) {
                if (errorOut) {
                    *errorOut = QStringLiteral("Failed to chmod 0700 on %1: %2")
                                    .arg(path, QString::fromLocal8Bit(std::strerror(errno)));
                }
                return false;
            }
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

QString computeShortRunDir(const QString& sessionKey) {
    const std::string keyUtf8 = sessionKey.toStdString();
    const auto digest = logos::installer::hash::blake3_256(keyUtf8);
    const std::string hex = logos::installer::hash::to_hex_lower(
        std::span<const std::uint8_t>(digest.data(), 4));  // 8 hex chars

#ifdef Q_OS_UNIX
    const unsigned long uid = static_cast<unsigned long>(::geteuid());
    // Format: /tmp/lcn-<uid>-bc-<8hex>/run
    // Example: /tmp/lcn-501-bc-01234567/run (29 bytes); /ep -> 32 bytes (<= 47 bytes!).
    return QStringLiteral("/tmp/lcn-%1-bc-%2/run")
        .arg(QString::number(uid), QString::fromStdString(hex));
#else
    return QDir::cleanPath(QDir::tempPath() + QStringLiteral("/lcn-bc-") + QString::fromStdString(hex) + QStringLiteral("/run"));
#endif
}

bool fitsSunPath(const QString& socketPath, bool macOsLimit) {
    const std::size_t limit = macOsLimit ? kMacOsMaxSunPathBytes : kLinuxMaxSunPathBytes;
    const QByteArray bytes = QFile::encodeName(socketPath);
    // sun_path must fit the NUL terminator as well.
    return static_cast<std::size_t>(bytes.size()) + 1 <= limit;
}

bool endpointDirFitsMacOs(const QString& endpointDir, const QString& longestModuleName) {
    const QString worstSocket = endpointDir + QStringLiteral("/12345678/logos_") + longestModuleName + QStringLiteral(".sock");
    return static_cast<std::size_t>(QFile::encodeName(endpointDir).size()) <= kMaxEndpointDirBytesMacOs &&
           fitsSunPath(worstSocket, /*macOsLimit=*/true);
}

ShortSocketDirResult ensureShortSocketDir(const QString& sessionKey) {
    ShortSocketDirResult res;
    const QString runDir = computeShortRunDir(sessionKey);
    const QString baseDir = QFileInfo(runDir).path();
    const QString epDir = runDir + QStringLiteral("/ep");

    if (!endpointDirFitsMacOs(epDir)) {
        res.error = QStringLiteral("Computed endpoint_dir exceeds macOS sun_path safety bound (%1 bytes): %2")
                        .arg(QFile::encodeName(epDir).size())
                        .arg(epDir);
        return res;
    }

#ifdef Q_OS_UNIX
    QString err;
    if (!ensurePrivateDir0700(baseDir, &err) || !ensurePrivateDir0700(runDir, &err) ||
        !ensurePrivateDir0700(epDir, &err)) {
        res.error = err;
        return res;
    }
#else
    if (!QDir().mkpath(epDir)) {
        res.error = QStringLiteral("Failed to create socket directory: %1").arg(epDir);
        return res;
    }
#endif

    res.ok = true;
    res.runDir = runDir;
    res.endpointDir = epDir;
    return res;
}

}  // namespace logos::lcn

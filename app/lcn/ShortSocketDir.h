#pragma once

#include <QString>

#include <cstddef>
#include <string>

namespace logos::lcn {

// `sockaddr_un::sun_path` is 104 bytes on macOS and 108 on Linux and Windows, its NUL included.
inline constexpr std::size_t kMacOsMaxSunPathBytes = 104;
inline constexpr std::size_t kLinuxMaxSunPathBytes = 108;

// The sockets logosd makes under a session directory, as suffixes of its path (logosd
// `docs/DAEMON.md` §2; [G58], amended 2026-11-21). logosd cuts a module's socket name to fit, so the
// tightest bound is an endpoint with an empty name; the bridge and control sockets come next.
inline constexpr const char* kEndpointFloorSuffix = "/run/ep/12345678/logos_.sock";
inline constexpr const char* kInspectorSocketSuffix = "/run/basecamp-inspector.sock";
inline constexpr const char* kCtlSocketSuffix = "/run/logosctl.sock";

struct ShortSessionDirResult {
    bool ok = false;
    QString sessionDir;  // e.g. /Users/me/.lcn-bc/a1b2c3d4: absent until `logosctl init` makes it
    QString error;
};

// Whether `socketPath` fits `sun_path` with its NUL.
bool fitsSunPath(const QString& socketPath, bool macOsLimit =
#ifdef Q_OS_MAC
                     true
#else
                     false
#endif
);

// Whether every socket logosd makes under `sessionDir` fits `sun_path` on this platform: the session
// directory may be at most 75 bytes on macOS and 79 on Linux ([G58]).
bool sessionDirFitsSockets(const QString& sessionDir);

// The fallback location for a managed node's session when `<data dir>/node` is too long for its
// sockets: `$HOME/.lcn-bc/<8 hex of BLAKE3(dataDir)>` on POSIX, persistent and owner-only. It is never
// under `/tmp` or `TMPDIR`, which the OS clears [IMPL].
QString computeShortSessionDir(const QString& dataDir);

// Makes the parent of computeShortSessionDir(dataDir) (`$HOME/.lcn-bc`, mode 0700, owned by the
// current user, not a link) and checks that the session path fits. The session directory itself is left
// for `logosctl init` to make.
ShortSessionDirResult ensureShortSessionDir(const QString& dataDir);

}  // namespace logos::lcn

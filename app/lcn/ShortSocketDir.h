#pragma once

#include <QString>

#include <cstddef>
#include <string>

namespace logos::lcn {

// macOS `sockaddr_un::sun_path` is 104 bytes (103 + NUL); Linux/Windows is 108.
// With `/<8-hex>/logos_<longest-module>.sock` (56 bytes for
// `logos_membership_allocation_client_module.sock`), `endpoint_dir` MUST be
// <= 47 bytes on macOS ([G58], R1, BC-C1).
inline constexpr std::size_t kMacOsMaxSunPathBytes = 104;
inline constexpr std::size_t kLinuxMaxSunPathBytes = 108;
inline constexpr std::size_t kMaxEndpointDirBytesMacOs = 47;
inline constexpr std::size_t kMaxLongestSocketSuffixBytes = 56;  // "/12345678/logos_membership_allocation_client_module.sock"

struct ShortSocketDirResult {
    bool ok = false;
    QString runDir;       // e.g. /tmp/lcn-501-bc-a1b2c3d4/run (0700 owner-UID)
    QString endpointDir;  // <runDir>/ep (<= 47 bytes on macOS)
    QString error;
};

// Computes a deterministic short socket run directory for `sessionKey` under `/tmp`
// (or `TMPDIR` only when short enough) such that `endpointDir` is <= 47 bytes and
// every module socket path fits `sun_path` on macOS (`<= 104` bytes, [G58]).
QString computeShortRunDir(const QString& sessionKey);

// Ensures `runDir` and its parent exist with mode `0700` owned by the current UID
// (POSIX) and verifies `endpointDir` fits within `sun_path` limits.
ShortSocketDirResult ensureShortSocketDir(const QString& sessionKey);

// Validates that `<endpointDir>/<8-hex>/logos_<moduleName>.sock` fits `sun_path`
// on the target platform (104 bytes on macOS, 108 on Linux/Windows).
bool fitsSunPath(const QString& socketPath, bool macOsLimit =
#ifdef Q_OS_MAC
                     true
#else
                     false
#endif
);

bool endpointDirFitsMacOs(const QString& endpointDir,
                          const QString& longestModuleName = QStringLiteral("membership_allocation_client_module"));

}  // namespace logos::lcn

#pragma once

#include "InstalledPlacement.h"

#include <QByteArray>
#include <QList>
#include <QString>
#include <QStringList>

#include <array>
#include <cstdint>

// Launch-time BLAKE3-256 integrity verification over verified `installed_artifact`
// records from `logos_package_manager` (`AD-4`, `BC-C4`), replacing legacy
// SHA-256 / `liblgx` `manifest.json` checking.
namespace logos::integrity {

struct InstalledArtifactRecord {
    QString id;          // e.g. "qml-main", "backend-lcnbd", "basecamp-app-meta", "ui-icon"
    QString kind;        // "module-binary" | "resource" | "schema" | "data"
    QString localPath;   // absolute path under <pm_state>/install/r/<rid>/a/...
    QByteArray expectedBlake3;  // 32-byte raw BLAKE3-256 digest
};

// Re-computes BLAKE3-256 over every file in `artifacts` and compares against
// `expectedBlake3`. Fails closed on missing file, wrong digest length, or mismatch.
Problem verifyArtifacts(const QList<InstalledArtifactRecord>& artifacts,
                        QString* failedArtifactId = nullptr);

// Computes BLAKE3-256 of a single file on disk (32 raw bytes, empty on I/O error).
QByteArray blake3File(const QString& path);

// Directory-based integrity check for user-installed package directories
// (checks `manifest.cbor` + `blake3.json`/`artifacts.cbor` if present).
Problem examine(const QString& packageDir);
inline QString problemWith(const QString& packageDir) { return examine(packageDir).what; }

Problem problemWithAny(const QStringList& paths, const QString& installRoot,
                       QString* failedPackageDir = nullptr);
Preflight preflight(const ICoreRuntime& core, const QString& moduleName,
                    const QString& installRoot);
void preflightInBackground(const QString& modulesInfoJson, const QString& moduleName,
                           const QString& installRoot, QObject* context,
                           std::function<void(const Preflight&)> done);

// The directory of the copy of core module `name` that wins across `modulesDirs`
// using SemVer 2.0.0 comparison (`logos::installer::semver::compare`).
QString copyThatRuns(const QString& name, const QStringList& modulesDirs);

}  // namespace logos::integrity

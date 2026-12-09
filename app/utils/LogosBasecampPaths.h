#pragma once

#include <QCoreApplication>
#include <QStandardPaths>
#include <QString>
#include <QDir>
#include <QProcessEnvironment>

namespace LogosBasecampPaths {

constexpr bool isPortableBuild()
{
#ifdef LOGOS_PORTABLE_BUILD
    return true;
#else
    return false;
#endif
}

// A portable build a developer made for themselves (.#bin-bundle-dir-dev-portable,
// never published): it installs packages under Logos's names whoever signed
// them (CatalogNames.h), so it keeps its data apart from the published app's.
constexpr bool isDevPortableBuild()
{
#ifdef LOGOS_DEV_PORTABLE_BUILD
    return true;
#else
    return false;
#endif
}

// Base data directory from QStandardPaths. Only consumed by the
// portable/non-portable selection in baseDirectory(); callers that need an
// explicit override (tests, CI, --user-dir) go through LOGOS_USER_DIR instead.
inline QString dataDirectory()
{
    return QStandardPaths::writableLocation(QStandardPaths::AppDataLocation);
}

// Portable vs non-portable base: portable uses dataDirectory(),
// non-portable appends "Dev" (e.g. for side-by-side dev installs).
inline QString portableBaseDirectory()
{
    return dataDirectory();
}

inline QString nonPortableBaseDirectory()
{
    return dataDirectory() + "Dev";
}

inline QString devPortableBaseDirectory()
{
    return dataDirectory() + "DevPortable";
}

inline QString baseDirectory()
{
    // LOGOS_USER_DIR overrides the base directory as-is, bypassing the
    // portable/non-portable selection and the "Dev" suffix. Set by --user-dir
    // so callers get the exact path they asked for.
    const QString baseOverride = qEnvironmentVariable("LOGOS_USER_DIR");
    if (!baseOverride.isEmpty())
        return baseOverride;
    if (isDevPortableBuild())
        return devPortableBaseDirectory();
    return isPortableBuild() ? portableBaseDirectory() : nonPortableBaseDirectory();
}

// Plugin and module install directories
inline QString pluginsDirectory()
{
    return baseDirectory() + "/plugins";
}

inline QString modulesDirectory()
{
    return baseDirectory() + "/modules";
}

// Where a copy of one of Basecamp's own apps found in the two above is moved
// (BuiltInApps.h). Nothing loads from here.
inline QString setAsideDirectory()
{
    return baseDirectory() + "/set-aside";
}

// Installed themes and the theme choice (Settings → Appearance).
inline QString themesDirectory()
{
    return baseDirectory() + "/themes";
}

// Persistence directories for module instance state.
// Core modules (process-isolated) persist under module_data/.
inline QString moduleDataDirectory()
{
    return baseDirectory() + "/module_data";
}

// Directory for app log files (stdout/stderr capture, rotated per session).
// The "In" form takes the session directory explicitly, so the logging config
// reader can resolve a default without going through the environment.
inline QString logsDirectoryIn(const QString& sessionDir)
{
    return sessionDir + "/logs";
}

inline QString logsDirectory()
{
    return logsDirectoryIn(baseDirectory());
}

// Embedded directories — read-only, pre-installed at build time alongside the binary.
inline QString embeddedModulesDirectory()
{
    QDir appDir(QCoreApplication::applicationDirPath());
    appDir.cdUp();
    return QDir::cleanPath(appDir.absolutePath() + "/modules");
}

inline QString embeddedPluginsDirectory()
{
    QDir appDir(QCoreApplication::applicationDirPath());
    appDir.cdUp();
    return QDir::cleanPath(appDir.absolutePath() + "/plugins");
}

} // namespace LogosBasecampPaths

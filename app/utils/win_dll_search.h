#pragma once

#include <QString>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace ModuleLib {

inline void preloadPluginWithOwnDirSearch(const QString& pluginPath)
{
#ifdef Q_OS_WIN
    if (!pluginPath.isEmpty()) {
        const std::wstring wide = pluginPath.toStdWString();
        ::LoadLibraryExW(wide.c_str(), nullptr, LOAD_WITH_ALTERED_SEARCH_PATH);
    }
#else
    (void)pluginPath;
#endif
}

}  // namespace ModuleLib

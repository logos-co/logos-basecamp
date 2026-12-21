#pragma once

#include <QString>

class IShellView;

// The shell plugin at `path`, or null with `error` saying why: it isn't there,
// isn't a Qt plugin, isn't a shell, or was built against another IShellHost.
// One that loads stays loaded: its instance is QPluginLoader's, deleted by Qt
// at exit. One that isn't a shell is unloaded again.
IShellView* loadShellPlugin(const QString& path, QString* error);

// A shipped shell's plugin (ShellChoice::Shell::plugin) in the bundle's
// plugins directory, with this platform's extension.
QString shellPluginPath(const QString& pluginsDirectory, const QString& plugin);

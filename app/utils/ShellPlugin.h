#pragma once

#include "ShellChoice.h"

#include <QString>

#include <functional>

class IShellView;
class ShellStart;

// The shell plugin at `path`, or null with `error` saying why: it isn't there,
// isn't a Qt plugin, isn't a shell, or was built against another IShellHost.
// One that loads stays loaded: its instance is QPluginLoader's, deleted by Qt
// at exit. One that isn't a shell is unloaded again.
IShellView* loadShellPlugin(const QString& path, QString* error);

// A shipped shell's plugin (ShellChoice::Shell::plugin) in the bundle's
// plugins directory, with this platform's extension.
QString shellPluginPath(const QString& pluginsDirectory, const QString& plugin);

// Loads a shipped shell's plugin (ShellChoice::Shell::plugin); Window's loads
// it from the bundle (loadShellPlugin), the tests' pretend.
using ShellLoader = std::function<IShellView*(const QString& plugin, QString* error)>;

// The shell `start` picked, or Legacy when it doesn't load (ShellStart::failed).
// Null when Legacy doesn't load either, with `error` saying why.
IShellView* loadShell(ShellStart& start, const ShellLoader& load, QString* error,
                      const QList<ShellChoice::Shell>& shipped = ShellChoice::shipped());

#include "ShellPlugin.h"

#include "IShellHost.h"
#include "IShellView.h"
#include "ShellStart.h"

#include <QPluginLoader>

IShellView* loadShellPlugin(const QString& path, QString* error)
{
    QPluginLoader loader(path);
    if (!loader.load()) {
        *error = QStringLiteral("can't load %1: %2").arg(path, loader.errorString());
        return nullptr;
    }
    // A real cast, not QMetaObject::invokeMethod("createWidget"): the string
    // form is a silent-failure path. Change an argument type and both sides
    // still compile, then miss at runtime.
    auto* view = qobject_cast<IShellView*>(loader.instance());
    if (!view) {
        *error = QStringLiteral("%1 is not a Basecamp shell (no IShellView)").arg(path);
        loader.unload();
        return nullptr;
    }
    // All that stands between a stale plugin build and a jump through a
    // mismatched vtable slot. Both sides take IShellHost_abi from the one copy
    // in app/interfaces/, so a difference means the plugin was built against a
    // different revision of that header.
    if (view->hostAbiVersion() != IShellHost_abi) {
        *error = QStringLiteral("%1 was built against IShellHost ABI %2, Basecamp is %3")
                     .arg(path).arg(view->hostAbiVersion()).arg(IShellHost_abi);
        loader.unload();
        return nullptr;
    }
    return view;
}

QString shellPluginPath(const QString& pluginsDirectory, const QString& plugin)
{
#if defined(Q_OS_WIN)
    const QString extension = QStringLiteral(".dll");
#elif defined(Q_OS_MAC)
    const QString extension = QStringLiteral(".dylib");
#else
    const QString extension = QStringLiteral(".so");
#endif
    return pluginsDirectory + QLatin1Char('/') + plugin + extension;
}

IShellView* loadShell(ShellStart& start, const ShellLoader& load, QString* error,
                      const QList<ShellChoice::Shell>& shipped)
{
    const auto attempt = [&](const QString& id) -> IShellView* {
        const auto shell = ShellChoice::find(id, shipped);
        if (!shell) {
            *error = QStringLiteral("no shell %1 ships with this Basecamp").arg(id);
            return nullptr;
        }
        return load(shell->plugin, error);
    };
    IShellView* view = attempt(start.shell());
    if (!view && start.shell() != ShellChoice::legacy()) {
        start.failed(*error);
        view = attempt(start.shell());
    }
    return view;
}

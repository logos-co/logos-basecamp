#include "ShellHostAdapter.h"

#include "MainUIBackend.h"
#include "utils/LogosBasecampPaths.h"

#include <QWidget>

ShellHostAdapter::ShellHostAdapter(MainUIBackend* backend, QObject* parent)
    : QObject(parent)
    , m_backend(backend)
{
    if (!m_backend) {
        qFatal("ShellHostAdapter requires a MainUIBackend instance");
    }

    // Signal → observer translation, guarded on m_observer: the shell detaches
    // in destroyShell(), but PluginLoader's QTimer::singleShot(0, ...) and a 30s
    // ViewModuleHost timeout can still deliver a backend signal afterwards.
    connect(m_backend, &MainUIBackend::pluginWindowRequested, this,
            [this](QWidget* widget, const QString& name) {
        if (!m_observer) return;
        m_observer->onPluginWindowRequested(widget, name);
    });

    connect(m_backend, &MainUIBackend::pluginWindowRemoveRequested, this,
            [this](QWidget* widget) {
        if (!m_observer) return;
        m_observer->onPluginWindowRemoveRequested(widget);
    });
}

ShellHostAdapter::~ShellHostAdapter() = default;

QObject* ShellHostAdapter::backendObject()
{
    return m_backend.data();
}

QString ShellHostAdapter::themesDirectory() const
{
    return LogosBasecampPaths::themesDirectory();
}

void ShellHostAdapter::setObserver(IShellObserver* observer)
{
    m_observer = observer;
}

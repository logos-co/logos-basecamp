#include "ShellHostAdapter.h"

#include "MainUIBackend.h"
#include "utils/LogosBasecampPaths.h"
#if defined(Q_OS_LINUX) && defined(LOGOS_HAS_WAYLAND_COMPOSITOR) && !defined(LOGOS_BASECAMP_SHELL_MODULE)
#include "views/WaylandProcessQmlSurface.h"
#endif

#include <QWidget>

#ifdef LOGOS_BASECAMP_SHELL_MODULE
#include <utility>

namespace {
std::function<void(const QString&)>& formADensityHandlerSlot() {
    static std::function<void(const QString&)> s_handler;
    return s_handler;
}
}  // namespace

void ShellHostAdapter::setFormADensityHandler(std::function<void(const QString&)> handler)
{
    formADensityHandlerSlot() = std::move(handler);
}
#endif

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
    const auto showSection = [this]() {
        if (!m_observer || !m_backend) return;
        m_observer->onSectionIndexChanged(m_backend->currentActiveSectionIndex());
    };
    connect(m_backend, &MainUIBackend::currentActiveSectionIndexChanged, this, showSection);
    // The person chooses the page that they see: its app did not come, and is loaded again [G1518].
    connect(m_backend, &MainUIBackend::currentSectionChosenAgain, this, showSection);

    connect(m_backend, &MainUIBackend::navigateToApps, this, [this]() {
        if (!m_observer) return;
        m_observer->onNavigateToApps();
    });

    connect(m_backend, &MainUIBackend::pluginWindowRequested, this,
            [this](QWidget* widget, const QString& title, bool cameByItself) {
        if (!m_observer) return;
        m_observer->onPluginWindowRequested(widget, title, cameByItself);
    });

    connect(m_backend, &MainUIBackend::pluginWindowRemoveRequested, this,
            [this](QWidget* widget) {
        if (!m_observer) return;
        m_observer->onPluginWindowRemoveRequested(widget);
    });

    connect(m_backend, &MainUIBackend::appStopped, this,
            [this](QWidget* widget, const QString& name) {
        if (!m_observer) return;
        m_observer->onAppStopped(widget, name);
    });

    connect(m_backend, &MainUIBackend::presentAppRequested, this,
            [this](QWidget* widget) {
        if (!m_observer) return;
        m_observer->onPresentAppRequested(widget);
    });
}

ShellHostAdapter::~ShellHostAdapter() = default;

QObject* ShellHostAdapter::backendObject()
{
    return m_backend.data();
}

int ShellHostAdapter::currentSectionIndex() const
{
    return m_backend ? m_backend->currentActiveSectionIndex() : 0;
}

void ShellHostAdapter::setCurrentSectionIndex(int index)
{
    if (m_backend) m_backend->setCurrentActiveSectionIndex(index);
}

void ShellHostAdapter::loadUiModule(const QString& name)
{
    if (m_backend) m_backend->loadUiModule(name);
}

void ShellHostAdapter::unloadUiModule(const QString& name)
{
    if (m_backend) m_backend->unloadUiModule(name);
}

void ShellHostAdapter::restartUiModule(const QString& name)
{
    if (m_backend) m_backend->restartUiModule(name);
}

void ShellHostAdapter::setCurrentVisibleApp(const QString& name)
{
    if (m_backend) m_backend->setWorkspaceApp(name);   // the shell's workspace is the only one that calls this
}

QString ShellHostAdapter::displayNameFor(const QString& name) const
{
    return m_backend ? m_backend->displayNameFor(name) : name;
}

QString ShellHostAdapter::themesDirectory() const
{
    return LogosBasecampPaths::themesDirectory();
}

void ShellHostAdapter::setViewDensity(const QString& density)
{
    // A view in the shell's process reads the shell's own store; only a view host needs telling.
#if defined(LOGOS_BASECAMP_SHELL_MODULE)
    if (auto& handler = formADensityHandlerSlot()) {
        handler(density);
    }
#elif defined(Q_OS_LINUX) && defined(LOGOS_HAS_WAYLAND_COMPOSITOR)
    logos::views::WaylandProcessQmlSurface::setPersonsDensity(density);
#else
    Q_UNUSED(density);
#endif
}

void ShellHostAdapter::setObserver(IShellObserver* observer)
{
    m_observer = observer;
}

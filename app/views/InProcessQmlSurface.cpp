#include "InProcessQmlSurface.h"

#include "LogosQmlBridge.h"
#include "QmlHotReload.h"
#include "ShellViewHost.h"
#include <lcn/qt/QmlSandbox.h>
#include <lcn/qt/SandboxImages.h>
#include <lcn/qt/SandboxLogging.h>
#include <lcn/qt/ViewDrops.h>

#include <logos/qt/view/context.hpp>
#include <logos/qt/view/surface.hpp>

#include <QCoreApplication>
#include <QDebug>
#include <QEvent>
#include <QDir>
#include <QFileInfo>
#include <QIcon>
#include <QPointer>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQmlError>
#include <QQuickWidget>
#include <QUrl>

namespace logos::views {

namespace {

// Follows the workspace's `logosViewActive` on a view's widget into its Host.
class ActiveWatch final : public QObject {
public:
    ActiveWatch(QObject* widget, ShellViewHost* host) : QObject(widget), m_host(host) { widget->installEventFilter(this); }
    bool eventFilter(QObject* obj, QEvent* e) override
    {
        if (e->type() == QEvent::DynamicPropertyChange && m_host &&
            static_cast<QDynamicPropertyChangeEvent*>(e)->propertyName() == InProcessQmlSurface::kActiveProperty)
            m_host->setActive(obj->property(InProcessQmlSurface::kActiveProperty).toBool());
        return false;
    }

private:
    QPointer<ShellViewHost> m_host;
};

}  // namespace

InProcessQmlSurface::InProcessQmlSurface(QObject* parent)
    : IViewSurfaceHost(parent) {}

InProcessQmlSurface::~InProcessQmlSurface() {
    teardownInternal();
}

QWidget* InProcessQmlSurface::widget() const {
    return m_widget.data();
}

QQuickWidget* InProcessQmlSurface::quickWidget() const {
    return m_quickWidget.data();
}

LogosQmlBridge* InProcessQmlSurface::bridge() const {
    return m_bridge.data();
}

void InProcessQmlSurface::load(const ViewSurfaceSpec& spec) {
    teardownInternal();
    m_spec = spec;

    if (m_spec.appName.isEmpty() || m_spec.qmlViewPath.isEmpty()) {
        emit surfaceFailed(m_spec.appName, QStringLiteral("Invalid QML view specification"));
        return;
    }

    if (!QFileInfo::exists(m_spec.qmlViewPath)) {
        emit surfaceFailed(m_spec.appName,
                           QStringLiteral("QML entry file not found: %1").arg(m_spec.qmlViewPath));
        return;
    }

    m_bridge = new LogosQmlBridge(this);
    m_backendGoneReported = false;

    // The new surface (QML surface design §3.1), beside the old bridge: one `Host` per view.
    if (m_spec.routeSession && m_spec.contractDesc) {
        auto built = logos::qt::view::Surface::build(m_spec.contractDesc);
        if (built) {
            m_viewSurface = *built;
            m_host = std::make_unique<ShellViewHost>(m_spec.appName, m_spec.viewConnection, SaveRecords::shared());
        } else {
            qWarning().noquote() << "InProcessQmlSurface:" << m_spec.appName
                                 << "has no Logos.View: its contract has no surface:"
                                 << QString::fromStdString(built.error());
        }
    }

    connect(m_bridge, &LogosQmlBridge::viewModuleCrashed, this, [this](const QString& mod) {
        if ((mod == m_spec.backendModule || mod == m_spec.appName) && !m_backendGoneReported) {
            m_backendGoneReported = true;
            emit backendCrashed(m_spec.appName);
        }
    });

    // Bind 1:1 app route session if this app has a backend module ([BC-C2]).
    // Zero-module (`modules: []`) passive asset packs get zero route sessions.
    if (!m_spec.backendModule.isEmpty() && m_spec.routeSession && m_spec.contractDesc) {
        m_bridge->registerViewModule(
            m_spec.backendModule,
            m_spec.routeSession,
            m_spec.contractDesc,
            m_spec.prefetchModels);

        // Register appName as an alias for backendModule so QML writing
        // `logos.module("<app>")` or `logos.module("<app>_backend")` share the
        // exact same hydrated DynamicReplica, CborListModel cache, and ready state.
        if (m_spec.appName != m_spec.backendModule) {
            m_bridge->registerViewModuleAlias(m_spec.appName, m_spec.backendModule);
        }

        // Q1 (Fable's QML step 1 review): the surface takes the session's end itself. The session has
        // one end callback, and the old bridge took it in registerViewModule; this replaces it, and
        // backendSessionEnded tells the bridge. So `Backend.stopped` and "unload, don't cover" do not
        // rest on the old bridge, and step 3 removes one listener, not the mechanism.
        {
            const quint64 generation = ++m_loadGeneration;
            QPointer<InProcessQmlSurface> self(this);
            m_spec.routeSession->setSessionEndedCallback([self, generation](std::uint8_t code, std::string_view msg) {
                const QString message = QString::fromUtf8(msg.data(), qsizetype(msg.size()));
                // From the connection's thread: the surface is looked at on the application's.
                QMetaObject::invokeMethod(
                    QCoreApplication::instance(),
                    [self, generation, code, message] {
                        if (self && self->m_loadGeneration == generation) self->backendSessionEnded(code, message);
                    },
                    Qt::QueuedConnection);
            });
        }

        // Hydrate view state & prefetch models BEFORE QML `setSource` (§1A.1).
        QPointer<InProcessQmlSurface> self(this);
        m_bridge->prepareViewModule(
            m_spec.backendModule,
            m_spec.readyTimeoutMs,
            [self](bool ok, const QString& error) {
                if (!self) return;
                if (!ok) {
                    const QString msg = error.isEmpty()
                                            ? QStringLiteral("Backend failed to initialize")
                                            : error;
                    self->teardownInternal();
                    emit self->surfaceFailed(self->m_spec.appName, msg);
                    return;
                }
                if (!self->m_spec.hotReloadDir.isEmpty())
                    self->mountHotReloadView();
                else
                    self->mountQmlView();
            });
        return;
    }

    // Passive asset pack / pure QML view with zero backend routes ([BC-C2]).
    if (!m_spec.hotReloadDir.isEmpty())
        mountHotReloadView();
    else
        mountQmlView();
}

namespace {
// The QML resource checks on the view's folders, before its engine exists (lcn/qt/QmlSandbox.h,
// refuseViewFolders) [G1163]: the refusal, logged, or an empty string when they pass. `developers`: the
// QML file is a developer's --qml-source tree, a new engine per save.
QString refusedFolders(const ViewSurfaceSpec& spec, bool developers)
{
    const QString installDir = !spec.installDir.isEmpty() ? spec.installDir
                                                          : QFileInfo(spec.qmlViewPath).absolutePath();
    return ::lcn::qt::sandbox::refuseViewFolders(installDir, spec.qmlViewPath, QString(), developers, spec.appName);
}
}  // namespace

QQuickWidget* InProcessQmlSurface::createSandboxedQuickWidget() const {
    auto* qmlWidget = new QQuickWidget();
    qmlWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    // No drops on a view (QmlSandbox.h): its window refuses them through configure(), the widget here.
    qmlWidget->setAcceptDrops(false);
    ::lcn::qt::sandbox::refuseDrops(qmlWidget);
    qmlWidget->setObjectName(QStringLiteral("surface.") + m_spec.appName);

    if (QQmlEngine* engine = qmlWidget->engine()) {
        const QString sandboxRoot = !m_spec.installDir.isEmpty()
                                        ? m_spec.installDir
                                        : QFileInfo(m_spec.qmlViewPath).absolutePath();
        const QString appLibDir =
            QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/../lib")).canonicalPath();
        ::lcn::qt::sandbox::configure(engine, sandboxRoot, m_spec.qmlViewPath, appLibDir, m_spec.appName);
        engine->setBaseUrl(QUrl::fromLocalFile(sandboxRoot + QLatin1Char('/')));
    }

    if (m_bridge) {
        QQmlEngine::setObjectOwnership(m_bridge.data(), QQmlEngine::CppOwnership);
        qmlWidget->rootContext()->setContextProperty(QStringLiteral("logos"), m_bridge.data());
    }
    qmlWidget->rootContext()->setContextProperty(QStringLiteral("isActiveTab"), true);
    return qmlWidget;
}

void InProcessQmlSurface::mountQmlView() {
    if (const QString refused = refusedFolders(m_spec, false); !refused.isEmpty()) {
        teardownInternal();
        emit surfaceFailed(m_spec.appName, refused);
        return;
    }
    QQuickWidget* qmlWidget = createSandboxedQuickWidget();

    // A view shares Basecamp's process: a refused Qt module the process has loaded would import
    // past the sandbox (QmlSandbox.h). Then no view loads.
    if (const QStringList inProcess = ::lcn::qt::sandbox::refusedModulesInProcess(qmlWidget->engine());
        !inProcess.isEmpty()) {
        const QString errStr = QStringLiteral("Basecamp has loaded %1, which no view may use, so no view is loaded")
                                   .arg(inProcess.join(QStringLiteral(", ")));
        delete qmlWidget;
        teardownInternal();
        emit surfaceFailed(m_spec.appName, errStr);
        return;
    }

    if (m_spec.beforeSetSource)
        m_spec.beforeSetSource(m_bridge.data(), qmlWidget);
    attachViewContext(qmlWidget);

    if (!m_spec.iconPath.isEmpty() && QFileInfo::exists(m_spec.iconPath)) {
        qmlWidget->setWindowIcon(QIcon(m_spec.iconPath));
    }

    qmlWidget->setSource(QUrl::fromLocalFile(m_spec.qmlViewPath));

    if (qmlWidget->status() == QQuickWidget::Error) {
        QStringList errs;
        for (const QQmlError& e : qmlWidget->errors()) {
            errs.append(e.toString());
            // One line for each error, its text (the view's) quoted (lcn/qt/ViewLog.h).
            qWarning().noquote() << "InProcessQmlSurface: QML load error for" << m_spec.appName << ":"
                                 << ::lcn::qt::sandbox::quoted(e.toString());
        }
        const QString errStr = errs.join(QStringLiteral("\n"));
        delete qmlWidget;
        teardownInternal();
        emit surfaceFailed(m_spec.appName, errStr);
        return;
    }

    if (m_bridge)
        m_bridge->replayViewModuleState();

    m_quickWidget = qmlWidget;
    m_widget = qmlWidget;
    m_loaded = true;

    emit surfaceReady(m_spec.appName, m_widget.data());
}

void InProcessQmlSurface::mountHotReloadView() {
    if (const QString refused = refusedFolders(m_spec, true); !refused.isEmpty()) {
        teardownInternal();
        emit surfaceFailed(m_spec.appName, refused);
        return;
    }
    // As mountQmlView(): the check is the process's, so one engine answers for every reload.
    {
        QQuickWidget* probe = createSandboxedQuickWidget();
        const QStringList inProcess = ::lcn::qt::sandbox::refusedModulesInProcess(probe->engine());
        delete probe;
        if (!inProcess.isEmpty()) {
            teardownInternal();
            emit surfaceFailed(m_spec.appName,
                               QStringLiteral("Basecamp has loaded %1, which no view may use, so no view is loaded")
                                   .arg(inProcess.join(QStringLiteral(", "))));
            return;
        }
    }
    auto* view = new QmlHotReloadView(
        m_spec.appName,
        m_spec.hotReloadDir,
        QUrl::fromLocalFile(m_spec.qmlViewPath),
        m_bridge.data(),
        [this]() -> QQuickWidget* {
            // A new engine per save: the folders are checked again for each (QmlHotReload.cpp).
            if (!refusedFolders(m_spec, true).isEmpty()) return nullptr;
            QQuickWidget* qw = createSandboxedQuickWidget();
            if (m_spec.beforeSetSource)
                m_spec.beforeSetSource(m_bridge.data(), qw);
            attachViewContext(qw);
            return qw;
        });

    if (!m_spec.iconPath.isEmpty() && QFileInfo::exists(m_spec.iconPath)) {
        view->setWindowIcon(QIcon(m_spec.iconPath));
    }

    connect(view, &QmlHotReloadView::viewReplaced, this, [this](QQuickWidget* qw) {
        m_quickWidget = qw;
        emit activeQuickWidgetChanged(qw);
    });

    view->load();
    m_hotReloadView = view;
    m_quickWidget = view->quickWidget();
    m_widget = view;
    m_loaded = true;

    emit surfaceReady(m_spec.appName, m_widget.data());
}

bool InProcessQmlSurface::reload() {
    if (m_hotReloadView)
        return m_hotReloadView->load();
    if (!m_quickWidget || !m_bridge || m_spec.qmlViewPath.isEmpty()) return false;
    m_bridge->abandonPendingCalls();
    m_bridge->abandonPendingIntents();
    // Every callback of the old view dropped, its calls cancelled, its files and saves released.
    if (auto* context = viewContext()) context->reload();
    m_quickWidget->setSource(QUrl());
    m_quickWidget->engine()->clearComponentCache();
    m_quickWidget->setSource(QUrl::fromLocalFile(m_spec.qmlViewPath));
    if (m_quickWidget->status() == QQuickWidget::Error) {
        return false;
    }
    m_bridge->replayViewModuleState();
    return true;
}

void InProcessQmlSurface::unload() {
    teardownInternal();
}

// teardownInternal leaves the widget to its owner: the workspace keeps it, empty, until the app goes.
void InProcessQmlSurface::stopView() {
    teardownInternal();
}

logos::qt::view::ViewContext* InProcessQmlSurface::viewContext() const {
    if (!m_quickWidget) return nullptr;
    return logos::qt::view::ViewContext::forEngine(m_quickWidget->engine());
}

void InProcessQmlSurface::attachViewContext(QQuickWidget* widget) {
    if (!m_host || !m_viewSurface || !widget || !widget->engine()) return;
    QQmlEngine* engine = widget->engine();
    m_host->setDialogParent(widget);
    m_host->setImages(qobject_cast<::lcn::qt::sandbox::SandboxImages*>(
        engine->rootContext()->contextProperty(QStringLiteral("SandboxImages")).value<QObject*>()));
    logos::qt::view::registerLogosView();
    auto* context = new logos::qt::view::ViewContext(engine, m_viewSurface, m_spec.routeSession, m_host.get(), widget);
    m_viewContexts.append(context);
    // In front only once the workspace says so.
    context->setActive(m_host->isActive());
    connect(m_host.get(), &ShellViewHost::activeChanged, context, &logos::qt::view::ViewContext::setActive);
    new ActiveWatch(widget, m_host.get());
    context->start();
}

void InProcessQmlSurface::backendSessionEnded(int code, const QString& message) {
    // [IMPL] UNAVAILABLE: the backend can no longer be reached. The route's code and words follow.
    const QString text = QStringLiteral("the backend stopped (its route ended, code %1%2)")
                             .arg(code)
                             .arg(message.isEmpty() ? QString() : QStringLiteral(": ") + message);
    for (const QPointer<logos::qt::view::ViewContext>& context : std::as_const(m_viewContexts))
        if (context) context->backendStopped(QStringLiteral("UNAVAILABLE"), text);
    if (m_bridge && m_bridge->hasViewModule(m_spec.backendModule))
        m_bridge->notifyViewModuleCrashed(m_spec.backendModule);
    if (!m_backendGoneReported) {
        m_backendGoneReported = true;
        emit backendCrashed(m_spec.appName);
    }
}

void InProcessQmlSurface::teardownInternal() {
    ++m_loadGeneration;
    m_loaded = false;
    // Each view's files and saves go back through the host before it goes.
    for (const QPointer<logos::qt::view::ViewContext>& context : std::as_const(m_viewContexts))
        delete context.data();
    m_viewContexts.clear();
    m_host.reset();
    m_viewSurface.reset();
    if (m_bridge) {
        m_bridge->abandonPendingCalls();
        m_bridge->abandonPendingIntents();
        if (!m_spec.backendModule.isEmpty()) {
            m_bridge->unregisterViewModule(m_spec.backendModule);
        }
        if (!m_spec.appName.isEmpty() && m_spec.appName != m_spec.backendModule) {
            m_bridge->unregisterViewModule(m_spec.appName);
        }
    }
    if (m_spec.routeSession) {
        m_spec.routeSession->close();
        m_spec.routeSession.reset();
    }
    if (m_quickWidget) {
        m_quickWidget->setSource(QUrl());
        m_quickWidget = nullptr;
    }
    m_hotReloadView = nullptr;
    m_widget = nullptr;
    if (m_bridge) {
        delete m_bridge;
        m_bridge = nullptr;
    }
}

}  // namespace logos::views

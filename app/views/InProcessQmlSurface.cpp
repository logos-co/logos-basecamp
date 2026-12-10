#include "InProcessQmlSurface.h"

#include "LogosQmlBridge.h"
#include "QmlHotReload.h"
#include "restricted/QmlSandbox.h"
#include "restricted/ViewDrops.h"

#include <QCoreApplication>
#include <QDebug>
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

    connect(m_bridge, &LogosQmlBridge::viewModuleCrashed, this, [this](const QString& mod) {
        if (mod == m_spec.backendModule || mod == m_spec.appName) {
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

QQuickWidget* InProcessQmlSurface::createSandboxedQuickWidget() const {
    auto* qmlWidget = new QQuickWidget();
    qmlWidget->setResizeMode(QQuickWidget::SizeRootObjectToView);
    // No drops on a view (QmlSandbox.h): its window refuses them through configure(), the widget here.
    qmlWidget->setAcceptDrops(false);
    ::QmlSandbox::refuseDrops(qmlWidget);
    qmlWidget->setObjectName(QStringLiteral("surface.") + m_spec.appName);

    if (QQmlEngine* engine = qmlWidget->engine()) {
        const QString sandboxRoot = !m_spec.installDir.isEmpty()
                                        ? m_spec.installDir
                                        : QFileInfo(m_spec.qmlViewPath).absolutePath();
        const QString appLibDir =
            QDir(QCoreApplication::applicationDirPath() + QStringLiteral("/../lib")).canonicalPath();
        ::QmlSandbox::configure(engine, sandboxRoot, m_spec.qmlViewPath, appLibDir, m_spec.appName);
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
    QQuickWidget* qmlWidget = createSandboxedQuickWidget();

    // A view shares Basecamp's process: a refused Qt module the process has loaded would import
    // past the sandbox (QmlSandbox.h). Then no view loads.
    if (const QStringList inProcess = ::QmlSandbox::refusedModulesInProcess(qmlWidget->engine());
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

    if (!m_spec.iconPath.isEmpty() && QFileInfo::exists(m_spec.iconPath)) {
        qmlWidget->setWindowIcon(QIcon(m_spec.iconPath));
    }

    qmlWidget->setSource(QUrl::fromLocalFile(m_spec.qmlViewPath));

    if (qmlWidget->status() == QQuickWidget::Error) {
        QStringList errs;
        for (const QQmlError& e : qmlWidget->errors()) {
            errs.append(e.toString());
        }
        const QString errStr = errs.join(QStringLiteral("\n"));
        qWarning().noquote() << "InProcessQmlSurface: QML load error for" << m_spec.appName << ":"
                             << errStr;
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
    // As mountQmlView(): the check is the process's, so one engine answers for every reload.
    {
        QQuickWidget* probe = createSandboxedQuickWidget();
        const QStringList inProcess = ::QmlSandbox::refusedModulesInProcess(probe->engine());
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
        [this]() {
            QQuickWidget* qw = createSandboxedQuickWidget();
            if (m_spec.beforeSetSource)
                m_spec.beforeSetSource(m_bridge.data(), qw);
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

void InProcessQmlSurface::teardownInternal() {
    m_loaded = false;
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

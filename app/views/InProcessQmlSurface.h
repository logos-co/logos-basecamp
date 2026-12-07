#pragma once

#include "IViewSurfaceHost.h"

#include <QPointer>

class QQuickWidget;
class QmlHotReloadView;

namespace logos::views {

// Phase 2 default `IViewSurfaceHost` implementation (Mode V0, §1B):
// hosts a UI app's pure QML view inside an in-process `QQuickWidget` confined by
// Basecamp's `QmlSandbox`, exposing `LogosQmlBridge` v2 bound 1:1 to the app's
// `IAppRouteSession` (`DaemonAppRouteSession` in Mode T2, or `InProcessAppRouteSession`
// in Mode T1 / tests). Zero `ui-host`, zero `QRemoteObjectNode`.
class InProcessQmlSurface final : public IViewSurfaceHost {
    Q_OBJECT
public:
    explicit InProcessQmlSurface(QObject* parent = nullptr);
    ~InProcessQmlSurface() override;

    QWidget* widget() const override;
    QQuickWidget* quickWidget() const override;
    LogosQmlBridge* bridge() const override;
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession() const override { return m_spec.routeSession; }
    QString appName() const override { return m_spec.appName; }
    QString backendModule() const override { return m_spec.backendModule; }
    bool isLoaded() const override { return m_loaded; }

    void load(const ViewSurfaceSpec& spec) override;
    bool reload() override;
    void unload() override;

private:
    QQuickWidget* createSandboxedQuickWidget() const;
    void mountQmlView();
    void mountHotReloadView();
    void teardownInternal();

    ViewSurfaceSpec m_spec;
    QPointer<QWidget> m_widget;
    QPointer<QQuickWidget> m_quickWidget;
    QPointer<QmlHotReloadView> m_hotReloadView;
    QPointer<LogosQmlBridge> m_bridge;
    bool m_loaded = false;
};

}  // namespace logos::views

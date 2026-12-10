#pragma once

#include "IViewSurfaceHost.h"

#include <logos/qt/view/context.hpp>

#include <QList>
#include <QPointer>

#include <memory>

class QQuickWidget;
class QmlHotReloadView;

namespace logos::qt::view {
class Surface;
}  // namespace logos::qt::view

namespace logos::views {

class ShellViewHost;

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
    void stopView() override;

    // The view's `Host` services (QML surface design §3.1): null for a pack with no backend, or a
    // contract the new surface cannot be built from (the old bridge still serves it).
    ShellViewHost* host() const { return m_host.get(); }
    // The `Logos.View` of the view's current engine, or null.
    logos::qt::view::ViewContext* viewContext() const;

    // The dynamic property the shell's workspace sets on a view's widget: whether its tab is in front.
    static constexpr const char* kActiveProperty = "logosViewActive";

private:
    QQuickWidget* createSandboxedQuickWidget() const;
    // `import Logos.View 1.0` for `widget`'s engine, before its QML loads, beside the old bridge.
    void attachViewContext(QQuickWidget* widget);
    void mountQmlView();
    void mountHotReloadView();
    void teardownInternal();
    // The route session ended (Q1, Fable's QML step 1 review): `Backend.stopped` in each view
    // context, the old bridge told, and backendCrashed once.
    void backendSessionEnded(int code, const QString& message);

    ViewSurfaceSpec m_spec;
    QPointer<QWidget> m_widget;
    QPointer<QQuickWidget> m_quickWidget;
    QPointer<QmlHotReloadView> m_hotReloadView;
    QPointer<LogosQmlBridge> m_bridge;
    std::shared_ptr<const logos::qt::view::Surface> m_viewSurface;
    std::unique_ptr<ShellViewHost> m_host;
    // One per engine (a hot reload makes a new engine); each is deleted before the host.
    QList<QPointer<logos::qt::view::ViewContext>> m_viewContexts;
    bool m_loaded = false;
    // backendCrashed once per load: the old bridge reports the backend and then its alias, the app.
    bool m_backendGoneReported = false;
    // Each load and each teardown counts one: a session's end from an earlier load is not this one's.
    quint64 m_loadGeneration = 0;
};

}  // namespace logos::views

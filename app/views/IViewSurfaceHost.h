#pragma once

#include <logos/qt/app_route_session.hpp>
#include <logos/qt/contract_desc.hpp>

#include <QObject>
#include <QString>
#include <QStringList>

#include <functional>
#include <memory>

class LogosQmlBridge;
class QQuickWidget;
class QWidget;

namespace logos::views {

// Specification for hosting one UI app's QML view behind `IViewSurfaceHost` (§1B).
// Switching between Mode V0 (`InProcessQmlSurface`) and Phase 5+ out-of-process
// surfaces (`WaylandProcessQmlSurface` / `RenderControlQmlSurface`) requires zero
// changes to `.lgx` packages, `<app>_backend`, or `Main.qml`.
struct ViewSurfaceSpec {
    QString appName;
    QString installDir;        // Verified root directory for app QML & resources
    QString qmlViewPath;       // Verified entry QML file inside installDir
    QString iconPath;
    QString hotReloadDir;      // Optional standalone --qml-source directory

    // Optional 1:1 backend binding ([BC-C2]). Empty for `modules: []` passive asset packs.
    QString backendModule;
    QString bridgeSocketPath;          // `<session>/run/basecamp.sock` for out-of-process hosts
    QString schemaPath;                // Verified `<app>_backend.lcnbd` path
    QString expectedContractRootHex;   // Optional 64-hex BLAKE3-256 contract root
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession;
    std::shared_ptr<logos::qt::ContractDescription> contractDesc;
    QStringList prefetchModels;
    int readyTimeoutMs = 30000;

    // Host hook called right after the sandboxed QQuickWidget is constructed and
    // `logos` is attached to its context, BEFORE `setSource()` executes any QML
    // (used to attach `IntentBridgeAdapter` and `IntentsModuleHost::watchView`).
    std::function<void(LogosQmlBridge*, QQuickWidget*)> beforeSetSource;
};

// Host-shell view surface abstraction (§1B).
class IViewSurfaceHost : public QObject {
    Q_OBJECT
public:
    explicit IViewSurfaceHost(QObject* parent = nullptr) : QObject(parent) {}
    ~IViewSurfaceHost() override = default;

    // The QWidget embedded into Basecamp's workspace/content stack.
    virtual QWidget* widget() const = 0;

    // The underlying QQuickWidget (or active QQuickWidget inside QmlHotReloadView).
    virtual QQuickWidget* quickWidget() const = 0;

    // The view's `LogosQmlBridge` v2 (for IntentBridgeAdapter attachment & sensitive intents).
    virtual LogosQmlBridge* bridge() const = 0;

    // The 1:1 app route session bound to `<app>_backend` (null for passive asset packs).
    virtual std::shared_ptr<logos::qt::IAppRouteSession> routeSession() const = 0;

    virtual QString appName() const = 0;
    virtual QString backendModule() const = 0;
    virtual bool isLoaded() const = 0;

    // Prepares the backend (hydrating view state & prefetch models before QML setSource),
    // applies `QmlSandbox` confinement, and mounts the view.
    virtual void load(const ViewSurfaceSpec& spec) = 0;

    // Reloads QML safely (cancelling in-flight calls & replaying ready state).
    virtual bool reload() = 0;

    // Unmounts QML, cancels in-flight calls, and closes the 1:1 route session.
    virtual void unload() = 0;

signals:
    void surfaceReady(const QString& appName, QWidget* widget);
    void surfaceFailed(const QString& appName, const QString& error);
    void backendCrashed(const QString& appName);
    void surfaceHung(const QString& appName);
    void surfaceCrashed(const QString& appName, int exitCode);
    void activeQuickWidgetChanged(QQuickWidget* view);
};

}  // namespace logos::views

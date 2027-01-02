#pragma once

#include <logos/qt/app_route_session.hpp>
#include <logos/qt/contract_desc.hpp>

#include <QObject>
#include <QString>
#include <QStringList>

#include <QVariantMap>

#include <functional>
#include <memory>

class LogosQmlBridge;

namespace logos::lcn {
class ViewConnection;
}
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
    QString hotReloadDir;      // Optional standalone --qml-source directory

    // The app's backend, as its view names it. Empty for `modules: []` passive asset packs.
    QString backendModule;
    // [B1A-R10] Q5 view module name (e.g. "b1_probe_view") for Form A/B lookup.
    QString viewModule;
    // [G967 on] The app's view instance: a view host process inherits a fresh view connection
    // from it at each start (never a socket path), and the shell passes picked files on it.
    std::shared_ptr<logos::lcn::ViewConnection> viewConnection;
    QString viewKey;                   // the pair id: names the view host's private runtime dir
    QString schemaPath;                // Verified `<app>_backend.lcnbd` path
    // The contract root the view instance's one target must have (32 bytes; empty: unchecked). The
    // shell checks it when it greets the view connection, before the view exists.
    QByteArray expectedTargetRoot;
    // In-process views: the view connection greeted in Basecamp's process.
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession;
    std::shared_ptr<logos::qt::ContractDescription> contractDesc;
    QStringList prefetchModels;
    int readyTimeoutMs = 30000;

    // Host hook called right after the sandboxed QQuickWidget is constructed and
    // `logos` is attached to its context, BEFORE `setSource()` executes any QML
    // (used to attach `IntentBridgeAdapter` and `IntentsModuleHost::watchView`).
    std::function<void(LogosQmlBridge*, QQuickWidget*)> beforeSetSource;

    // Shows the shell's file picker for a view host process and passes the chosen file to the
    // app's view instance; `done` gets {fileId, filename, totalBytes}, or an intent error code.
    using FilePickDone = std::function<void(const QVariantMap& result, const QString& errorCode)>;
    std::function<void(const QString& title, const QString& filter, FilePickDone done)> pickFile;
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
    // The Runtime's instance that its view is; empty: not known.
    virtual QString viewInstance() const { return {}; }

    // Prepares the backend (hydrating view state & prefetch models before QML setSource),
    // applies `QmlSandbox` confinement, and mounts the view.
    virtual void load(const ViewSurfaceSpec& spec) = 0;

    // Reloads QML safely (cancelling in-flight calls & replaying ready state).
    virtual bool reload() = 0;

    // Unmounts QML, cancels in-flight calls, and closes the 1:1 route session.
    virtual void unload() = 0;

    // The view stops and its widget stays, empty, for the shell's stopped panel to stand in front of:
    // in process its views' contexts, QML and route session go; out of process the view host stops.
    // Its backend stopped or its view connection ended (Fable, 2026-12-10: "unload, don't cover").
    // unload() still ends the rest, and the widget goes with the app.
    virtual void stopView() = 0;

    // The same for a view that has ended by itself or by command, some time after that: a surface whose view may have been started again
    // by somebody meanwhile leaves that run alone [G1501].
    virtual void stopEndedView() { stopView(); }

signals:
    void surfaceReady(const QString& appName, QWidget* widget);
    void surfaceFailed(const QString& appName, const QString& error);
    void backendCrashed(const QString& appName);
    void surfaceHung(const QString& appName);
    void surfaceCrashed(const QString& appName, int exitCode);
    void activeQuickWidgetChanged(QQuickWidget* view);
};

}  // namespace logos::views

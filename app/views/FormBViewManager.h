#pragma once
// FormBViewManager.h: Form B shared host group `"ui"` embedder controller for `basecamp_shell`
// (`G1266`, `Q4`, `PRESENTATION-PROFILE.md` §5-§8, `G1109`).
//
// Wraps `logos-qt-host`'s `LcnQt::embed::FormBEmbedder` over `lcn_form_b_host_v1` +
// `lcn_trusted_qt_host_v1`:
//   - Registers `basecamp_shell` as the process's Form B embedder (`FormBEmbedder::start()`),
//     which replays any already-live group view surfaces synchronously.
//   - Acquires RAII `FormBSurfaceHandle` holds on mounted views (`QQuickWidget*` per view,
//     keyed strictly by Runtime-authenticated `(moduleName, instanceId)`).
//   - Releases surface holds synchronously inside `viewWithdrawing` (`Qt::DirectConnection`,
//     strict `G1109` withdraw invariant — zero dangling holds when a view stops!).
//   - Routes `QEvent::Quit` / Cmd-Q / Dock Quit via `FormBEmbedder::quitRequested` so the shell
//     triggers `D2` `stop-group("ui")` without exiting `lcn-qt-host` out from under the Loader.
//   - Propagates active view focus (`setActiveView`/`clearActiveView`) and theme density.

#include <lcn/form_b_host.h>
#include <lcn/qt/embed/FormBEmbedder.hpp>
#include <lcn/trusted_qt_host.h>

#include <QObject>
#include <QString>

#include <cstdint>
#include <map>
#include <memory>
#include <vector>

class QQmlEngine;
class QWidget;

namespace logos::views {

class FormBViewManager final : public QObject {
    Q_OBJECT

public:
    FormBViewManager(const lcn_form_b_host_v1_t* formBHost,
                     const lcn_trusted_qt_host_v1_t* trustedHost,
                     QWidget* parentWindow,
                     const QString& saveRecordsPath,
                     bool interceptQuit = true,
                     QObject* parent = nullptr);
    ~FormBViewManager() override;

    FormBViewManager(const FormBViewManager&) = delete;
    FormBViewManager& operator=(const FormBViewManager&) = delete;

    // Must be called synchronously on the Qt GUI thread inside `_basecamp_shell_init` (`Q4-C1`)
    // when running in real `lcn-qt-host --group`.
    bool start(QString* errorOut = nullptr);

    // Runs revised `G1109` embedder teardown and unregisters cleanly.
    void teardownWindow(QWidget* mainWindow, QQmlEngine* embedderEngine = nullptr);
    void shutdown();

    bool isRunning() const noexcept;

    bool setActiveView(const QString& moduleName, const QString& instanceId);
    void clearActiveView();
    bool setDensity(const QString& density);

    QWidget* surfaceWidget(const QString& moduleName, const QString& instanceId) const;
    std::uint64_t surfaceIdFor(const QString& moduleName, const QString& instanceId) const;
    int openViewCount() const;

    ::lcn::qt::embed::FormBEmbedder* embedder() const noexcept { return m_embedder.get(); }

signals:
    void viewSurfaceMounted(const QString& moduleName, const QString& instanceId, QWidget* widget);
    // Emitted directly and synchronously on the Qt GUI thread during `G1109` withdraw BEFORE
    // `FormBSurfaceHandle::release()` detaches the widget.
    void viewSurfaceUnmounted(const QString& moduleName, const QString& instanceId);
    void quitRequested();

private:
    struct MountedHandle {
        QString moduleName;
        QString instanceId;
        ::lcn::qt::embed::FormBSurfaceHandle handle;
    };

    void onEmbedderViewRegistered(const ::lcn::qt::embed::FormBSurfaceMetadata& info);
    void onEmbedderViewWithdrawing(quint64 surfaceId);

    const lcn_form_b_host_v1_t* m_formBHost = nullptr;
    const lcn_trusted_qt_host_v1_t* m_trustedHost = nullptr;
    QWidget* m_parentWindow = nullptr;
    QString m_saveRecordsPath;
    bool m_interceptQuit = true;
    bool m_starting = false;
    bool m_stopped = false;

    std::unique_ptr<::lcn::qt::embed::FormBEmbedder> m_embedder;
    std::map<std::uint64_t, MountedHandle> m_handles;
    std::vector<::lcn::qt::embed::FormBSurfaceMetadata> m_pendingReplays;
};

}  // namespace logos::views

#pragma once
// FormAViewManager.h: Linux Form A embedder controller for `basecamp_shell` (`G1265`).
//
// Wraps `logos-qt-host`'s `LcnQt::embed` (`FormACompositor` + `FormAChannelHost` +
// `FormAFileService`) over `lcn_trusted_qt_host_v1`:
//   - Registers C2's `"surface"` channel handler on `hostTable->register_channel_handler`
//     (handing off delivered fds thread-safely to `FormAChannelHost::acceptChannelFromMemberThread`).
//   - Auto-subscribes `FormACompositor` to `hostTable->register_trusted_dialog_observer` (`Q3-C4`)
//     so opening any trusted Widgets dialog immediately revokes Wayland keyboard focus from views.
//   - Mounts/unmounts view `QWidget*` surfaces keyed strictly by Runtime-authenticated
//     `(moduleName, instanceId)`, NEVER by view-supplied text.
//   - Propagates active view focus (`setActiveView`/`clearActiveView`) and theme density.
//   - Emits `viewUnresponsive` so the shell shows a non-blocking "Stop App" banner (calling async
//     `stop_module`, never killing the view process directly, `PRESENTATION-PROFILE.md` §4).

#include <lcn/trusted_qt_host.h>
#include <lcn/qt/embed/FormAChannelHost.hpp>
#include <lcn/qt/embed/FormACompositor.hpp>
#include <lcn/qt/embed/FormAFileService.hpp>

#include <QImage>
#include <QMap>
#include <QObject>
#include <QPair>
#include <QString>

#include <memory>

class QWidget;

namespace logos::views {

class FormAViewManager final : public QObject {
    Q_OBJECT

public:
    FormAViewManager(const lcn_trusted_qt_host_v1_t* hostTable,
                     QWidget* parentWindow,
                     const QString& saveRecordsPath,
                     QObject* parent = nullptr);
    ~FormAViewManager() override;

    FormAViewManager(const FormAViewManager&) = delete;
    FormAViewManager& operator=(const FormAViewManager&) = delete;

    // Starts the socketless FormACompositor, sweeps stale Form A save temp files, and registers
    // C2's channel handler on `hostTable`.
    bool start(QString* errorOut = nullptr);

    // Ordered teardown (`G1109`): unregisters C2 channel handler, closes all open view channels,
    // and destroys channel host & compositor cleanly.
    void shutdown();

    bool isRunning() const noexcept;

    void setActiveView(const QString& moduleName, const QString& instanceId);
    void clearActiveView();
    bool setDensity(const QString& density);
    void closeViewChannel(const QString& moduleName, const QString& instanceId);

    QWidget* surfaceWidget(const QString& moduleName, const QString& instanceId) const;
    QImage lastFrame(const QString& moduleName, const QString& instanceId) const;
    bool isTrustedDialogOpen() const noexcept;
    int openViewCount() const;

    ::lcn::qt::embed::FormACompositor* compositor() const noexcept { return m_compositor.get(); }
    ::lcn::qt::embed::FormAChannelHost* channelHost() const noexcept { return m_channelHost.get(); }
    ::lcn::qt::embed::FormAFileService* fileService() const noexcept { return m_fileService.get(); }

signals:
    void viewSurfaceMounted(const QString& moduleName, const QString& instanceId, QWidget* widget);
    void viewSurfaceUnmounted(const QString& moduleName, const QString& instanceId);
    void viewFrameUpdated(const QString& moduleName, const QString& instanceId);
    void viewConnected(const QString& moduleName, const QString& instanceId);
    void viewDisconnected(const QString& moduleName, const QString& instanceId, const QString& reason);
    void viewUnresponsive(const QString& moduleName, const QString& instanceId);
    void viewResponsive(const QString& moduleName, const QString& instanceId);

private:
    static void channelTrampoline(void* user,
                                  const char* channelName,
                                  const char* peerModule,
                                  const char* peerInstanceId,
                                  int fd);

    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    QWidget* m_parentWindow = nullptr;
    QString m_saveRecordsPath;
    bool m_channelRegistered = false;
    bool m_stopped = false;

    std::unique_ptr<::lcn::qt::embed::FormACompositor> m_compositor;
    std::unique_ptr<::lcn::qt::embed::FormAFileService> m_fileService;
    std::unique_ptr<::lcn::qt::embed::FormAChannelHost> m_channelHost;
};

}  // namespace logos::views

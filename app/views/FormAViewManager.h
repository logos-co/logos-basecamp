#pragma once
// FormAViewManager.h: Linux Form A embedder controller for `basecamp_shell` (`G1265`).
//
// Wraps `logos-qt-host`'s `LcnQt::embed` (`FormACompositor` + `FormAChannelHost` +
// `FormAFileService`) over `lcn_trusted_qt_host_v1`:
//   - Registers C2's `"surface"` channel handler on `hostTable->register_channel_handler`
//     (handing off delivered fds thread-safely to `FormAChannelHost::acceptChannelFromMemberThread`),
//     from the shell's init on, and keeps what comes before the window is there [G1517].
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
#include <QSet>
#include <QString>

#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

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

    // Registers C2's channel handler on `hostTable`. In the shell's init: core opens a view's channel once, as soon as both are ready,
    // and a view whose channel was closed runs on without a picture. What comes before `start()` is kept for it [G1517].
    bool listen(QString* errorOut = nullptr);

    // Starts the socketless FormACompositor, sweeps stale Form A save temp files, and takes the channels. Until `nowTheViewsAreNew()` each
    // is of a view that ran already. Of these it takes the ones that `mayBeShown` allows, which is asked on any thread, one at a time. The
    // others' are closed, unread, with `viewLeftOut`.
    bool start(QString* errorOut = nullptr, std::function<bool(const QString& moduleName)> mayBeShown = {});
    void nowTheViewsAreNew();

    // Ordered teardown (`G1109`): unregisters C2 channel handler, closes all open view channels,
    // and destroys channel host & compositor cleanly.
    void shutdown();

    bool isRunning() const noexcept;

    // The view's channel came before `nowTheViewsAreNew()`: it ran already when the window was made.
    bool wasThereBefore(const QString& moduleName, const QString& instanceId) const;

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
    void viewLeftOut(const QString& moduleName, const QString& instanceId);

private:
    struct EarlyChannel {
        std::string name, module, instance;
        int fd;
    };
    // What the host calls. It takes its handler back without waiting for a call that has begun, so a channel can come after this manager is
    // gone. The door is therefore never freed, and nobody is behind it then. Only one manager at a time has the host's handler.
    struct Door {
        std::mutex mu;
        FormAViewManager* manager = nullptr;
    };
    static Door& door();

    static void channelTrampoline(void* user,
                                  const char* channelName,
                                  const char* peerModule,
                                  const char* peerInstanceId,
                                  int fd);
    void take(const EarlyChannel& channel);   // under the door's lock

    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    QWidget* m_parentWindow = nullptr;
    QString m_saveRecordsPath;
    bool m_channelRegistered = false;
    bool m_stopped = false;

    bool m_takesChannels = false;   // this and the next four under the door's lock: channels come on the member's thread
    std::vector<EarlyChannel> m_early;
    bool m_viewsAreNew = false;
    std::function<bool(const QString&)> m_mayBeShown;
    QSet<std::pair<QString, QString>> m_before;

    std::unique_ptr<::lcn::qt::embed::FormACompositor> m_compositor;
    std::unique_ptr<::lcn::qt::embed::FormAFileService> m_fileService;
    std::unique_ptr<::lcn::qt::embed::FormAChannelHost> m_channelHost;
};

}  // namespace logos::views

#ifndef WINDOW_H
#define WINDOW_H

#include "ICoreRuntime.h"
#include "utils/HostProfile.h"

#include <QDialog>
#include <QElapsedTimer>
#include <QMainWindow>
#include <QSystemTrayIcon>
// QPointer<QScreen> needs QScreen COMPLETE -- QPointer static_asserts that its
// argument derives from QObject, so a forward declaration is not enough.
#include <QPointer>
#include <QScreen>
#include <QSize>
#include <functional>
#include <QWindow>

class IntentsModuleHost;
class MainUIBackend;
class ShellHostAdapter;
class IShellView;
class QMenu;
class QAction;
class QCloseEvent;
class QResizeEvent;
class QShowEvent;
class QWidget;

#include <lcn/trusted_qt_host.h>

namespace logos::dialogs {
class SheetGate;
class TrustedDialogsController;
}


class Window : public QMainWindow
{
    Q_OBJECT

public:
    // `intentsHost`: intents_module's presenter, already claimed; null when it
    // is off. The window's backend takes it.
    explicit Window(ICoreRuntime* core,
                    const LogosBasecamp::HostProfile& hostProfile,
                    IntentsModuleHost* intentsHost = nullptr,
                    QWidget *parent = nullptr,
                    const lcn_trusted_qt_host_v1_t* hostTable = nullptr,
                    std::function<void()> quitHandler = {});
    ~Window();

    MainUIBackend* backend() const noexcept { return m_backend; }
    ShellHostAdapter* hostAdapter() const noexcept { return m_hostAdapter; }
    // Every dialog over this window opens through it.
    logos::dialogs::SheetGate* sheets() const noexcept { return m_sheets; }

    // How a clicked `basecamp://` link brings this window forward. Set from
    // main(), which owns the window; forwarded to the backend's link
    // coordinator, which is several layers down and has no view of the shell.
    void setLinkRaiseHandler(std::function<void()> raise);

    // Bring this window back and put the app in front. Public for the two
    // paths that arrive from outside the process — a second launch and a
    // clicked link — because show()/raise()/activateWindow() is not enough on
    // macOS or on a minimised X11/Wayland window, and the platform handling
    // lives in here.
    Q_SLOT void restoreWindow();

    // In place of the first show(): the window comes with restoreWindow(). `told`: the person had heard that an app waits.
    void startHidden(bool told);

    // The quit handler's Quit begins: no sheet comes any more, and the one that says that the last Quit failed goes.
    void quitBegins();
    // It has failed: the window comes back and says so, the icon is there again, and the X and the sheets work again.
    void goOn();

    // A Quit of a program without a quit handler, before its event loop ends: no sheet stays open, and the window goes.
    void endForQuit();

    // The size to open at and grow back to, before show(); a dimension <= 0
    // keeps the current one. A plain resize() before show() is undone by the
    // first fit, which restores m_desiredSize.
    void setLaunchSize(int width, int height);

protected:
    void changeEvent(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;
    void resizeEvent(QResizeEvent *event) override;
    void showEvent(QShowEvent *event) override;

private slots:
    void iconActivated(QSystemTrayIcon::ActivationReason reason);
    void quitApplication();

private:
    void setupUi(const LogosBasecamp::HostProfile& hostProfile,
                 IntentsModuleHost* intentsHost,
                 const lcn_trusted_qt_host_v1_t* hostTable);
    // Resize the window so its FRAME fits the available geometry of the screen
    // it is on -- shrinking when it does not fit, and growing back toward
    // m_desiredSize when room returns. Runs at first show (frame margins are
    // unknown until the platform window exists, so the constructor's clamp
    // cannot account for them) and again whenever that screen changes under a
    // running window: an RDP session with /dynamic-resolution shrinks the
    // desktop live.
    //
    // EVERY guard lives in here rather than in the callers, so all three entry
    // points are covered by construction. No-op whenever the window already has
    // the right size, which is both the normal case and what makes it
    // non-recursive.
    void fitFrameToAvailableGeometry();
    // Coalesce a burst of screen changes into one fit on a later event-loop
    // turn. An RDP client resizes the desktop continuously while its own window
    // is dragged; fitting each intermediate would chase the drag.
    void scheduleFitToScreen();
    // (Re-)point the screen watch at the screen the window is on now.
    // Idempotent; safe on every show and every screen change.
    void rebindScreenWatch();
    // Whether there is a place for the icon now, and the icon in it. Some panels come later than Basecamp, and some go.
    bool hasTrayIcon();
    void createTrayIcon();
    void setIcon(bool appWaits);
    // What the X does, on every system: Basecamp goes on. The first time a sheet says so.
    Q_SLOT void hideWindow();
    void explainHiding();
    void sayThatTheQuitFailed();
    bool isWindowShown() const;
#ifdef Q_OS_MAC
    QElapsedTimer m_startedHidden;
    void setupMacOSDockReopen();
    void createMenuBar();
#endif

    ICoreRuntime* m_core; // not owned; owned by main()
    std::function<void()> m_quitHandler;

    // Ownership of the UI backend lives HERE, not in the shell. The shell
    // borrows it through m_hostAdapter and can be torn down independently —
    // which is what lets it become a separate image later. Destroyed
    // explicitly and in order by ~Window; see the comment there.
    MainUIBackend*    m_backend    = nullptr;
    ShellHostAdapter* m_hostAdapter = nullptr;
    logos::dialogs::SheetGate* m_sheets = nullptr;
    QPointer<QDialog> m_quitFailed;
    QMetaObject::Connection m_untilInFront;   // the Quit has failed, and nobody was there to hear it
    logos::dialogs::TrustedDialogsController* m_trustedDialogs = nullptr;
    const lcn_trusted_qt_host_v1_t* m_hostTable = nullptr;
    // The plugin's root instance, reached only through the interface — this
    // image never names MainShellView. Owned by QPluginLoader, not by us.
    IShellView*       m_shellView  = nullptr;
    QSystemTrayIcon* m_trayIcon;
    QMenu* m_trayIconMenu;
    QAction* m_appWaitsAction = nullptr;
    QAction* m_openAction = nullptr;
    QAction* m_quitAction;
    QWidget* m_trafficLightsTitleBar = nullptr;

    // --- screen re-fit ---
    // Held by handle rather than torn down with disconnect(sender, ...) so
    // re-pointing is exact and cannot double-connect.
    // QObject::disconnect(Connection) is null-safe and safe on a connection
    // whose sender was already destroyed.
    QMetaObject::Connection m_screenChangedConnection;
    // The handle the screenChanged connection was made against. Compared, never
    // dereferenced. Tracked explicitly rather than relying on
    // Connection::operator bool going false when its sender is destroyed --
    // Qt documents that only as "the connect() call succeeded", saying nothing
    // about sender lifetime, and a stale-but-truthy handle would silently stop
    // re-pointing the watch.
    QPointer<QWindow> m_watchedWindow;
    QMetaObject::Connection m_availableGeometryConnection;
    // QPointer, not raw: a Windows session lock / RDP disconnect adds and then
    // REMOVES a screen, and handleScreenRemoved() deletes the QScreen. Only ever
    // compared, never dereferenced.
    QPointer<QScreen> m_watchedScreen;
    QTimer* m_fitTimer = nullptr;
    // The size the window is entitled to when there is room -- the launch design
    // size, replaced by whatever the user resizes to. Without it the fit is
    // min(previous, available) on every event, which is monotone non-increasing:
    // the window would converge on the smallest work area seen all session and
    // never grow back.
    QSize m_desiredSize;
    // True only while our own resize is in flight, so resizeEvent can tell a
    // user resize (which redefines m_desiredSize) from ours (which must not).
    // NOT a recursion guard -- the "already the right size" early return is.
    bool m_applyingFit = false;
};

#endif // WINDOW_H 

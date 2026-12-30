#include "window.h"
#include <QApplication>
#include <QGuiApplication>
#include <QScreen>
#include <QDebug>
#include <QDialog>
#include <QDir>
#include <QSystemTrayIcon>
#include <QMenu>
#include <QMenuBar>
#include <QPainter>
#include <QAction>
#include <QKeySequence>
#include <QShortcut>
#include <QCloseEvent>
#include <QIcon>
#include <QPixmap>
#include <QStandardPaths>
#include <QTimer>
#include <QWindow>
#include <QPointer>
#include <QScopedValueRollback>
#include <utility>
#include "LogosBasecampPaths.h"
#include "MainUIBackend.h"
#include "ShellHostAdapter.h"
#include "dialogs/HidingDialog.h"
#include "dialogs/QuitFailedDialog.h"
#include "dialogs/SheetGate.h"
#include "dialogs/TrustedDialogsController.h"
#include "IShellHost.h"
#include "IShellView.h"
#include "win_dll_search.h"
#ifndef LOGOS_BASECAMP_SHELL_MODULE
#include <lcn/qt/ViewLog.h>
#endif
#include <QPluginLoader>
#ifdef Q_OS_MAC
    #include "trafficLightsTitleBar.h"
    #include "macWindowStyle.h"
#endif

Window::Window(ICoreRuntime* core,
               const LogosBasecamp::HostProfile& hostProfile,
               IntentsModuleHost* intentsHost,
               QWidget *parent,
               const lcn_trusted_qt_host_v1_t* hostTable,
               std::function<void()> quitHandler)
    : QMainWindow(parent)
    , m_core(core)
    , m_quitHandler(std::move(quitHandler))
    , m_hostTable(hostTable)
    , m_trayIcon(nullptr)
    , m_trayIconMenu(nullptr)
    , m_quitAction(nullptr)
{
    setObjectName(QStringLiteral("logosMainWindow"));
    m_sheets = new logos::dialogs::SheetGate(this, this);
    m_sheets->setIconProbe([this]() { return hasTrayIcon(); });
    m_sheets->setAwayProbe([this]() {
#ifdef Q_OS_MAC
        if (macAppIsHidden()) return true;
#endif
        return isMinimized();
    });
    connect(m_sheets, &logos::dialogs::SheetGate::appWaits, this, &Window::setIcon);
    connect(m_sheets, &logos::dialogs::SheetGate::tell, this, [this]() {
        if (m_trayIcon && m_trayIcon->supportsMessages())
            m_trayIcon->showMessage(tr("Logos Basecamp"), tr("An app waits for your answer. Click here to open the window."),
                                    QSystemTrayIcon::Information);
    });
    setupUi(hostProfile, intentsHost, hostTable);
    if (!hasTrayIcon())
        qWarning() << "System tray is not available on this system";
#ifdef Q_OS_MAC
    createMenuBar();
#endif
#ifdef Q_OS_LINUX
    // GNOME/KDE convention: Ctrl+Q quits. QKeySequence::Quit maps to Ctrl+Q
    // on X11/Wayland and is empty on Windows.
    auto* quitShortcut = new QShortcut(QKeySequence::Quit, this);
    quitShortcut->setObjectName(QStringLiteral("logosQuitShortcut"));
    connect(quitShortcut, &QShortcut::activated, this, &Window::quitApplication);
#endif
}

Window::~Window()
{
    // Ordered teardown, stated as a contract instead of left to Qt's reverse
    // child destruction:
    //   1. beginShutdown() unmounts every in-process UI plugin widget while the
    //      shell's widget tree is still intact — those widgets are docked in
    //      the shell, so the shell must outlive this step.
    //   2. destroyShell() detaches the observer before deleting the shell, so
    //      no late host callback reaches a destroyed observer.
    //   3. only then the backend: PackageCoordinator -> UIPluginManager ->
    //      CoreModuleManager, the order MainUIBackend.h documents.
    m_sheets->stop();
    if (m_trustedDialogs) {
        m_trustedDialogs->closeAll();
        delete m_trustedDialogs;
        m_trustedDialogs = nullptr;
    }

    if (m_backend) {
        m_backend->beginShutdown();
    }

    if (m_shellView) {
        // Out of the central-widget slot before handing it back, or QMainWindow
        // deletes it too.
        QWidget* shell = takeCentralWidget();
        m_shellView->destroyShell(shell);
        // NOT deleted: m_shellView is QPluginLoader's root instance, destroyed
        // by Qt in QLibraryStore::cleanup() at process exit — deleting it here
        // double-frees.
        m_shellView = nullptr;
    }

    delete m_hostAdapter;
    m_hostAdapter = nullptr;

    delete m_backend;
    m_backend = nullptr;

    if (m_trayIcon) {
        delete m_trayIcon;
    }
}

void Window::setupUi(const LogosBasecamp::HostProfile& hostProfile,
                     IntentsModuleHost* intentsHost,
                     const lcn_trusted_qt_host_v1_t* hostTable)
{
    // The UI shell is a Qt plugin — plugins/main_ui/main_ui.{so,dylib,dll} —
    // reached through IShellView / IShellHost. It gets a QWidget* out and eight
    // named operations in, holds no host privilege, and links no logos runtime;
    // nix/symbol-gate.nix enforces that rather than trusting it.
    //
    // Ownership stays HERE: the backend and its adapter belong to the Window and
    // the shell only borrows them. Deliberately not parented to `this`; ~Window
    // destroys them explicitly and in order.
    m_backend     = new MainUIBackend(m_core, hostProfile, intentsHost, nullptr);
    m_hostAdapter = new ShellHostAdapter(m_backend, nullptr);
    m_backend->setSheetGate(m_sheets);
    m_trustedDialogs = new logos::dialogs::TrustedDialogsController(m_backend, *m_sheets, this, hostTable, nullptr);

    QString pluginExtension;
    #if defined(Q_OS_WIN)
        pluginExtension = ".dll";
    #elif defined(Q_OS_MAC)
        pluginExtension = ".dylib";
    #else // Linux and other Unix-like systems
        pluginExtension = ".so";
    #endif

    // Embedded (pre-installed at build time) first, then the user-writable dir.
    const QString embeddedPath = LogosBasecampPaths::embeddedPluginsDirectory()
                               + "/main_ui/main_ui" + pluginExtension;
    const QString mainUiPluginPath =
        QFile::exists(embeddedPath)
            ? embeddedPath
            : LogosBasecampPaths::pluginsDirectory() + "/main_ui/main_ui" + pluginExtension;

    // main_ui lives in its own plugins/main_ui/ directory, so anything vendored
    // beside it is invisible to Windows' loader without this. No-op elsewhere;
    // the reference is intentionally held for the process lifetime.
    ModuleLib::preloadPluginWithOwnDirSearch(mainUiPluginPath);

    QPluginLoader loader(mainUiPluginPath);
    if (!loader.load()) {
        qFatal("Failed to load the main UI plugin from %s: %s",
               qUtf8Printable(mainUiPluginPath), qUtf8Printable(loader.errorString()));
    }
    QObject* mainUiInstance = loader.instance();
#ifndef LOGOS_BASECAMP_SHELL_MODULE
    // The shell's second file: a line whose category lives in main_ui is the shell's (lcn/qt/ViewLog.h).
    if (mainUiInstance) ::lcn::qt::sandbox::addEmbedderModule(mainUiInstance->metaObject());
#endif

    // A real cast, not QMetaObject::invokeMethod("createWidget"): the string
    // form is a silent-failure path — change an argument type and both sides
    // still compile, then miss at runtime.
    m_shellView = qobject_cast<IShellView*>(mainUiInstance);
    if (!m_shellView) {
        qFatal("main_ui at %s does not implement IShellView",
               qUtf8Printable(mainUiPluginPath));
    }

    // All that stands between a stale plugin build and a jump through a
    // mismatched vtable slot. Both sides take IShellHost_abi from the one copy
    // in app/interfaces/, so a difference means the plugin was built against a
    // different revision of that header.
    if (m_shellView->hostAbiVersion() != IShellHost_abi) {
        qFatal("main_ui was built against IShellHost ABI %d, host is %d",
               m_shellView->hostAbiVersion(), IShellHost_abi);
    }

    // Deliberately no "No main UI module found" fallback widget: an error-label
    // widget reads as a working app with an empty window. A missing or
    // mismatched shell is a broken install, and the qFatal paths above say
    // which.
    setCentralWidget(m_shellView->createShell(m_hostAdapter));

    // The launch width is sized for the Package Manager's full table (category
    // sidebar through the Action and Description columns) without horizontal
    // scrolling; below it those rightmost columns clip off-screen. Still
    // resizable down to MainContainer's 360x480 minimum.
    setWindowTitle("Logos Basecamp");
    {
        // ...but never larger than the screen offers: an oversized window opens
        // with its right and bottom edges off-screen and, on Windows, cannot be
        // dragged back, so whatever hangs off -- here the sidebar's
        // bottom-anchored system buttons -- is unreachable. Measured on a
        // 1271x839-logical RDP session: 1600x900 overflowed right by ~342 and
        // bottom by ~97 logical px.
        //
        // Clamp to availableGeometry EXACTLY, not to a fraction of it, so this
        // is a no-op on any display big enough for the design size; otherwise it
        // silently undoes the width above. Qt raises the result back to
        // MainContainer's 360x480 minimum on its own.
        //
        // Skipped under the offscreen platform: QOffscreenScreen hardcodes its
        // geometry to 800x600, so clamping to it would shrink every headless UI
        // doctest window and break qt-mcp's scene-position clicks.
        //
        // A screen that shrinks AFTER launch -- an RDP session with
        // /dynamic-resolution -- is handled by rebindScreenWatch() +
        // scheduleFitToScreen() from showEvent: here the window has not landed
        // on a screen yet and its frame margins are not knowable.
        setLaunchSize(1600, 900);
    }

    setAutoFillBackground(true);
    {
        QPalette p = palette();
        p.setColor(QPalette::Window, QColor("#171717"));
        setPalette(p);
    }

#ifdef Q_OS_MAC
    setWindowFlags(windowFlags() | Qt::FramelessWindowHint);
    setupMacOSDockReopen();
    // Create title bar after resize() so it gets full width from the start
    m_trafficLightsTitleBar = new TrafficLightsTitleBar(this);
    m_trafficLightsTitleBar->setGeometry(0, 0, width(), TrafficLightsTitleBar::kTitleBarHeight);
    m_trafficLightsTitleBar->show();
    m_trafficLightsTitleBar->raise();
#endif
}

void Window::changeEvent(QEvent* event)
{
    QMainWindow::changeEvent(event);
    // Leaving maximized/fullscreen/minimized restores a normal-state size that
    // may predate a screen change, so re-check. Scheduled rather than immediate:
    // the macOS branch below deliberately resizes to w-1,h-1 and back via
    // singleShot(0), and the settle delay lands after that has finished.
    if (event->type() == QEvent::WindowStateChange) {
        scheduleFitToScreen();
        QTimer::singleShot(0, m_sheets, &logos::dialogs::SheetGate::look);   // back from the taskbar or the Dock
    }
#ifdef Q_OS_MAC
    if (event->type() == QEvent::WindowStateChange) {
        const bool fullScreen = (windowState() & Qt::WindowFullScreen) != 0;
        if (m_trafficLightsTitleBar) {
            if (fullScreen)
                m_trafficLightsTitleBar->hide();
            else
                m_trafficLightsTitleBar->show();
        }
        applyMacWindowRoundedCorners(this, !fullScreen);
        // This is needed to fix squared corners after exiting fullscreen mode
        if (!fullScreen) {
            const int w = width();
            const int h = height();
            resize(w - 1, h - 1);
            QTimer::singleShot(0, this, [this, w, h]() {
                resize(w, h);
                applyMacWindowRoundedCorners(this, true);
            });
        }
    }
#endif
}

void Window::resizeEvent(QResizeEvent* event)
{
    QMainWindow::resizeEvent(event);
    // A resize the USER performed redefines what the window is entitled to when
    // room returns; one WE performed must not, or the fit becomes
    // min(previous, available) and converges on the smallest work area seen all
    // session. isVisible() keeps Qt's own pre-show sizing out. Maximized and
    // fullscreen sizes belong to the window manager, not to the user's intent:
    // recording one would grow the window to full screen on un-maximize.
    if (!m_applyingFit && isVisible()
        && !(windowState() & (Qt::WindowMaximized | Qt::WindowFullScreen)))
        m_desiredSize = size();
#ifdef Q_OS_MAC
    if (m_trafficLightsTitleBar && m_trafficLightsTitleBar->isVisible())
        m_trafficLightsTitleBar->setGeometry(0, 0, width(), TrafficLightsTitleBar::kTitleBarHeight);
#endif
}

void Window::setLaunchSize(int width, int height)
{
    QSize target(width > 0 ? width : m_desiredSize.width(),
                 height > 0 ? height : m_desiredSize.height());
    m_desiredSize = target;  // what to grow back to when room returns
    const QScreen* windowScreen = screen();
    if (windowScreen && QGuiApplication::platformName() != QLatin1String("offscreen"))
        target = target.boundedTo(windowScreen->availableGeometry().size());
    resize(target);
}

void Window::showEvent(QShowEvent* event)
{
    QMainWindow::showEvent(event);
    // Both idempotent, so no one-shot flag: that is what makes a tray restore
    // re-fit if -- and only if -- the screen shrank while the window was hidden,
    // since the fit is skipped while !isVisible(). A process-wide `static` would
    // gate every Window ever constructed on the first one.
    rebindScreenWatch();
    fitFrameToAvailableGeometry();
#ifdef Q_OS_MAC
    applyMacWindowRoundedCorners(this);
#endif
    m_sheets->windowShown();
}

void Window::scheduleFitToScreen()
{
    if (!m_fitTimer) {
        m_fitTimer = new QTimer(this);
        m_fitTimer->setSingleShot(true);
        // An RDP client with /dynamic-resolution resizes the desktop
        // continuously while its own window is dragged. Fitting each
        // intermediate would chase the drag; wait for it to settle. Long enough
        // to outlive a drag frame, short enough to be invisible.
        m_fitTimer->setInterval(150);
        connect(m_fitTimer, &QTimer::timeout, this, &Window::fitFrameToAvailableGeometry);
    }
    m_fitTimer->start();  // restart, collapsing a burst into one fit
}

void Window::rebindScreenWatch()
{
    QWindow* handle = windowHandle();
    if (!handle)
        return;  // not mapped yet; showEvent calls back

    if (handle != m_watchedWindow) {
        QObject::disconnect(m_screenChangedConnection);
        m_watchedWindow = handle;
        m_screenChangedConnection = connect(handle, &QWindow::screenChanged, this,
                                            [this](QScreen*) { rebindScreenWatch(); });
    }

    QScreen* current = handle->screen();
    if (current == m_watchedScreen)
        return;
    // Re-point exactly, by handle: disconnect(sender, ...) would also tear down
    // unrelated connections, and reconnecting without disconnecting would
    // double-fire.
    QObject::disconnect(m_availableGeometryConnection);
    m_watchedScreen = current;
    if (current) {
        m_availableGeometryConnection =
            connect(current, &QScreen::availableGeometryChanged, this,
                    [this](const QRect&) { scheduleFitToScreen(); });
    }
    // Deliberately NO fit here. screenChanged fires when the window MOVES to
    // another monitor -- which the user did on purpose -- and, on Windows, when
    // Qt migrates windows onto the 1024x768 lock screen on RDP disconnect.
    // Fitting then would shrink the window to lock-screen size with no way back.
}

void Window::fitFrameToAvailableGeometry()
{
    // QOffscreenScreen hardcodes its geometry, so honouring it would shrink
    // every headless UI-doctest window and break qt-mcp's scene-position clicks.
    if (QGuiApplication::platformName() == QLatin1String("offscreen"))
        return;
    // Basecamp hides to the tray on close, on EVERY platform (see closeEvent),
    // and hide() does not set Qt::WindowMinimized -- so the state check below
    // does not cover it. A hidden window has no meaningful frame geometry and
    // nothing to fit; showEvent re-runs this on restore.
    if (!isVisible())
        return;
    // Maximized and fullscreen sizes belong to the window manager, and a
    // minimized window's geometry is not its restored geometry.
    if (windowState() & (Qt::WindowMaximized | Qt::WindowFullScreen | Qt::WindowMinimized))
        return;
    const QWindow* handle = windowHandle();
    if (!handle)
        return;
    const QScreen* windowScreen = handle->screen();
    if (!windowScreen)
        return;

    // Compare SIZES, not rectangles, and never touch the position.
    // QRect::contains() is wrong here twice over: on Windows frameGeometry()
    // comes from GetWindowRect, which includes DWM's INVISIBLE resize border
    // (~13px per side at 192dpi), so a perfectly placed window never reports as
    // contained and this would run on every launch; on macOS Qt's frame title
    // bar sits above availableGeometry's origin, and acting on that moved the
    // window 66px down at launch. Measured both.
    const QSize avail = windowScreen->availableGeometry().size();

    // resize() sets the CLIENT size while availableGeometry() bounds the FRAME,
    // so the constructor's clamp is short by the decoration margins, knowable
    // only once the platform window exists. Measured on a 3456x1826 work area:
    // the clamped client filled it exactly and the frame still hung 72px below,
    // putting the sidebar's bottom-anchored system buttons under the taskbar.
    const QSize decoration = frameGeometry().size() - size();

    // Bounded by what the window is ENTITLED to, not by its current size: the
    // latter makes this min(previous, available) on every event, ratcheting down
    // to the smallest work area seen all session -- an auto-hiding taskbar, or
    // an RDP window dragged smaller and back, would shrink Basecamp for good.
    // m_desiredSize is the launch design size, replaced by any resize the USER
    // performs (see resizeEvent), so growing back never exceeds what was asked.
    const QSize want = m_desiredSize.isValid() ? m_desiredSize : size();
    const QSize target = (avail - decoration).boundedTo(want).expandedTo(minimumSize());

    // The whole idempotence of this function, and why no re-entrancy flag is
    // needed: our own resize re-enters with the same inputs and stops here.
    if (target == size())
        return;

    QScopedValueRollback<bool> applying(m_applyingFit, true);
    resize(target);
}

#ifdef Q_OS_MAC
void Window::setupMacOSDockReopen()
{
    connect(qApp, &QApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        // Qt puts a program in front that has just started: that is no click in the Dock.
        if (m_startedHidden.isValid() && m_startedHidden.elapsed() < 5000)
            return;
        if (state != Qt::ApplicationActive)
            return;
        if (!isWindowShown())
            restoreWindow();
        m_sheets->look();   // back from Cmd+H, which nothing else tells
    });
}

// Override Qt's default macOS "Quit" (which posts a close event and gets
// swallowed by hide-to-tray). QuitRole promotes this action into the native
// app menu so Cmd+Q actually terminates the process.
void Window::createMenuBar()
{
    // The shell's bar stays native although views get none (Qt::AA_DontUseNativeMenuBar,
    // lcn::qt::sandbox::refuseNativeMenus): this overrides the attribute, and only before the first menu is
    // added (after it, the native bar lacked that menu).
    menuBar()->setNativeMenuBar(true);
    QAction* quit = menuBar()->addMenu(tr("File"))->addAction(tr("Quit"));
    quit->setObjectName(QStringLiteral("logosQuitAction"));
    quit->setShortcut(QKeySequence::Quit);
    quit->setMenuRole(QAction::QuitRole);
    connect(quit, &QAction::triggered, this, &Window::quitApplication);

    // Frameless on macOS means no native title bar and no Window menu, so
    // nothing is bound to Cmd+M — route it to the traffic light's action.
    // Qt maps Ctrl to Command here (see Qt::AA_MacDontSwapCtrlAndMeta).
    QAction* minimize = menuBar()->addMenu(tr("Window"))->addAction(tr("Minimize"));
    minimize->setObjectName(QStringLiteral("logosMinimizeAction"));
    minimize->setShortcut(QKeySequence(QStringLiteral("Ctrl+M"))); // Cmd+M on macOS
    minimize->setMenuRole(QAction::NoRole);
    connect(minimize, &QAction::triggered, this, &QWidget::showMinimized);
}
#endif

bool Window::hasTrayIcon()
{
    if (!QSystemTrayIcon::isSystemTrayAvailable())
        return false;
    if (!m_trayIcon)
        createTrayIcon();
    return true;
}

void Window::createTrayIcon()
{
    m_trayIcon = new QSystemTrayIcon(this);
    m_trayIconMenu = new QMenu(this);

    m_appWaitsAction = m_trayIconMenu->addAction(tr("An app waits for your answer"));
    m_appWaitsAction->setObjectName(QStringLiteral("logosTrayAppWaitsAction"));
    connect(m_appWaitsAction, &QAction::triggered, this, &Window::restoreWindow);

    m_openAction = m_trayIconMenu->addAction(tr("Open Basecamp"));
    m_openAction->setObjectName(QStringLiteral("logosTrayOpenAction"));
    connect(m_openAction, &QAction::triggered, this, &Window::restoreWindow);

    m_trayIconMenu->addSeparator();

    m_quitAction = m_trayIconMenu->addAction(tr("Quit"));
    m_quitAction->setObjectName(QStringLiteral("logosTrayQuitAction"));
    connect(m_quitAction, &QAction::triggered, this, &Window::quitApplication);

    m_trayIcon->setContextMenu(m_trayIconMenu);

    connect(m_trayIcon, &QSystemTrayIcon::activated, this, &Window::iconActivated);
    connect(m_trayIcon, &QSystemTrayIcon::messageClicked, this, &Window::restoreWindow);

    setIcon(false);
    m_trayIcon->show();
}

// The words are the shell's, and name no app: they stand outside every trusted sheet.
void Window::setIcon(bool appWaits)
{
    if (!m_trayIcon) {
        return;
    }

    QIcon icon(":/icons/logos.png");
    if (icon.isNull()) {
        qWarning() << "Failed to load tray icon from resource";
        // Create a simple fallback icon
        icon = QIcon::fromTheme("application-x-executable");
        if (icon.isNull()) {
            // Last resort: create a minimal icon
            QPixmap pixmap(16, 16);
            pixmap.fill(Qt::blue);
            icon = QIcon(pixmap);
        }
    }
    if (appWaits) {
        // A dot in the lower corner, wide enough to be seen at the 16 pixels that a panel gives an icon.
        constexpr int kSide = 128, kDot = 60;
        QPixmap marked = icon.pixmap(QSize(kSide, kSide), 1.0);
        QPainter painter(&marked);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(0xE5, 0x3E, 0x3E));
        painter.drawEllipse(marked.width() - kDot, marked.height() - kDot, kDot, kDot);
        painter.end();
        icon = QIcon(marked);
    }
    m_trayIcon->setIcon(icon);
    m_trayIcon->setToolTip(appWaits ? tr("Logos Basecamp: an app waits for your answer") : QStringLiteral("Logos Basecamp"));
    m_appWaitsAction->setVisible(appWaits);
}

// The X, and never a Quit: the shell takes Qt's Quit for itself, and so does app/main.cpp.
void Window::closeEvent(QCloseEvent *event)
{
    event->ignore();
    // A sheet that has just been made may not hold the X back yet, and would then be left alone on the screen.
    if (m_sheets->isBusy())
        return;
#ifdef Q_OS_MAC
    // In full screen, close only exits full screen (Discord-style); do not hide
    if (windowState() & Qt::WindowFullScreen) {
        setWindowState(Qt::WindowNoState);
        return;
    }
    hideWindow();   // a program that stays in the Dock without a window is the custom there
#else
    // While Basecamp quits no sheet comes, and nobody needs to hear that it goes on.
    if (m_sheets->isStopped() || logos::dialogs::HidingDialog::wasShown(LogosBasecampPaths::baseDirectory())) hideWindow();
    else explainHiding();
#endif
}

// Basecamp goes on, also where there is no icon: another start of it brings the window back.
void Window::hideWindow()
{
    hide();
    m_sheets->windowHidden();
}

void Window::explainHiding()
{
    auto* sheet = new logos::dialogs::HidingDialog(hasTrayIcon(), this, m_hostTable);
    if (!sheet->isTrusted()) {
        delete sheet;
        hideWindow();
        return;
    }
    connect(sheet, &QDialog::finished, this, [this, sheet](int result) {
        sheet->deleteLater();
        if (m_sheets->isStopped()) return;   // Basecamp's end has closed it, and nobody has read it to the end
        logos::dialogs::HidingDialog::setShown(LogosBasecampPaths::baseDirectory());
        if (result == QDialog::Accepted) quitApplication();
        else hideWindow();
    });
    m_sheets->openBeforeHiding(sheet);
}

bool Window::isWindowShown() const
{
    // isVisible() alone is not enough: it stays true when minimized (#268), and
    // on Wayland only exposure reveals that. Exposure can also drop for an
    // occluded window, which then raises instead of hiding — the harmless miss.
    const QWindow* handle = windowHandle();
    if (!isVisible() || isMinimized() || (handle && !handle->isExposed()))
        return false;
#ifdef Q_OS_MAC
    return !macAppIsHidden();
#else
    return true;
#endif
}

void Window::restoreWindow()
{
    // macOS: order back in first, or show() re-applies WindowMinimized.
    if (!isVisible())
        show();
    // Clear only the minimized bit, so maximized/fullscreen survives.
    if (isMinimized())
        setWindowState(windowState() & ~Qt::WindowMinimized);

#ifdef Q_OS_MAC
    macDeminiaturize(this);
    macActivateApp();
#else
    // The state bit is advisory on X11 and a no-op on Wayland (no unminimize
    // request exists), so force a fresh map — that every display server honours.
    if (windowHandle() && !windowHandle()->isExposed()) {
        hide();
        show();
    }
#endif
    raise();
    activateWindow();
}

void Window::startHidden(bool told)
{
#ifdef Q_OS_MAC
    m_startedHidden.start();
#endif
    m_sheets->windowHidden(told);
}

void Window::iconActivated(QSystemTrayIcon::ActivationReason reason)
{
#ifdef Q_OS_MAC
    Q_UNUSED(reason);   // it says that the icon's menu opens, and the menu has it all
#else
    // Always back, never away: a double click arrives as a click and a double click, and to whoever clicks here a window behind others
    // is as good as hidden.
    if (reason != QSystemTrayIcon::Context && reason != QSystemTrayIcon::Unknown)
        restoreWindow();
#endif
}

void Window::quitBegins()
{
    disconnect(m_untilInFront);
    if (const QPointer<QDialog> sheet = std::exchange(m_quitFailed, {})) sheet->reject();
    m_sheets->stop();
}

namespace {
// Qt reads the attribute only when it makes the window, and this property at each show().
void showWithoutTheKeys(QWidget* window, bool without)
{
    window->setAttribute(Qt::WA_ShowWithoutActivating, without);
    if (QWindow* handle = window->windowHandle())
        handle->setProperty("_q_showWithoutActivating", without);
}
}

void Window::goOn()
{
    if (m_trayIcon)
        m_trayIcon->show();
    bool saysItNow = true;
    if (QGuiApplication::applicationState() == Qt::ApplicationActive) {
        restoreWindow();
    } else {
        // Many seconds after the Quit the person may be typing in another program, and Return or Esc would answer the sheet. So the window
        // comes back without the keys and asks to be looked at. No raise(): on macOS Qt puts the program in front with it.
        showWithoutTheKeys(this, true);
#if defined(Q_OS_WIN) || defined(Q_OS_MAC)
        if (isMinimized()) {
#ifdef Q_OS_WIN
            hide();   // to Qt it is a visible one, whose way out of the taskbar takes the keys (SW_SHOWNORMAL): hidden first, it comes by show()
#endif
            setWindowState(windowState() & ~Qt::WindowMinimized);
        }
#else
        // On X the window manager gives the keys to a window that leaves the taskbar, and Qt asks for them for every modal sheet; on Wayland it
        // hears of no taskbar. So a window that is there stays there, and the sheet comes with the person.
        saysItNow = false;
#endif
        show();
#ifdef Q_OS_MAC
        macDeminiaturize(this);   // as in restoreWindow(); alone it puts no program in front
#endif
        showWithoutTheKeys(this, false);
        QApplication::alert(this);
    }
    // After the window: the gate would say of one that is closed that an app waits there.
    m_sheets->goOn(saysItNow);
    m_sheets->windowShown();
    if (saysItNow) {
        sayThatTheQuitFailed();
        return;
    }
    m_untilInFront = connect(qApp, &QGuiApplication::applicationStateChanged, this, [this](Qt::ApplicationState state) {
        if (state != Qt::ApplicationActive) return;
        disconnect(m_untilInFront);
        m_sheets->goOn();
        sayThatTheQuitFailed();
    });
}

void Window::sayThatTheQuitFailed()
{
    auto* sheet = new logos::dialogs::QuitFailedDialog(this, m_hostTable);
    if (!sheet->isTrusted()) {
        delete sheet;   // the window is back, and the log says why
        return;
    }
    connect(sheet, &QDialog::finished, this, [this, sheet](int result) {
        sheet->deleteLater();
        m_quitFailed = nullptr;
        if (result == QDialog::Accepted) quitApplication();
    });
    m_quitFailed = sheet;
    m_sheets->openNext(sheet);
}

void Window::endForQuit()
{
    m_sheets->stop();
    if (m_trustedDialogs) m_trustedDialogs->closeAll();
    // The view host's dialogs and the box in a file dialog too, which no list of the shell's has: the window can stay for the two minutes
    // that a package change takes, and they would be alone on the screen.
    const QList<QDialog*> dialogs = findChildren<QDialog*>();
    for (const QPointer<QDialog>& dialog : QList<QPointer<QDialog>>(dialogs.cbegin(), dialogs.cend()))
        if (dialog && dialog->isVisible()) dialog->reject();
    if (m_trayIcon) m_trayIcon->hide();   // after a signal it is still there
    hide();
}

void Window::quitApplication()
{
    // Hide tray icon first
    if (m_trayIcon) {
        m_trayIcon->hide();
    }

    if (m_quitHandler) {
        m_quitHandler();
        return;
    }

    // Quit the application
    QApplication::quit();
} 

void Window::setLinkRaiseHandler(std::function<void()> raise)
{
    // Straight through to the backend's coordinator. Window keeps m_backend
    // private and main() has no route to it, so this one-line forward is the
    // seam rather than widening that ownership.
    if (m_backend)
        m_backend->setLinkRaiseHandler(std::move(raise));
}

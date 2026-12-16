#pragma once

#include "IViewSurfaceHost.h"

#ifdef Q_OS_LINUX

#include <QElapsedTimer>
#include <QPointer>
#include <QProcess>
#include <QSocketNotifier>
#include <QTimer>

#include <cstdint>
#include <memory>

class QLabel;
class QPushButton;
class QQuickWidget;
class QStackedWidget;

class QWaylandSeat;
class QWaylandSurface;
#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
class QWaylandClient;
class QWaylandQuickCompositor;
class QWaylandQuickOutput;
class QWaylandQuickShellSurfaceItem;
class QWaylandXdgShell;
class QWaylandXdgSurface;
class QWaylandXdgToplevel;
#endif

namespace logos::views {

class ShellFileFrames;
class ShellViewHost;

// Linux Out-of-Process UI View Surface (`Mode V1`, §1B.2):
//
// Embeds an in-process `QWaylandQuickCompositor` + `QWaylandXdgShell`
// (`QWaylandQuickShellSurfaceItem` / `WaylandQuickItem`) inside Basecamp,
// creates an anonymous `socketpair(AF_UNIX, SOCK_STREAM)` per view, and passes
// one end to `basecamp-qml-host` via `WAYLAND_SOCKET=<fd>` (zero filesystem
// Wayland socket!). Works on both Wayland and X11 Linux desktops AND headless
// `QT_QPA_PLATFORM=offscreen` CI (`wl_shm` software rendering when
// `QT_QUICK_BACKEND=software` / headless, or DMA-BUF GPU when enabled).
//
// Watchdog & Fault Isolation:
//   - Runs a 2-second heartbeat watchdog (`PING`/`PONG` on `--control-fd` +
//     Wayland `xdg_wm_base.ping`). If the child's QML enters `while(true){}`,
//     Basecamp's GUI thread remains 100% responsive, detects the hang within
//     ~2 s, emits `surfaceHung(appName)`, displays a recovery banner, and
//     supports clean `SIGKILL` + respawn (`killAndRecover()`).
//   - Handles unexpected `SIGKILL` / crashes of `basecamp-qml-host` cleanly
//     (`surfaceCrashed(appName, exitCode)` + recovery banner, zero shell crash).
class WaylandProcessQmlSurface final : public IViewSurfaceHost {
    Q_OBJECT
public:
    explicit WaylandProcessQmlSurface(QObject* parent = nullptr);
    ~WaylandProcessQmlSurface() override;

    // Returns true if QtWaylandCompositor support is compiled in AND the
    // `basecamp-qml-host` executable can be located. Whether the host can confine itself here is
    // core's probe, asked apart (ViewHostConfinement.h): a host that cannot confine is no host.
    static bool isAvailable(const QString& hostExecutableOverride = {});
    static QString resolveHostExecutable(const QString& overridePath = {});

    // [G967 on, G1065] Whether an app the operator did not state may open in a view host. Every
    // view host confines itself (core's entry, G1060) and the shell takes none that did not report
    // it; this answers true only once the gate, the probe inside the confined host
    // (wayland_isolation_test, view-host confinement plan §5.2), has passed for this Qt and core.
    static bool confinementAvailable();

    void setHostExecutableOverride(const QString& path) { m_hostExecutableOverride = path; }
    void setWatchdogIntervalMs(int ms) { m_watchdogIntervalMs = qMax(200, ms); }
    int watchdogIntervalMs() const { return m_watchdogIntervalMs; }
    void setAutoRecoverOnHang(bool enable) { m_autoRecoverOnHang = enable; }
    // The person's density (planning's ruling on the theme finding, 2026-12-10): "compact",
    // "comfortable", "touch", or "" for the platform's default. Sent to the view host as
    // `DENSITY:<name>` now and at every start; the host's design system takes only its own names, and
    // a view reads it as Theme.density. False, and nothing sent, for a name that is not one bare
    // lowercase word, so it can never carry another control line.
    bool setDensity(const QString& density);
    // The same for every surface, now and made later (the shell's IShellHost::setViewDensity).
    static void setPersonsDensity(const QString& density);

    qint64 childPid() const;
    bool isChildRunning() const;
    bool isHung() const { return m_hung; }
    bool isWaylandSurfaceMapped() const { return m_waylandSurfaceMapped; }
    int successfulHeartbeatCount() const { return m_successfulPongs; }
    // The Landlock ABI the running host reported with `CONFINED` (G1063); 0 until it has.
    int confinedAbi() const { return m_confinedAbi; }
#ifdef BASECAMP_VIEW_HOST_TESTING
    // The gate's control only (§5.2): takes `UNCONFINED-CONTROL` from the test's unconfined host in
    // place of `CONFINED`. Compiled into wayland_isolation_test alone, never into the shell.
    void acceptUnconfinedControlForTesting() { m_acceptUnconfinedControl = true; }
    // Tests only (wayland_isolation_test, subtest O): arguments put on the host's command line after
    // the shell's own, as they are and past the shell's checks, as a planted command line.
    void plantHostArgumentsForTesting(const QStringList& args) { m_plantedHostArguments = args; }
    // Tests only (wayland_isolation_test, subtest G): the compositor's seat and the view's surface, to
    // type into the view as a person's keyboard would.
    QWaylandSeat* seatForTesting() const;
    QWaylandSurface* viewSurfaceForTesting() const;
    // Tests only (subtest R): how many of the host's toplevels after its first the compositor closed
    // unshown; and the planted control, which shows each new one in place of the last, as before.
    int closedToplevelsForTesting() const { return m_closedToplevels; }
    void showEveryToplevelForTesting() { m_showEveryToplevel = true; }
#endif

#ifdef BASECAMP_VIEW_HOST_TESTING
    // Tests only (wayland_isolation_test, subtest N; Q3): one control line, written as the shell
    // writes its own. Compiled into that test alone, never into the shell.
    void sendControlLineForTesting(const QString& line) { sendControlLine(line); }
    // Tests only (subtest P): one line as if the view host had sent it.
    void receiveControlLineForTesting(const QString& line) { handleControlMessage(line); }
#endif

    // Programmatic fault-recovery controls (also wired to the overlay banners).
    void killChild();
    void recover();
    void killAndRecover();

    // ── IViewSurfaceHost ─────────────────────────────────────────────────
    QWidget* widget() const override;
    QQuickWidget* quickWidget() const override;
    LogosQmlBridge* bridge() const override { return nullptr; }
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession() const override { return nullptr; }
    QString appName() const override { return m_spec.appName; }
    QString backendModule() const override { return m_spec.backendModule; }
    bool isLoaded() const override { return m_loaded; }

    void load(const ViewSurfaceSpec& spec) override;
    bool reload() override;
    void unload() override;
    void stopView() override;

protected:
    bool eventFilter(QObject* watched, QEvent* event) override;

signals:
    void heartbeatPongReceived(quint64 seq);
    void waylandSurfaceMapped(const QString& appName);

private:
    bool ensureCompositor();
    void buildContainerWidget();
    bool spawnHostProcess();
    void sendControlLine(const QString& line);
    // The one writer for both (Q3): whole, or the view host is stopped and nothing more is written.
    void writeControl(const std::uint8_t* bytes, std::size_t size, const QString& what);
    // Writes `bytes` as they are (the `HOST_SECRET` frame): no Qt string, no copy.
    void sendControlBytes(const std::uint8_t* bytes, std::size_t size);
    void onControlReadable();
    void handleControlMessage(const QString& line);
    void sendPing();
    void onWatchdogTick();
    void onChildFinished(int exitCode, QProcess::ExitStatus exitStatus);
    void stopChildProcess(bool forceKill);
    void handlePickRequest(const QString& rest);
    // The view's Host for one view host process (QML surface design §3.1, §3.8): made at each spawn,
    // gone with the process, so a dialog or save of an old one answers nobody and its saves end.
    void startHost();
    void stopHost();
    void sendActive();
    void onChildOutput();
    // The first control line a host sends must be its `CONFINED <abi>` report (G1063): true when it
    // was, and the host is taken; otherwise the host is ended and the view does not open.
    bool takeConfinedReport(const QString& line);
    // Ends a host that did not report its confinement, and says why. Queued, so it is safe from any
    // handler, and it ends only the host it was meant for.
    void refuseUnconfinedHost(const QString& why);
    void closeControlSocket();
    void closeOutputSocket();
    void teardownAll();

    ViewSurfaceSpec m_spec;
    QString m_hostExecutableOverride;
    QString m_density;
    bool m_densitySet = false;
    int m_watchdogIntervalMs = 2000;
    bool m_autoRecoverOnHang = false;

    QPointer<QStackedWidget> m_container;
    QPointer<QQuickWidget> m_hostQuickWidget;
    QPointer<QLabel> m_hungLabel;
    QPointer<QLabel> m_crashedLabel;

#ifdef LOGOS_HAS_WAYLAND_COMPOSITOR
    QPointer<QWaylandQuickCompositor> m_compositor;
    QPointer<QWaylandXdgShell> m_xdgShell;
    QPointer<QWaylandQuickOutput> m_output;
    QPointer<QWaylandQuickShellSurfaceItem> m_shellItem;
    QPointer<QWaylandClient> m_waylandClient;
    QPointer<QWaylandXdgToplevel> m_xdgToplevel;
#endif
    // The host's first toplevel came in this run: the only one the compositor shows (Fable's
    // covering-windows note §4). Until the next start.
    bool m_toplevelTaken = false;
    bool m_toplevelClosedSaid = false;  // the log says the first close once per run
    int m_closedToplevels = 0;
    bool m_showEveryToplevel = false;  // tests only: the planted control

    int m_controlFd = -1;
    std::unique_ptr<QSocketNotifier> m_controlNotifier;
    QByteArray m_controlReadBuf;
    // The host's stdout and stderr: one connected socket pair the shell reads into its log, since
    // the host keeps only connected local stream sockets (G1062).
    int m_outputFd = -1;
    std::unique_ptr<QSocketNotifier> m_outputNotifier;
    bool m_confined = false;
    int m_confinedAbi = 0;
    bool m_refusing = false;  // a refusal of this host is queued: one reason, said once
    QTimer m_confinedTimer;
    bool m_acceptUnconfinedControl = false;
#ifdef BASECAMP_VIEW_HOST_TESTING
    QStringList m_plantedHostArguments;
#endif

    std::unique_ptr<QProcess> m_childProcess;
    QTimer m_watchdogTimer;
    QElapsedTimer m_pingSentTimer;
    quint64 m_pingSeq = 0;
    quint64 m_pingNonce = 0;  // the current ping's random word; its pong must carry it
    bool m_awaitingPong = false;
    int m_successfulPongs = 0;
    uint m_lastWaylandPingSerial = 0;

    bool m_loaded = false;
    // backendCrashed once per view host: its old bridge reports the backend and then its alias.
    bool m_backendGoneReported = false;
    bool m_hung = false;
    quint64 m_spawnGeneration = 0;
    QByteArray m_childOutputBuf;
    qint64 m_childOutputLogged = 0;
    bool m_waylandSurfaceMapped = false;
    bool m_stoppingIntentionally = false;
    // A write to the control descriptor failed: part of a frame may be in the socket, so nothing may
    // follow it (Q3). Until the next start.
    bool m_controlBroken = false;
    int m_writeWaitLeftMs = 0;  // W1: what is left of the host's run's wait for room; set at each start
    std::unique_ptr<ShellViewHost> m_host;
    std::unique_ptr<ShellFileFrames> m_frames;
};

}  // namespace logos::views

#endif  // Q_OS_LINUX

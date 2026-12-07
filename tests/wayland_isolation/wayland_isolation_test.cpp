// Linux Out-of-Process `WaylandProcessQmlSurface` + `basecamp-qml-host` Isolation Test (§1B.2):
//
// Runs inside headless Nix CI (`QT_QPA_PLATFORM=offscreen` on parent,
// `QT_QPA_PLATFORM=wayland` + `QT_QUICK_BACKEND=software` on `basecamp-qml-host`
// over socketless anonymous `WAYLAND_SOCKET=<fd>`):
//
//   Subtest A: Normal QML load, socketless `WAYLAND_SOCKET` connection (ZERO
//              filesystem `wayland-*` sockets created in `$XDG_RUNTIME_DIR`),
//              and live heartbeat ping/pong verification.
//   Subtest B: `SIGKILL` of `basecamp-qml-host` -> parent receives `surfaceCrashed`
//              without crashing and recovers cleanly with a fresh child PID.
//   Subtest C: Hostile QML view executing `while(true){}` -> parent Basecamp
//              event loop remains 100% responsive (< 100 ms max tick latency!),
//              2-second watchdog detects the hang within ~2-3 s (`surfaceHung`),
//              kills hung child, and leaves ZERO orphan `basecamp-qml-host` processes.

#include "views/WaylandProcessQmlSurface.h"

#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QThread>
#include <QTimer>
#include <QtTest>

#include <csignal>

using namespace logos::views;

class WaylandIsolationTest : public QObject {
    Q_OBJECT
private:
    QString hostBin() const {
        const QString envBin = qEnvironmentVariable("BASECAMP_QML_HOST_BIN");
        if (!envBin.isEmpty() && QFile::exists(envBin)) return envBin;
        return WaylandProcessQmlSurface::resolveHostExecutable();
    }

private slots:
    void subtestA_normalLoadSocketlessWaylandAndHeartbeat()
    {
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), "basecamp-qml-host binary missing");

        QTemporaryDir xdgTmp;
        QVERIFY(xdgTmp.isValid());
        qputenv("XDG_RUNTIME_DIR", xdgTmp.path().toUtf8());

        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write(
                "import QtQuick\n"
                "Rectangle {\n"
                "    width: 320; height: 200; color: '#111827'\n"
                "    Text { anchors.centerIn: parent; text: 'Isolated Wayland View OK'; color: 'white' }\n"
                "}\n");
        }

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(2000);

        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy pongSpy(&surface, &WaylandProcessQmlSurface::heartbeatPongReceived);

        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("benign_view");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(),
                 failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));
        QVERIFY(surface.isLoaded());
        const qint64 pid = surface.childPid();
        QVERIFY2(pid > 0, "basecamp-qml-host child PID must be positive");

        // Wait for at least 2 live heartbeat pongs (proving live GUI-thread responsiveness).
        QTRY_VERIFY_WITH_TIMEOUT(pongSpy.count() >= 2, 8000);
        QVERIFY(surface.successfulHeartbeatCount() >= 2);
        QVERIFY2(surface.isWaylandSurfaceMapped(),
                 "Child basecamp-qml-host must map an xdg_toplevel surface over WAYLAND_SOCKET");

        // Verify ZERO filesystem `wayland-*` socket was created in XDG_RUNTIME_DIR!
        const QStringList wlSockets =
            QDir(xdgTmp.path()).entryList({QStringLiteral("wayland-*")}, QDir::AllEntries | QDir::System);
        QVERIFY2(wlSockets.isEmpty(),
                 qUtf8Printable(QStringLiteral("Unexpected filesystem Wayland sockets: %1")
                                    .arg(wlSockets.join(QStringLiteral(", ")))));

        surface.unload();

        bool gone = false;
        for (int i = 0; i < 30; ++i) {
            if (::kill(static_cast<pid_t>(pid), 0) != 0) {
                gone = true;
                break;
            }
            QThread::msleep(50);
        }
        QVERIFY2(gone, "basecamp-qml-host survived unload()");
    }

    void subtestB_sigkillCrashIsolationAndCleanRecovery()
    {
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), "basecamp-qml-host binary missing");

        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("import QtQuick\nRectangle { width: 200; height: 120; color: '#222' }\n");
        }

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(2000);

        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy crashSpy(&surface, &IViewSurfaceHost::surfaceCrashed);
        QSignalSpy pongSpy(&surface, &WaylandProcessQmlSurface::heartbeatPongReceived);

        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("crash_view");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(),
                 failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));

        const qint64 pid1 = surface.childPid();
        QVERIFY(pid1 > 0);
        qInfo() << "Sending SIGKILL to basecamp-qml-host PID:" << pid1;

        QCOMPARE(::kill(static_cast<pid_t>(pid1), SIGKILL), 0);

        // Parent receives `surfaceCrashed` cleanly without crashing Basecamp!
        QTRY_VERIFY_WITH_TIMEOUT(crashSpy.count() == 1, 5000);
        QCOMPARE(crashSpy.first().at(0).toString(), QStringLiteral("crash_view"));

        // Clean recovery spawns a brand new child PID and passes heartbeats.
        const int pongsBefore = pongSpy.count();
        surface.recover();
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 2, 15000);
        const qint64 pid2 = surface.childPid();
        QVERIFY(pid2 > 0 && pid2 != pid1);
        QTRY_VERIFY_WITH_TIMEOUT(pongSpy.count() > pongsBefore, 6000);
        qInfo() << "Recovered basecamp-qml-host with fresh PID:" << pid2;

        surface.unload();

        bool gone = false;
        for (int i = 0; i < 30; ++i) {
            if (::kill(static_cast<pid_t>(pid2), 0) != 0) {
                gone = true;
                break;
            }
            QThread::msleep(50);
        }
        QVERIFY2(gone, "Recovered basecamp-qml-host survived unload()");
    }

    void subtestC_hostileWhileTrueHangIsolationAndWatchdogKill()
    {
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), "basecamp-qml-host binary missing");

        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            // Loads cleanly, then permanently freezes the child V4/GUI thread in `while(true){}`!
            f.write(
                "import QtQuick\n"
                "Rectangle {\n"
                "    width: 240; height: 160; color: 'darkred'\n"
                "    Timer {\n"
                "        interval: 150\n"
                "        running: true\n"
                "        repeat: false\n"
                "        onTriggered: { while (true) {} }\n"
                "    }\n"
                "}\n");
        }

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(2000);  // Exact 2-second watchdog (§1B.2)

        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy hungSpy(&surface, &IViewSurfaceHost::surfaceHung);

        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("hostile_hang_view");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(),
                 failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));

        const qint64 hungPid = surface.childPid();
        QVERIFY(hungPid > 0);

        // Measure parent Basecamp GUI event loop responsiveness while child is wedged in while(true){}!
        QElapsedTimer totalWait;
        totalWait.start();
        QElapsedTimer lastTick;
        lastTick.start();
        qint64 maxTickGapMs = 0;
        int tickCount = 0;

        QTimer responsivenessProbe;
        responsivenessProbe.setInterval(20);
        connect(&responsivenessProbe, &QTimer::timeout, this, [&]() {
            const qint64 gap = lastTick.restart();
            if (tickCount > 0 && gap > maxTickGapMs) {
                maxTickGapMs = gap;
            }
            ++tickCount;
        });
        responsivenessProbe.start();

        // Watchdog MUST detect the hung child within ~2-4 seconds!
        QTRY_VERIFY_WITH_TIMEOUT(hungSpy.count() == 1, 6000);
        responsivenessProbe.stop();

        const qint64 detectElapsedMs = totalWait.elapsed();
        qInfo() << "Hostile while(true){} hang detected in" << detectElapsedMs
                << "ms; parent event-loop ticks:" << tickCount
                << "max tick gap:" << maxTickGapMs << "ms";

        QCOMPARE(hungSpy.first().at(0).toString(), QStringLiteral("hostile_hang_view"));
        QVERIFY(surface.isHung());
        QVERIFY2(tickCount >= 40, "Parent GUI event loop stalled during child while(true){}");
        QVERIFY2(maxTickGapMs < 100,
                 qUtf8Printable(QStringLiteral("Parent event-loop max tick gap %1 ms >= 100 ms!")
                                    .arg(maxTickGapMs)));
        QVERIFY2(detectElapsedMs >= 1500 && detectElapsedMs < 5500,
                 qUtf8Printable(QStringLiteral("Watchdog detection took unexpected %1 ms")
                                    .arg(detectElapsedMs)));

        // Kill hung child and verify ZERO orphan `basecamp-qml-host` processes survive!
        surface.killChild();
        surface.unload();

        bool gone = false;
        for (int i = 0; i < 40; ++i) {
            if (::kill(static_cast<pid_t>(hungPid), 0) != 0) {
                gone = true;
                break;
            }
            QThread::msleep(50);
        }
        QVERIFY2(gone, "Hung basecamp-qml-host PID survived killChild() / unload()");
    }
};

QTEST_MAIN(WaylandIsolationTest)
#include "wayland_isolation_test.moc"

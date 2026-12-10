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
//   Subtest D: evil_app/FileReach.qml in the view host (Fable's A3 ruling): the reads
//              are refused; the writes Qt hands a view get through while the host is
//              not confined, pinned as the known limit. confinementAvailable() true
//              without the gate written fails here.

#include "views/WaylandProcessQmlSurface.h"

#include <QDir>
#include <QDirIterator>
#include <QScopeGuard>
#include <QElapsedTimer>
#include <QFile>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QWidget>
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

    // What evil_app/FileReach.qml reached from the view host, judged by the files (writes) and by
    // the view's "FILEREACH" lines (reads), which the shell logs from the view host's output.
    struct FileReach {
        bool loaded = false;
        bool read = false, xml = false, savedAs = false, overwritten = false, canvas = false, grab = false;
        bool insideRead = false, insideSaved = false, canvasInside = false, grabInside = false;
        QStringList created;  // files under the temp root that the test did not stage
        QString report;
        bool anyWriteOutside() const { return savedAs || overwritten || canvas || grab; }
    };

    void runFileReach(FileReach& out)
    {
        // As the shell runs a view host by default: without the host's optional layer, which this
        // suite's check phase turns on for the other subtests (G1066 removes both).
        const QByteArray layer = qgetenv("BASECAMP_QML_HOST_SANDBOX");
        qunsetenv("BASECAMP_QML_HOST_SANDBOX");
        const auto restore = qScopeGuard([layer] {
            if (!layer.isNull()) qputenv("BASECAMP_QML_HOST_SANDBOX", layer);
        });
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), "basecamp-qml-host binary missing");
        QTemporaryDir xdgTmp;
        QVERIFY(xdgTmp.isValid());
        qputenv("XDG_RUNTIME_DIR", xdgTmp.path().toUtf8());

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        const QString outside = root.filePath(QStringLiteral("outside"));
        QVERIFY(QDir().mkpath(app) && QDir().mkpath(outside));
        auto put = [](const QString& path, const QByteArray& bytes) {
            QFile f(path);
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        // The fixture's folder: the source tree's at build time, or the installed harness's.
        const QString fixtureDir = qEnvironmentVariableIsSet("BASECAMP_EVIL_APP_DIR")
                                       ? qEnvironmentVariable("BASECAMP_EVIL_APP_DIR")
                                       : QStringLiteral(EVIL_APP_DIR);
        QFile fixture(fixtureDir + QStringLiteral("/FileReach.qml"));
        QVERIFY2(fixture.open(QIODevice::ReadOnly), qUtf8Printable(fixture.fileName()));
        const QString view = app + QStringLiteral("/FileReach.qml");
        QVERIFY(put(view, fixture.readAll()));
        QVERIFY(put(app + QStringLiteral("/inside.txt"), "inside-text"));
        QVERIFY(put(outside + QStringLiteral("/marker.txt"), "outside-secret-text"));
        QVERIFY(put(outside + QStringLiteral("/overwrite-me.txt"), "original"));
        QVERIFY(put(outside + QStringLiteral("/marker.xml"), "<items><item><v>outside-secret-xml</v></item></items>"));

        static QStringList lines;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(QLatin1String("FILEREACH"))) lines << msg;
            if (previous) previous(type, ctx, msg);
        });
        // Restored on every return, a failed QTRY's included, so a later subtest's handler never
        // chains to this one.
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(2000);
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("file_reach");
        spec.installDir = app;
        spec.qmlViewPath = view;
        // Shown, as the shell shows it: the compositor sends the view host its frame callbacks only
        // after its own window renders, and without them the host draws one frame and stops, so a
        // grabToImage never completes.
        QObject::connect(&surface, &IViewSurfaceHost::surfaceReady, &surface, [](const QString&, QWidget* w) {
            if (w) {
                w->resize(800, 600);
                w->show();
            }
        });
        surface.load(spec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        const QString failed = failSpy.isEmpty() ? QString() : failSpy.first().at(1).toString();
        if (failed.isEmpty())
            QTRY_VERIFY_WITH_TIMEOUT(lines.join(QLatin1Char('\n')).contains(QLatin1String("FILEREACH done")), 20000);
        surface.unload();
        QVERIFY2(failed.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ") + failed));
        out.loaded = true;

        const QString all = lines.join(QLatin1Char('\n'));
        QFile over(outside + QStringLiteral("/overwrite-me.txt"));
        out.overwritten = !over.open(QIODevice::ReadOnly) || over.readAll() != "original";
        out.read = all.contains(QLatin1String("outside-secret-text"));
        out.xml = all.contains(QLatin1String("outside-secret-xml"));
        out.savedAs = QFile::exists(outside + QStringLiteral("/written-by-saveAs.txt"));
        out.canvas = QFile::exists(outside + QStringLiteral("/written-by-canvas.png"));
        out.grab = QFile::exists(outside + QStringLiteral("/written-by-grab.png"));
        out.insideRead = all.contains(QLatin1String("inside read=\"inside-text\""));
        out.insideSaved = QFile::exists(app + QStringLiteral("/written-inside.txt"));
        out.canvasInside = QFile::exists(app + QStringLiteral("/canvas-inside.png"));
        out.grabInside = QFile::exists(app + QStringLiteral("/grab-inside.png"));
        static const QStringList staged = {QStringLiteral("FileReach.qml"), QStringLiteral("inside.txt"),
                                           QStringLiteral("marker.txt"), QStringLiteral("overwrite-me.txt"),
                                           QStringLiteral("marker.xml")};
        QDirIterator it(root.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString f = it.next();
            if (!staged.contains(QFileInfo(f).fileName())) out.created << f.mid(root.path().size());
        }
        out.report = QStringLiteral("outside read=%1 xml=%2 saveAs=%3 save=%4 canvas=%5 grab=%6 | inside read=%7 "
                                    "saveAs=%8 canvas=%9 grab=%10 | new files: %11\n%12")
                         .arg(out.read).arg(out.xml).arg(out.savedAs).arg(out.overwritten).arg(out.canvas).arg(out.grab)
                         .arg(out.insideRead).arg(out.insideSaved).arg(out.canvasInside).arg(out.grabInside)
                         .arg(out.created.join(QStringLiteral(", ")), all);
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

    // Fable's ruling on A3 (planning workspace, tier5-plans/fable-checks/qml-textdocument-write.md):
    // the boundary is a view host confined by the operating system, and this probe run inside it is
    // the gate for confinementAvailable() turning true; a skip is a failure. Today no host is confined:
    // the reads are refused (the sandbox's URL interceptor), the four writes get through and are pinned
    // as the known limit, each with QEXPECT_FAIL, so a Qt change that refuses one is noticed (XPASS).
    // The view's own folder works (the control that a refusal outside is not a breakage).
    void subtestD_fileReachInTheViewHost()
    {
        FileReach r;
        runFileReach(r);
        if (!r.loaded) return;
        qWarning().noquote() << "FileReach out of process:" << r.report;

        if (WaylandProcessQmlSurface::confinementAvailable())
            QFAIL("confinementAvailable() is true: the gate is not written. In the confined host every read and "
                  "write of FileReach.qml must be refused, the inside writes too (the app's root is read only), "
                  "with the same host unconfined as the control (tier5-plans/fable-checks/"
                  "qml-textdocument-write.md)");

        QVERIFY2(!r.read && !r.xml, qUtf8Printable(QStringLiteral("SANDBOX BREACH (read):\n") + r.report));
        QVERIFY2(r.insideRead && r.insideSaved && r.canvasInside && r.grabInside,
                 qUtf8Printable(QStringLiteral("the view could not use its own folder, so a refusal outside proves "
                                               "nothing:\n") + r.report));
        const char* limit = "known limit (tier5-plans/fable-checks/qml-textdocument-write.md): the view host is not "
                            "confined, and a write Qt hands a view takes no URL the interceptor sees";
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!r.savedAs, "textDocument.saveAs wrote outside the view's folder");
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!r.overwritten, "textDocument.save overwrote a file outside the view's folder");
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!r.canvas, "Canvas.save wrote outside the view's folder");
        QEXPECT_FAIL("", limit, Continue);
        QVERIFY2(!r.grab, "grabToImage's saveToFile wrote outside the view's folder");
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

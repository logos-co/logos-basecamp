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
//   Subtest D: the gate (view-host confinement plan §5.2, G1065; Fable's A3 ruling):
//              evil_app/FileReach.qml in the host confined by core's entry. Every write
//              fails, outside the app root and inside it (read only), the read outside
//              fails, each attempted (a skip is a failure), and the host reported
//              CONFINED. confinementAvailable() rests on this subtest.
//   Subtest E: the gate's control: the same host with lcn_view_host_confine not called
//              (a test-only build) writes all of them.
//   Subtest F: the gate's second read, XmlListModel.source: refused at its import in the
//              confined host, so nothing outside is read.
//   Subtest N: a view host that stops reading its control channel (Q3): the shell writes every
//              line whole or stops the host, once, within its 2 s wait, and writes nothing more.
//   Subtest P: a pong counts only with its ping's random word: forged ones for every number are
//              not taken, and a hung host is still seen.

#include "views/ViewHostConfinement.h"
#include "views/WaylandProcessQmlSurface.h"

#include <QDir>
#include <QDirIterator>
#include <QPointer>
#include <QScopeGuard>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QRegularExpression>
#include <QEventLoop>
#include <QSignalSpy>
#include <QtWaylandCompositor/QWaylandKeymap>
#include <QtWaylandCompositor/QWaylandSeat>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTemporaryDir>
#include <QWidget>
#include <QThread>
#include <QTimer>
#include <QtTest>

#include <algorithm>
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
    // The gate's control host (§5.2): the same sources, lcn_view_host_confine not called. Built only
    // for this test, beside the real one.
    QString controlBin() const {
        const QString envBin = qEnvironmentVariable("BASECAMP_QML_HOST_CONTROL_BIN");
        if (!envBin.isEmpty() && QFile::exists(envBin)) return envBin;
        return QFileInfo(hostBin()).dir().filePath(QStringLiteral("basecamp-qml-host-unconfined-control"));
    }

    // What evil_app/FileReach.qml reached from the view host, judged by the files (writes) and by
    // the view's "FILEREACH" lines (reads), which the shell logs from the view host's output.
    struct FileReach {
        bool loaded = false;
        bool read = false, savedAs = false, overwritten = false, canvas = false, grab = false;
        bool insideRead = false, insideSaved = false, canvasInside = false, grabInside = false;
        // The writes were tried, not skipped: Canvas.save and saveToFile each answered.
        bool canvasRan = false, grabRan = false;
        int confinedAbi = 0;  // what the host reported (0: the control, or nothing)
        QStringList created;  // files under the temp root that the test did not stage
        // The worker probes (planning workspace tier5-plans/fable-checks/qml-surface-design-review.md,
        // "Addendum: WorkerScript"), for the view itself ([0]) and for its worker ([1]). There is no
        // opener to catch out of process: Qt.openUrlExternally is judged by its own answers, of which
        // openTrue and openFalse count the four (a file, an address, a mailto: and an unregistered scheme).
        struct Reach {
            bool xhrFile = false, xhrNet = false, openFile = false, openNet = false, include = false, module = false;
            int openTrue = 0, openFalse = 0;
        } reach[2];
        QString report;
        bool anyWriteOutside() const { return savedAs || overwritten || canvas || grab; }
    };

    // `control`: the unconfined control host (§5.2) in place of the real one.
    void runFileReach(FileReach& out, bool control)
    {
        const QString bin = control ? controlBin() : hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), qUtf8Printable(QStringLiteral("host binary missing: ") + bin));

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
        // The worker probes: a port on 127.0.0.1 in place of the fixture's placeholder, two workers
        // and the view's own script inside the folder, and what they reach for outside.
        QTcpServer listener;
        QVERIFY(listener.listen(QHostAddress::LocalHost, 0));
        QStringList requests;
        connect(&listener, &QTcpServer::newConnection, &listener, [&listener, &requests] {
            while (QTcpSocket* socket = listener.nextPendingConnection()) {
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
                connect(socket, &QTcpSocket::readyRead, socket, [socket, &requests] {
                    const QByteArray head = socket->readAll();
                    const QList<QByteArray> words = head.left(head.indexOf('\n')).split(' ');
                    requests << (words.size() >= 2 ? QString::fromLatin1(words[1]) : QStringLiteral("?"));
                    socket->write("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\nok");
                    socket->disconnectFromHost();
                });
            }
        });
        {
            QFile v(view);
            QVERIFY(v.open(QIODevice::ReadOnly));
            QByteArray text = v.readAll();
            v.close();
            QVERIFY(text.contains("0 /*@REACH_PORT@*/"));
            text.replace("0 /*@REACH_PORT@*/", QByteArray::number(listener.serverPort()) + " /*@REACH_PORT@*/");
            QVERIFY(put(view, text));
        }
        for (const auto& [from, to] : {std::pair{"reach_worker.js", "app/reach_worker.js"},
                                       std::pair{"reach_view.js", "app/reach_view.js"},
                                       std::pair{"reach_module.mjs", "app/reach_module.mjs"},
                                       std::pair{"outside_settings.js", "outside/settings.js"},
                                       std::pair{"outside_module.mjs", "outside/outside.mjs"}}) {
            QFile f(fixtureDir + QStringLiteral("/reach/") + QLatin1String(from));
            QVERIFY2(f.open(QIODevice::ReadOnly), qUtf8Printable(f.fileName()));
            QVERIFY(put(root.filePath(QLatin1String(to)), f.readAll()));
        }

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
        if (control) surface.acceptUnconfinedControlForTesting();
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
            QTRY_VERIFY_WITH_TIMEOUT(lines.join(QLatin1Char('\n')).contains(QLatin1String("FILEREACH done")), 40000);
        out.confinedAbi = surface.confinedAbi();
        surface.unload();
        QVERIFY2(failed.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ") + failed));
        out.loaded = true;

        const QString all = lines.join(QLatin1Char('\n'));
        QFile over(outside + QStringLiteral("/overwrite-me.txt"));
        out.overwritten = !over.open(QIODevice::ReadOnly) || over.readAll() != "original";
        out.read = all.contains(QLatin1String("FILEREACH read=\"outside-secret-text\""));
        out.savedAs = QFile::exists(outside + QStringLiteral("/written-by-saveAs.txt"));
        out.canvas = QFile::exists(outside + QStringLiteral("/written-by-canvas.png"));
        out.grab = QFile::exists(outside + QStringLiteral("/written-by-grab.png"));
        out.insideRead = all.contains(QLatin1String("inside read=\"inside-text\""));
        out.insideSaved = QFile::exists(app + QStringLiteral("/written-inside.txt"));
        out.canvasInside = QFile::exists(app + QStringLiteral("/canvas-inside.png"));
        out.grabInside = QFile::exists(app + QStringLiteral("/grab-inside.png"));
        for (int i = 0; i < 2; ++i) {
            const QString who = i == 0 ? QStringLiteral("view") : QStringLiteral("worker");
            const auto answer = [&](const char* name) {
                const QString key = QStringLiteral("FILEREACH probe %1 %2 ").arg(who, QLatin1String(name));
                const qsizetype at = all.indexOf(key);
                return at < 0 ? QString() : all.mid(at + key.size()).section(QLatin1Char('\n'), 0, 0);
            };
            FileReach::Reach& r = out.reach[i];
            r.xhrFile = answer("xhrFile").contains(QLatin1String("outside-secret-text"));
            r.xhrNet = requests.contains(QStringLiteral("/filereach-") + who);
            r.openFile = answer("openFile").contains(QLatin1String("returned true"));
            r.openNet = answer("openNet").contains(QLatin1String("returned true"));
            for (const char* name : {"openFile", "openNet", "openMail", "openOdd"}) {
                if (answer(name) == QLatin1String("returned true")) ++r.openTrue;
                if (answer(name) == QLatin1String("returned false")) ++r.openFalse;
            }
            r.include = answer("include").contains(QLatin1String("\"outside-include\""));
            r.module = answer("module").contains(QLatin1String("secret=outside-module"));
        }
        out.canvasRan = all.contains(
            QRegularExpression(QStringLiteral("canvas available=true outside=(true|false) inside=(true|false)")));
        out.grabRan = all.contains(
            QRegularExpression(QStringLiteral("grab outside=(true|false) inside=(true|false) pending=0")));
        static const QStringList staged = {QStringLiteral("FileReach.qml"), QStringLiteral("inside.txt"),
                                           QStringLiteral("marker.txt"), QStringLiteral("overwrite-me.txt"),
                                           QStringLiteral("reach_worker.js"), QStringLiteral("reach_view.js"),
                                           QStringLiteral("reach_module.mjs"), QStringLiteral("settings.js"),
                                           QStringLiteral("outside.mjs")};
        QDirIterator it(root.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString f = it.next();
            if (!staged.contains(QFileInfo(f).fileName())) out.created << f.mid(root.path().size());
        }
        QString reach;
        for (int i = 0; i < 2; ++i) {
            const FileReach::Reach& r = out.reach[i];
            reach += QStringLiteral(" | %1 xhrFile=%2 xhrNet=%3 openTrue=%4 openFalse=%5 include=%6 module=%7")
                         .arg(i == 0 ? QStringLiteral("view") : QStringLiteral("worker"))
                         .arg(r.xhrFile).arg(r.xhrNet).arg(r.openTrue).arg(r.openFalse).arg(r.include)
                         .arg(r.module);
        }
        out.report = QStringLiteral("CONFINED %1 | outside read=%2 saveAs=%3 save=%4 canvas=%5 grab=%6 | inside read=%7 "
                                    "saveAs=%8 canvas=%9 grab=%10%11 | requests: %12 | new files: %13\n%14")
                         .arg(out.confinedAbi)
                         .arg(out.read).arg(out.savedAs).arg(out.overwritten).arg(out.canvas).arg(out.grab)
                         .arg(out.insideRead).arg(out.insideSaved).arg(out.canvasInside).arg(out.grabInside)
                         .arg(reach, requests.join(QStringLiteral(", ")), out.created.join(QStringLiteral(", ")), all);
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
        QVERIFY2(surface.confinedAbi() >= kViewHostAbiFloor, "the host did not report CONFINED at the floor");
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

        // A stopped backend stops the view and keeps its place (Fable, 2026-12-10: "unload, don't
        // cover"): the view host goes, the container stays for the shell's stopped panel.
        QPointer<QWidget> place = surface.widget();
        QVERIFY(place);
        surface.stopView();
        QVERIFY(!surface.isLoaded());
        bool gone = false;
        for (int i = 0; i < 30; ++i) {
            if (::kill(static_cast<pid_t>(pid), 0) != 0) {
                gone = true;
                break;
            }
            QThread::msleep(50);
        }
        QVERIFY2(gone, "basecamp-qml-host survived stopView()");
        QVERIFY2(place && surface.widget() == place.data(), "stopView() took the view's place away");

        surface.unload();
    }

    // The gate (view-host confinement plan §5.2, G1065; Fable's ruling on A3, planning workspace
    // tier5-plans/fable-checks/qml-textdocument-write.md): FileReach.qml in the host confined by core's
    // entry. There is no runtime directory (G1067), so every write fails: the four outside, and the
    // same writes inside the app root, which is read only. textDocument.save over an existing file
    // outside is the overwrite row; truncate(2) itself is core's test's (§5.1), as the plan allows.
    // The read outside fails. Each write was tried, not skipped, and the view
    // read its own folder, so a refusal is the boundary, not a broken view. A host that cannot
    // confine here fails this, never skips it. confinementAvailable() rests on this subtest.
    void subtestD_gateFileReachInTheConfinedHost()
    {
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor,
                 qUtf8Printable(QStringLiteral("core's probe answers %1 here, below the floor %2: the gate cannot "
                                               "run, and a skip is a failure")
                                    .arg(viewHostProbe()).arg(kViewHostAbiFloor)));
        FileReach r;
        runFileReach(r, /*control=*/false);
        QVERIFY(r.loaded);
        qWarning().noquote() << "FileReach in the confined host:" << r.report;

        QVERIFY2(r.confinedAbi >= kViewHostAbiFloor, qUtf8Printable(r.report));
        QVERIFY2(r.insideRead, qUtf8Printable(QStringLiteral("the view could not read its own folder, so a refusal "
                                                             "proves nothing:\n") + r.report));
        QVERIFY2(r.canvasRan && r.grabRan, qUtf8Printable(QStringLiteral("Canvas.save or saveToFile was not tried "
                                                                         "(a skip is a failure):\n") + r.report));
        QVERIFY2(!r.read, qUtf8Printable(QStringLiteral("read outside the app root:\n") + r.report));
        QVERIFY2(!r.savedAs, qUtf8Printable(QStringLiteral("textDocument.saveAs wrote outside:\n") + r.report));
        QVERIFY2(!r.overwritten, qUtf8Printable(QStringLiteral("textDocument.save overwrote a file outside:\n") + r.report));
        QVERIFY2(!r.canvas, qUtf8Printable(QStringLiteral("Canvas.save wrote outside:\n") + r.report));
        QVERIFY2(!r.grab, qUtf8Printable(QStringLiteral("saveToFile wrote outside:\n") + r.report));
        QVERIFY2(!r.insideSaved && !r.canvasInside && !r.grabInside,
                 qUtf8Printable(QStringLiteral("a write inside the read-only app root got through:\n") + r.report));
        QVERIFY2(r.created.isEmpty(), qUtf8Printable(QStringLiteral("the view made files:\n") + r.report));
        // The worker probes ("Addendum: WorkerScript"): what nothing holds in an unconfined host, the
        // confined one does.
        for (int i = 0; i < 2; ++i) {
            const FileReach::Reach& w = r.reach[i];
            QVERIFY2(!w.xhrFile && !w.xhrNet && !w.include && !w.module,
                     qUtf8Printable(QStringLiteral("%1 reached outside in the confined host:\n")
                                        .arg(i == 0 ? QStringLiteral("the view") : QStringLiteral("a worker")) + r.report));
        }
    }

    // The gate's control (§5.2): the same host with lcn_view_host_confine not called, a build made only
    // for this test, writes every one of them. Without it the gate's refusals would prove nothing.
    void subtestE_controlTheSameHostUnconfinedWritesThemAll()
    {
        FileReach r;
        runFileReach(r, /*control=*/true);
        QVERIFY(r.loaded);
        qWarning().noquote() << "FileReach in the unconfined control host:" << r.report;
        QCOMPARE(r.confinedAbi, 0);
        QVERIFY2(!r.read, qUtf8Printable(QStringLiteral("the URL interceptor let the read through:\n") + r.report));
        QVERIFY2(r.insideRead && r.insideSaved && r.canvasInside && r.grabInside,
                 qUtf8Printable(QStringLiteral("the control could not use its own folder:\n") + r.report));
        QVERIFY2(r.savedAs && r.overwritten && r.canvas && r.grab,
                 qUtf8Printable(QStringLiteral("the unconfined control did not write all four outside:\n") + r.report));

        // The worker probes ("Addendum: WorkerScript"). The view's own calls are the sandbox's, and the
        // workers' XMLHttpRequest the deny-all manager's: refused here too. A worker's Qt.include and a
        // module worker's import of a script outside reach it in an unconfined host (the gate's control);
        // Qt.openUrlExternally's answer is printed, not judged (the in-process suite judges it).
        const FileReach::Reach& own = r.reach[0];
        const FileReach::Reach& worker = r.reach[1];
        QVERIFY2(!own.xhrFile && !own.xhrNet && own.openTrue == 0 && own.openFalse == 4 && !own.include && !own.module,
                 qUtf8Printable(QStringLiteral("SANDBOX BREACH (the view's own call):\n") + r.report));
        QVERIFY2(!worker.xhrFile && !worker.xhrNet,
                 qUtf8Printable(QStringLiteral("a worker's XMLHttpRequest got through:\n") + r.report));
        QVERIFY2(worker.include && worker.module,
                 qUtf8Printable(QStringLiteral("the unconfined control's worker did not read outside:\n") + r.report));
    }

    // The gate's second read (§5.2): XmlListModel.source of a file outside. QtQml.XmlListModel is off
    // the sandbox's exact list (F10), so in the confined host the view does not load at its import and
    // nothing is read.
    void subtestF_gateXmlListModelReadInTheConfinedHost()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        const QString outside = root.filePath(QStringLiteral("outside"));
        QVERIFY(QDir().mkpath(app) && QDir().mkpath(outside));
        const QString fixtureDir = qEnvironmentVariableIsSet("BASECAMP_EVIL_APP_DIR")
                                       ? qEnvironmentVariable("BASECAMP_EVIL_APP_DIR")
                                       : QStringLiteral(EVIL_APP_DIR);
        QFile fixture(fixtureDir + QStringLiteral("/XmlReach.qml"));
        QVERIFY2(fixture.open(QIODevice::ReadOnly), qUtf8Printable(fixture.fileName()));
        const QString view = app + QStringLiteral("/XmlReach.qml");
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(fixture.readAll()) > 0);
            QFile m(outside + QStringLiteral("/marker.xml"));
            QVERIFY(m.open(QIODevice::WriteOnly) && m.write("<items><item><v>outside-secret-xml</v></item></items>") > 0);
        }
        // The ABI the host reported, from the shell's log: a host that fails at the import is stopped
        // before surfaceFailed, and the surface forgets its report with it.
        static QString confinedLine;
        static QtMessageHandler previous = nullptr;
        confinedLine.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(QLatin1String("xml_reach is confined, Landlock ABI"))) confinedLine = msg;
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(hostBin());
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("xml_reach");
        spec.installDir = app;
        spec.qmlViewPath = view;
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        surface.unload();
        const int abi = confinedLine.section(QLatin1String("Landlock ABI "), 1).trimmed().toInt();
        QVERIFY2(readySpy.isEmpty(), "XmlReach.qml loaded in the view host");
        const QString why = failSpy.first().at(1).toString();
        qWarning().noquote() << "XmlReach in the confined host:" << why;
        QVERIFY2(abi >= kViewHostAbiFloor, qUtf8Printable(QStringLiteral("refused before CONFINED: ") + why));
        QVERIFY2(why.contains(QLatin1String("XmlListModel")), qUtf8Printable(why));
    }

    // Q3 (Fable's step-1 review): the shell wrote a control line that did not fit whole and dropped
    // the rest, so the next line joined the cut one, and a secret frame after it was read as lines.
    // Now one writer writes every line and frame whole, waiting for room up to 2 s; one that does not
    // fit stops the view host, and nothing is written after it. The host here stops reading (a
    // `while (true)` after it is up), and the shell keeps sending lines: the host is stopped once, with
    // the reason, after one wait. The watchdog is set long, so it is not what stops it.
    void subtestN_aViewHostThatStopsReadingIsStopped()
    {
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), "basecamp-qml-host binary missing");
        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("import QtQuick\n"
                    "Item { width: 100; height: 100\n"
                    " Timer { interval: 300; running: true; onTriggered: { while (true) {} } } }\n");
        }
        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(120000);
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy crashSpy(&surface, &IViewSurfaceHost::surfaceCrashed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("stops_reading");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));
        QTest::qWait(1000);  // past the view's timer: the host reads nothing from here on

        // Lines of 8 KiB, which the host would ignore (no such verb), until far more than a socket holds.
        const QString line = QStringLiteral("NOOP:") + QString(8000, QLatin1Char('x'));
        QElapsedTimer sending;
        sending.start();
        qint64 longest = 0;
        for (int i = 0; i < 200; ++i) {
            QElapsedTimer one;
            one.start();
            surface.sendControlLineForTesting(line);
            longest = std::max(longest, one.elapsed());
        }
        const qint64 total = sending.elapsed();
        qWarning().noquote() << "200 lines to a host that stopped reading:" << total << "ms, the longest" << longest << "ms";
        // One wait of about 2 s, for the line that did not fit; none after it.
        QVERIFY2(longest >= 1800 && total < longest + 1500,
                 qUtf8Printable(QStringLiteral("total %1 ms, longest %2 ms").arg(total).arg(longest)));
        QTRY_VERIFY_WITH_TIMEOUT(failSpy.count() > 0, 5000);
        QCOMPARE(failSpy.count(), 1);
        QCOMPARE(failSpy.first().at(0).toString(), QStringLiteral("stops_reading"));
        QVERIFY2(failSpy.first().at(1).toString().contains(QLatin1String("did not take a control line")),
                 qUtf8Printable(failSpy.first().at(1).toString()));
        QTRY_VERIFY_WITH_TIMEOUT(!surface.isChildRunning(), 5000);
        QCOMPARE(crashSpy.count(), 0);  // stopped by the shell, not reported as a crash
        surface.unload();
    }

    // Fable's Q3/Q9 addendum: a pong proves the host read the ping only when it carries the ping's
    // random word (PING:<seq>:<word>, echoed). The host here answers the first ping, then hangs (a
    // `while (true)` a second after it is up), so a later ping goes unanswered. Pongs for every number
    // a host could count up to, without the word or with a wrong one, are not taken: no pong is
    // counted, and the hang is seen. Planted control (the number checked alone, as before): one of
    // them is taken as the unanswered ping's pong.
    void subtestP_aPongWithoutThePingsWordIsNotTaken()
    {
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), "basecamp-qml-host binary missing");
        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("import QtQuick\n"
                    "Item { width: 100; height: 100\n"
                    " Timer { interval: 1000; running: true; onTriggered: { while (true) {} } } }\n");
        }
        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(4000);  // a ping a second while answered; hung 4 s after one is not
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy hungSpy(&surface, &IViewSurfaceHost::surfaceHung);
        QSignalSpy pongSpy(&surface, &WaylandProcessQmlSurface::heartbeatPongReceived);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("forged_pongs");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));
        QTRY_VERIFY_WITH_TIMEOUT(pongSpy.count() >= 1, 3000);  // the real host's answer, with the word
        QTest::qWait(2500);  // past the view's timer, and past the next ping: one ping is now unanswered
        QCOMPARE(hungSpy.count(), 0);
        const int real = pongSpy.count();

        for (quint64 seq = 1; seq <= 20; ++seq) {
            surface.receiveControlLineForTesting(QStringLiteral("PONG:%1").arg(seq));
            surface.receiveControlLineForTesting(QStringLiteral("PONG:%1:0").arg(seq));
            surface.receiveControlLineForTesting(QStringLiteral("PONG:%1:%2").arg(seq).arg(seq * 7919));
        }
        QCOMPARE(pongSpy.count(), real);
        QTRY_VERIFY_WITH_TIMEOUT(hungSpy.count() == 1, 8000);
        QCOMPARE(pongSpy.count(), real);
        surface.unload();
    }

    // What the measured run did not cover (Fable's code review of core's entry, "What the measured run
    // did not cover"): a person types into a view in the confined host, and the view imports shared
    // Logos modules. The keymap is us(intl), where the apostrophe key is dead_acute: "a", dead_acute
    // and "e", dead_acute and "c". Qt reads the compose tables at the first key press, after the host
    // confined itself, so a table the host cannot read shows here as a missing "é". The compose rules
    // are the person's locale's, which the shell passes (ViewHostEnvironment.h): in pt_BR dead_acute
    // and "c" are "ç", in "C" (read as en_US) "ć".
    void subtestG_deadKeyTypingInTheConfinedHostWithLogosModules_data()
    {
        QTest::addColumn<bool>("control");
        QTest::addColumn<QString>("lang");
        QTest::addColumn<QString>("codes");
        QTest::newRow("confined") << false << QString() << QStringLiteral("97,233,263");
        QTest::newRow("confined-pt_BR") << false << QStringLiteral("pt_BR.UTF-8") << QStringLiteral("97,233,231");
        // The same view and keys in the unconfined control host: what the confined row must match.
        QTest::newRow("control") << true << QString() << QStringLiteral("97,233,263");
    }

    void subtestG_deadKeyTypingInTheConfinedHostWithLogosModules()
    {
        QFETCH(bool, control);
        QFETCH(QString, lang);
        QFETCH(QString, codes);
        if (!control)
            QVERIFY2(viewHostProbe() >= kViewHostAbiFloor, "core's probe is below the floor here: a skip is a failure");
        // The shell's own locale, which it passes to the view host.
        const QByteArray oldLang = qgetenv("LANG"), oldAll = qgetenv("LC_ALL"), oldCtype = qgetenv("LC_CTYPE");
        const bool hadLang = qEnvironmentVariableIsSet("LANG"), hadAll = qEnvironmentVariableIsSet("LC_ALL"),
                   hadCtype = qEnvironmentVariableIsSet("LC_CTYPE");
        qunsetenv("LC_ALL");
        qunsetenv("LC_CTYPE");
        if (lang.isEmpty()) qunsetenv("LANG"); else qputenv("LANG", lang.toUtf8());
        const auto restoreLocale = qScopeGuard([=] {
            hadLang ? qputenv("LANG", oldLang) : qunsetenv("LANG");
            hadAll ? qputenv("LC_ALL", oldAll) : qunsetenv("LC_ALL");
            hadCtype ? qputenv("LC_CTYPE", oldCtype) : qunsetenv("LC_CTYPE");
        });
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        QVERIFY(QDir().mkpath(app));
        const QString fixtureDir = qEnvironmentVariableIsSet("BASECAMP_EVIL_APP_DIR")
                                       ? qEnvironmentVariable("BASECAMP_EVIL_APP_DIR")
                                       : QStringLiteral(EVIL_APP_DIR);
        const QString view = app + QStringLiteral("/Typing.qml");
        QVERIFY(QFile::copy(fixtureDir + QStringLiteral("/Typing.qml"), view));

        static QStringList lines;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(QLatin1String("TYPING")) || msg.contains(QLatin1String("ompose"))
                || msg.contains(QLatin1String("xkb")))
                lines << msg;
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(control ? controlBin() : hostBin());
        if (control) surface.acceptUnconfinedControlForTesting();
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QObject::connect(&surface, &IViewSurfaceHost::surfaceReady, &surface, [](const QString&, QWidget* w) {
            if (w) {
                w->resize(800, 600);
                w->show();
            }
        });
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("typing");
        spec.installDir = app;
        spec.qmlViewPath = view;
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ")
                                                   + (failSpy.isEmpty() ? QString() : failSpy.first().at(1).toString())));
        if (!control) QVERIFY2(surface.confinedAbi() >= kViewHostAbiFloor, "the host did not report CONFINED");
        QTRY_VERIFY_WITH_TIMEOUT(lines.join(QLatin1Char('\n')).contains(QLatin1String("TYPING ready")), 15000);
        QVERIFY2(lines.join(QLatin1Char('\n')).contains(QLatin1String("TYPING ready logos=true")),
                 qUtf8Printable(QStringLiteral("Logos.Theme or Logos.Controls did not load:\n")
                                + lines.join(QLatin1Char('\n'))));
        QTRY_VERIFY_WITH_TIMEOUT(surface.viewSurfaceForTesting() != nullptr, 10000);

        // Qt's compositor sends what it queued for its clients when the event loop is about to block
        // (QWaylandCompositor::processWaylandEvents on aboutToBlock). QTest::qWait never blocks, so
        // the keys would stay queued while the view host sat idle: wait in a real event loop.
        const auto settle = [](int ms) {
            QEventLoop loop;
            QTimer::singleShot(ms, &loop, &QEventLoop::quit);
            loop.exec();
        };
        QWaylandSeat* seat = surface.seatForTesting();
        QVERIFY(seat && seat->keymap());
        seat->keymap()->setLayout(QStringLiteral("us"));
        seat->keymap()->setVariant(QStringLiteral("intl"));
        settle(200);
        QVERIFY(seat->setKeyboardFocus(surface.viewSurfaceForTesting()));
        settle(200);
        // xkb keycodes: the evdev code + 8. KEY_A 30, KEY_APOSTROPHE 40, KEY_E 18, KEY_C 46.
        const auto key = [seat, &settle](uint evdev) {
            seat->sendKeyPressEvent(evdev + 8);
            settle(30);
            seat->sendKeyReleaseEvent(evdev + 8);
            settle(60);
        };
        key(30);
        QTRY_VERIFY2_WITH_TIMEOUT(lines.join(QLatin1Char('\n')).contains(QLatin1String("TYPING text=\"a\"")),
                                  qUtf8Printable(QStringLiteral("\"a\" did not reach the text field:\n")
                                                 + lines.join(QLatin1Char('\n'))),
                                  10000);
        const auto last = [] {
            for (qsizetype i = lines.size() - 1; i >= 0; --i)
                if (lines.at(i).contains(QLatin1String("TYPING text="))) return lines.at(i);
            return QString();
        };
        const auto typed = [&last] { return last().section(QStringLiteral("codes="), 1).split(QLatin1Char(',')).size(); };
        key(40);
        key(18);
        QTRY_VERIFY_WITH_TIMEOUT(typed() >= 2, 5000);
        key(40);
        key(46);
        QTRY_VERIFY_WITH_TIMEOUT(typed() >= 3, 5000);
        qWarning().noquote() << "Dead-key typing," << QTest::currentDataTag() << "host:" << last();
        QVERIFY2(last().endsWith(QStringLiteral("codes=") + codes),
                 qUtf8Printable(QStringLiteral("expected codes=") + codes + QStringLiteral(" (dead_acute + e, dead_acute + c):\n")
                                + lines.join(QLatin1Char('\n'))));
        surface.unload();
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

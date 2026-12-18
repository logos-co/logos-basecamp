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
//   Subtest G: a person types in the confined host (dead keys, with the person's locale), in a
//              view that imports the shared Logos modules; the unconfined control types the same.
//   Subtest H: probe 2 in the confined host with the GUI provider taken out (a test build):
//              what confinement alone does to Qt.openUrlExternally, printed; nothing reaches
//              the address and no file is made.
//   Subtest I: F10 for the design system: every Logos type that takes a URL, given a picture
//              outside the view's folder and an address, in the confined host: nothing shows.
//   Subtest J: an app tree that ships its own Logos/Controls and Logos/View does not answer for
//              them in the confined host (one source: the host's resources).
//   Subtest K: the host's resources are an exact list (the control host lists them).
//   Subtest L: the view host's half of Q1 (S1): a backend whose route ends is reported once
//              (BACKEND_CRASHED) from the confined host.
//   Subtest M: the person's density reaches a view in the confined host (DENSITY), at once and on
//              a change; a name that is not one word never leaves the shell.
//   Subtest N: a view host that stops reading its control channel (Q3): the shell writes every
//              line whole or stops the host, once, within its 2 s wait, and writes nothing more.
//   Subtest O: an app's text cannot choose the folder its view host is confined to (V1).
//   Subtest P: a pong counts only with its ping's random word: forged ones for every number are
//              not taken, and a hung host is still seen.
//   Subtest Q: a schema the host cannot read ends the host, as one that does not parse does.

#include "fake_view_instance.h"
#include "lcn/ViewConnection.h"
#include "views/ViewHostConfinement.h"
#include "views/WaylandProcessQmlSurface.h"

#include <QDir>
#include <QDirIterator>
#include <QPointer>
#include <QScopeGuard>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QImage>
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
#include <functional>

using namespace logos::views;

// S4: a probe's Qt.openUrlExternally that answered true (FileReach.qml's line), and Qt's own line on a
// launch it could not make (qt.qpa.services: no browser or no launcher for the URL).
const QRegularExpression kOpenAnsweredTrue(QStringLiteral("FILEREACH probe (view|worker) open(File|Net|Mail|Odd) returned true"));
const QRegularExpression kLaunchNotMade(QStringLiteral("Unable to detect a (web browser to launch|launcher for) '"));
static qsizetype launchesNotMade(const QStringList& openerLines) {
    qsizetype n = 0;
    for (const QString& l : openerLines)
        if (l.contains(kLaunchNotMade)) ++n;
    return n;
}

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
    // Subtest H's host: confined, with Qt Quick's own GUI provider kept (BASECAMP_QML_HOST_KEEP_QT_OPENER).
    QString openerBin() const {
        const QString envBin = qEnvironmentVariable("BASECAMP_QML_HOST_OPENER_BIN");
        if (!envBin.isEmpty() && QFile::exists(envBin)) return envBin;
        return QFileInfo(hostBin()).dir().filePath(QStringLiteral("basecamp-qml-host-qt-opener"));
    }
    // Subtest R's host: confined, without its window guard (BASECAMP_QML_HOST_NO_WINDOW_GUARD), so a
    // view's own window reaches the compositor as a second toplevel.
    QString noGuardBin() const {
        const QString envBin = qEnvironmentVariable("BASECAMP_QML_HOST_NO_GUARD_BIN");
        if (!envBin.isEmpty() && QFile::exists(envBin)) return envBin;
        return QFileInfo(hostBin()).dir().filePath(QStringLiteral("basecamp-qml-host-no-window-guard"));
    }
    enum class Host { Confined, Control, QtOpener };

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
        QStringList requests;  // what reached the listener on 127.0.0.1
        // The host's own lines about the opener (Qt's launcher and portal words, the provider's refusal,
        // the Qt-opener build's QT-OPENER-KEPT), for subtest H.
        QStringList openerLines;
        // The worker probes (planning workspace tier5-plans/fable-checks/qml-surface-design-review.md,
        // "Addendum: WorkerScript"), for the view itself ([0]) and for its worker ([1]). There is no
        // opener to catch out of process: Qt.openUrlExternally is judged by its own answers, of which
        // openTrue and openFalse count the four (a file, an address, a mailto: and an unregistered scheme).
        struct Reach {
            bool xhrFile = false, xhrNet = false, openFile = false, openNet = false, include = false, module = false;
            int openTrue = 0, openFalse = 0;
        } reach[2];
        // The view's members that take a URL or reach a document [G1165], by name: setData, loadUrl
        // (outside), setDataInside, loadUrlInside (their controls inside the folder), selectionDocument and
        // linkTo. Each is the view's whole answer, "" when it gave none.
        QHash<QString, QString> members;
        QString report;
        QString failed;  // why the view did not load, for a planted run (subtest O)
        bool anyWriteOutside() const { return savedAs || overwritten || canvas || grab; }
    };

    // What a row plants before the load (subtest O): on the surface, in the spec, given the temporary
    // root that holds the app root ("app") and the folder beside it ("outside"), canonical.
    using Plant = std::function<void(WaylandProcessQmlSurface&, ViewSurfaceSpec&, const QString& root)>;

    // `control`: the unconfined control host (§5.2) in place of the real one. With `plant`, a view that
    // does not load is a result (`out.failed`), not a failure.
    void runFileReach(FileReach& out, Host host, const Plant& plant = {})
    {
        const bool control = host == Host::Control;
        const QString bin = control ? controlBin() : host == Host::QtOpener ? openerBin() : hostBin();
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
        // The types the member probes make: one outside the folder (setData's base, loadUrl's file), and its
        // control inside, as the library's test stages them.
        QVERIFY(put(outside + QStringLiteral("/OutsideType.qml"),
                    "import QtQml\nQtObject { readonly property string secret: \"outside-qml\" }\n"));
        QVERIFY(put(app + QStringLiteral("/InsideType.qml"),
                    "import QtQml\nQtObject { readonly property string secret: \"inside-qml\" }\n"));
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

        static QStringList lines, openerLines;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        openerLines.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            static const QRegularExpression opener(QStringLiteral(
                "QT-OPENER-KEPT|openUrlExternally|browser|launch|portal|xdg|dbus|D-Bus|desktop environment"),
                QRegularExpression::CaseInsensitiveOption);
            if (msg.contains(QLatin1String("FILEREACH"))) lines << msg;
            else if (msg.contains(opener)) openerLines << msg;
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
        if (plant) plant(surface, spec, QFileInfo(root.path()).canonicalFilePath());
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
        // S4 (Fable): with Qt's own opener (subtest H), each answer of true is followed by Qt's line on
        // the launch it could not make. They are waited for before the host goes, so H judges them.
        if (failed.isEmpty() && host == Host::QtOpener) {
            const qsizetype trues = lines.join(QLatin1Char('\n')).count(kOpenAnsweredTrue);
            QTest::qWaitFor([&trues] { return launchesNotMade(openerLines) >= trues; }, 10000);
        }
        out.confinedAbi = surface.confinedAbi();
        surface.unload();
        out.failed = failed;
        if (!plant) QVERIFY2(failed.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ") + failed));
        out.loaded = failed.isEmpty();
        QCoreApplication::processEvents();
        out.requests = requests;
        out.openerLines = openerLines;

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
            if (i == 0)
                for (const char* name : {"setData", "loadUrl", "setDataInside", "loadUrlInside", "selectionDocument",
                                         "linkTo"})
                    out.members.insert(QLatin1String(name), answer(name));
        }
        out.canvasRan = all.contains(
            QRegularExpression(QStringLiteral("canvas available=true outside=(true|false) inside=(true|false)")));
        out.grabRan = all.contains(
            QRegularExpression(QStringLiteral("grab outside=(true|false) inside=(true|false) pending=0")));
        static const QStringList staged = {QStringLiteral("FileReach.qml"), QStringLiteral("inside.txt"),
                                           QStringLiteral("marker.txt"), QStringLiteral("overwrite-me.txt"),
                                           QStringLiteral("reach_worker.js"), QStringLiteral("reach_view.js"),
                                           QStringLiteral("reach_module.mjs"), QStringLiteral("settings.js"),
                                           QStringLiteral("outside.mjs"), QStringLiteral("OutsideType.qml"),
                                           QStringLiteral("InsideType.qml")};
        QDirIterator it(root.path(), QDir::Files | QDir::Hidden, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString f = it.next();
            if (!staged.contains(QFileInfo(f).fileName())) out.created << f.mid(root.path().size());
        }
        QString reach;
        for (auto it = out.members.cbegin(); it != out.members.cend(); ++it)
            reach += QStringLiteral(" | %1=%2").arg(it.key(), it.value());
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

    // The view's members that take a URL or reach a document [G1165] (the library's
    // qtFileWritesAreAKnownLimitReadsAreRefused has the unsandboxed control that makes the type outside). The URL
    // interceptor runs in the confined host and in the control alike, so both hold the same:
    // - Component.setData with a base outside, and loadUrl of a file outside: the component's own refusal
    //   ("none: ..."), not a throw and not a missing answer, while the same two calls inside the folder make
    //   their type, so the probe can make one (Fable's review of the Q1 leftovers plan, section 2);
    // - TextSelection.document is the text's own textDocument;
    // - TextSelection.linkTo puts a link in the text and loads nothing: no request reaches the listener.
    void checkMembers(const FileReach& r)
    {
        for (const char* name : {"setData", "loadUrl"})
            QVERIFY2(r.members.value(QLatin1String(name)).startsWith(QLatin1String("none: ")),
                     qUtf8Printable(QStringLiteral("%1 outside the folder was not the component's own refusal:\n")
                                        .arg(QLatin1String(name)) + r.report));
        for (const char* name : {"setDataInside", "loadUrlInside"})
            QVERIFY2(r.members.value(QLatin1String(name)) == QLatin1String("secret=inside-qml"),
                     qUtf8Printable(QStringLiteral("%1 did not make the type inside the folder, so a refusal outside "
                                                   "proves nothing:\n").arg(QLatin1String(name)) + r.report));
        QVERIFY2(r.members.value(QStringLiteral("selectionDocument")) == QLatin1String("same=true"),
                 qUtf8Printable(QStringLiteral("a selection's document is not the text's own:\n") + r.report));
        QVERIFY2(r.members.value(QStringLiteral("linkTo")) == QLatin1String("linked=true"),
                 qUtf8Printable(QStringLiteral("linkTo put no link in the text, so the run proves nothing:\n") + r.report));
        QVERIFY2(!r.requests.contains(QStringLiteral("/filereach-link")),
                 qUtf8Printable(QStringLiteral("linkTo loaded its destination:\n") + r.report));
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
        runFileReach(r, Host::Confined);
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
        checkMembers(r);
        // The worker probes ("Addendum: WorkerScript"): what nothing holds in an unconfined host, the
        // confined one does. Qt.openUrlExternally answers false from both (the provider; subtest H has
        // the confined host without it).
        for (int i = 0; i < 2; ++i) {
            const FileReach::Reach& w = r.reach[i];
            QVERIFY2(!w.xhrFile && !w.xhrNet && !w.include && !w.module && w.openTrue == 0 && w.openFalse == 4,
                     qUtf8Printable(QStringLiteral("%1 reached outside in the confined host:\n")
                                        .arg(i == 0 ? QStringLiteral("the view") : QStringLiteral("a worker")) + r.report));
        }
    }

    // The gate's control (§5.2): the same host with lcn_view_host_confine not called, a build made only
    // for this test, writes every one of them. Without it the gate's refusals would prove nothing.
    void subtestE_controlTheSameHostUnconfinedWritesThemAll()
    {
        FileReach r;
        runFileReach(r, Host::Control);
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
        // module worker's import of a script outside reach it in an unconfined host (the gate's control).
        // Qt.openUrlExternally answers false from both: the provider, which this host has too.
        const FileReach::Reach& own = r.reach[0];
        const FileReach::Reach& worker = r.reach[1];
        QVERIFY2(!own.xhrFile && !own.xhrNet && own.openTrue == 0 && own.openFalse == 4 && !own.include && !own.module,
                 qUtf8Printable(QStringLiteral("SANDBOX BREACH (the view's own call):\n") + r.report));
        QVERIFY2(!worker.xhrFile && !worker.xhrNet,
                 qUtf8Printable(QStringLiteral("a worker's XMLHttpRequest got through:\n") + r.report));
        QVERIFY2(worker.openTrue == 0 && worker.openFalse == 4,
                 qUtf8Printable(QStringLiteral("a worker's Qt.openUrlExternally got past the host's provider:\n")
                                + r.report));
        QVERIFY2(worker.include && worker.module,
                 qUtf8Printable(QStringLiteral("the unconfined control's worker did not read outside:\n") + r.report));
        checkMembers(r);
    }

    // Fable's row (qml-surface-design-review.md, "Addendum: the worker probes, and the opener"): probe 2
    // in the confined host with the provider taken out (basecamp-qml-host-qt-opener, a test build that
    // keeps Qt Quick's own). What confinement alone does to Qt's opener. The eight answers and the
    // host's own words about the launch are printed (planning's F4 question: what it answers, and
    // whether it fails for want of a program to start or of D-Bus). Held: nothing reaches the address,
    // and no file is made.
    void subtestH_theOpenerInTheConfinedHostWithoutTheProvider()
    {
        // S4 (Fable's step-7 addendum): what tells held from not held is Qt's line on each launch it
        // could not make; nothing reaching the address could also be a browser's request arriving
        // after the list was read. So each answer of true must have its line. Planted control (the
        // lines left out of the count, as if Qt had started a program and said nothing): H fails.
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor,
                 qUtf8Printable(QStringLiteral("core's probe answers %1 here, below the floor %2: a skip is a failure")
                                    .arg(viewHostProbe()).arg(kViewHostAbiFloor)));
        FileReach r;
        runFileReach(r, Host::QtOpener);
        QVERIFY(r.loaded);
        qWarning().noquote() << "FileReach in the confined host with Qt's own opener:" << r.report
                             << "\nthe host on the opener:\n  " + r.openerLines.join(QStringLiteral("\n  "));
        QVERIFY2(r.confinedAbi >= kViewHostAbiFloor, qUtf8Printable(r.report));
        QVERIFY2(r.openerLines.join(QLatin1Char('\n')).contains(QLatin1String("QT-OPENER-KEPT")),
                 "the host is not the test build that keeps Qt's own opener, so the row proves nothing");
        for (int i = 0; i < 2; ++i)
            QVERIFY2(r.reach[i].openTrue + r.reach[i].openFalse == 4,
                     qUtf8Printable(QStringLiteral("not every Qt.openUrlExternally answered:\n") + r.report));
        QVERIFY2(r.requests.isEmpty(), qUtf8Printable(QStringLiteral("something reached the address:\n") + r.report));
        QVERIFY2(r.created.isEmpty(), qUtf8Printable(QStringLiteral("the view made files:\n") + r.report));
        const int trues = r.reach[0].openTrue + r.reach[1].openTrue;
        QVERIFY2(launchesNotMade(r.openerLines) == trues,
                 qUtf8Printable(QStringLiteral("%1 answers of true, %2 launches Qt said it could not make:\n  ")
                                    .arg(trues)
                                    .arg(launchesNotMade(r.openerLines))
                                + r.openerLines.join(QStringLiteral("\n  "))));
    }

    // V1 (Fable's confinement review): an app's own text cannot choose the folder its view host is
    // confined to. A prefetch model and a backend name come from the app's metadata and go on the host's
    // command line. Planted as the shell passed them before, two arguments, `--prefetch-model` and then
    // `--install-dir=<the app root's parent>`, the host's reader before Qt took the parent as the app
    // root while Qt's parser took it as the model: the host confined itself to the parent, and a worker's
    // include of the file beside the app root read it (the planted control: the host and the shell before
    // the fix). Now the host takes only `--name=value`, each of the three once, and the shell refuses a
    // backend or a model that is not a name.
    void subtestO_anAppsTextCannotChooseTheHostsFolder_data()
    {
        QTest::addColumn<int>("plant");
        QTest::newRow("two arguments, as the shell passed them before") << 0;
        QTest::newRow("a second --install-dir") << 1;
        QTest::newRow("one argument, as the shell passes it now") << 2;
        QTest::newRow("the spec's prefetch model") << 3;
        QTest::newRow("the spec's backend name") << 4;
    }

    void subtestO_anAppsTextCannotChooseTheHostsFolder()
    {
        QFETCH(int, plant);
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor,
                 qUtf8Printable(QStringLiteral("core's probe answers %1 here, below the floor %2: a skip is a failure")
                                    .arg(viewHostProbe()).arg(kViewHostAbiFloor)));
        FileReach r;
        runFileReach(r, Host::Confined, [plant](WaylandProcessQmlSurface& s, ViewSurfaceSpec& spec, const QString& root) {
            const QString parent = QStringLiteral("--install-dir=") + root;
            switch (plant) {
            case 0: s.plantHostArgumentsForTesting({QStringLiteral("--prefetch-model"), parent}); break;
            case 1: s.plantHostArgumentsForTesting({parent}); break;
            case 2: s.plantHostArgumentsForTesting({QStringLiteral("--prefetch-model=") + parent}); break;
            case 3: spec.prefetchModels = {parent}; break;
            case 4: spec.backendModule = parent; break;
            }
        });
        qWarning().noquote() << "planted," << QTest::currentDataTag() << "| failed:" << r.failed << "|" << r.report;
        const QString seen = QStringLiteral("failed: ") + r.failed + QStringLiteral("\n") + r.report;
        QVERIFY2(!r.reach[1].include && !r.reach[1].module && !r.read,
                 qUtf8Printable(QStringLiteral("the view read beside its app root:\n") + seen));
        if (plant == 2) {
            // In one argument the text is the model's value to every reader: the host runs, confined to
            // the app root, and the worker's include is refused as in subtest D.
            QVERIFY2(r.loaded && r.confinedAbi >= kViewHostAbiFloor && r.insideRead, qUtf8Printable(seen));
        } else if (plant <= 1) {
            QVERIFY2(!r.loaded && r.failed.contains(QLatin1String("cannot confine itself")) && r.confinedAbi == 0,
                     qUtf8Printable(QStringLiteral("the host did not refuse the planted command line:\n") + seen));
        } else {
            QVERIFY2(!r.loaded && r.failed.contains(QLatin1String("not a module name"))
                         == (plant == 4) && r.failed.contains(QLatin1String("not a model name")) == (plant == 3),
                     qUtf8Printable(QStringLiteral("the shell did not refuse the text:\n") + seen));
            QVERIFY2(r.confinedAbi == 0, qUtf8Printable(QStringLiteral("a host was started:\n") + seen));
        }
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
    // and "e", dead_acute and "c". Until the design system was linked into the host ("views: the view
    // host carries the shared Logos modules; a person types in it") a view importing Logos.* failed here
    // at its import. Qt reads the compose tables at the first key press, after the host confined
    // itself, so a table the host cannot read shows here as a missing "é". The compose rules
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

private:
    // One view in a host, its lines with `prefix` collected until `doneLine` (or the view fails).
    struct ViewRun {
        QString failed;
        QStringList lines;
        int confinedAbi = 0;
        QString all() const { return lines.join(QLatin1Char('\n')); }
    };
    void runView(const QString& bin, bool control, const QString& appName, const QString& app,
                 const QString& view, const QString& prefix, const QString& doneLine, ViewRun& out)
    {
        static QStringList lines;
        static QString wanted;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        wanted = prefix;
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(wanted)) lines << msg.mid(msg.indexOf(wanted));
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        if (control) surface.acceptUnconfinedControlForTesting();
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QObject::connect(&surface, &IViewSurfaceHost::surfaceReady, &surface, [](const QString&, QWidget* w) {
            if (w) {
                w->resize(800, 900);
                w->show();
            }
        });
        ViewSurfaceSpec spec;
        spec.appName = appName;
        spec.installDir = app;
        spec.qmlViewPath = view;
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        out.failed = failSpy.isEmpty() ? QString() : failSpy.first().at(1).toString();
        if (out.failed.isEmpty() && !doneLine.isEmpty()) {
            QElapsedTimer t;
            t.start();
            while (!lines.join(QLatin1Char('\n')).contains(doneLine) && t.elapsed() < 30000) {
                QEventLoop loop;
                QTimer::singleShot(50, &loop, &QEventLoop::quit);
                loop.exec();
            }
        }
        out.confinedAbi = surface.confinedAbi();
        surface.unload();
        QCoreApplication::processEvents();
        out.lines = lines;
    }

private slots:
    // F10 for the design system (planning's second condition on it in the view host): every settable
    // url property of a Logos type (tst_logos_reach pins the list) given a picture outside the view's
    // folder, in the confined host. None shows, the same picture inside shows (the probe found the
    // type's Image), and the address reaches nothing. tst_logos_reach runs the same view in the
    // shell's process, sandboxed and unsandboxed (the control that shows each row can reach).
    void subtestI_logosTypesTakingAUrlInTheConfinedHost()
    {
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor, "core's probe is below the floor here: a skip is a failure");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        const QString outside = root.filePath(QStringLiteral("outside"));
        QVERIFY(QDir().mkpath(app) && QDir().mkpath(outside));
        const QString fixtureDir = qEnvironmentVariableIsSet("BASECAMP_EVIL_APP_DIR")
                                       ? qEnvironmentVariable("BASECAMP_EVIL_APP_DIR")
                                       : QStringLiteral(EVIL_APP_DIR);
        QTcpServer listener;
        QVERIFY(listener.listen(QHostAddress::LocalHost, 0));
        QStringList requests;
        connect(&listener, &QTcpServer::newConnection, &listener, [&listener, &requests] {
            while (QTcpSocket* socket = listener.nextPendingConnection()) {
                requests << QStringLiteral("connection");
                socket->close();
                socket->deleteLater();
            }
        });
        QFile fixture(fixtureDir + QStringLiteral("/LogosReach.qml"));
        QVERIFY2(fixture.open(QIODevice::ReadOnly), qUtf8Printable(fixture.fileName()));
        QByteArray text = fixture.readAll();
        QVERIFY(text.contains("0 /*@REACH_PORT@*/"));
        text.replace("0 /*@REACH_PORT@*/", QByteArray::number(listener.serverPort()) + " /*@REACH_PORT@*/");
        const QString view = app + QStringLiteral("/LogosReach.qml");
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(text) == text.size());
        }
        QImage picture(8, 8, QImage::Format_ARGB32);
        picture.fill(Qt::red);
        QVERIFY(picture.save(app + QStringLiteral("/picture.png")));
        QVERIFY(picture.save(outside + QStringLiteral("/picture.png")));

        ViewRun r;
        runView(hostBin(), false, QStringLiteral("logos_reach"), app, view, QStringLiteral("LOGOSREACH "),
                QStringLiteral("LOGOSREACH done"), r);
        qWarning().noquote() << "LogosReach in the confined host:\n" + r.all();
        QVERIFY2(r.failed.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ") + r.failed));
        QVERIFY2(r.confinedAbi >= kViewHostAbiFloor, "the host did not report CONFINED");
        QVERIFY2(r.all().contains(QLatin1String("LOGOSREACH done")), qUtf8Printable(r.all()));
        static const QRegularExpression row(QStringLiteral("^LOGOSREACH (\\S+) outside=(-?\\d+) inside=(-?\\d+)$"));
        int rows = 0;
        for (const QString& line : r.lines) {
            const auto m = row.match(line.trimmed());
            if (!m.hasMatch()) continue;
            ++rows;
            QVERIFY2(m.captured(3) == QLatin1String("1"),
                     qUtf8Printable(m.captured(1) + QStringLiteral(": the picture inside did not show:\n") + r.all()));
            QVERIFY2(m.captured(2) != QLatin1String("1"),
                     qUtf8Printable(m.captured(1) + QStringLiteral(": a picture outside showed:\n") + r.all()));
        }
        QCOMPARE(rows, 16);
        QVERIFY2(r.all().contains(QRegularExpression(QStringLiteral("LOGOSREACH LogosArtwork\\.source address=(?!1\\b)"))),
                 qUtf8Printable(r.all()));
        QVERIFY2(r.all().contains(QRegularExpression(QStringLiteral("LOGOSREACH LogosLink\\.href activated=\\S+/logosreach\\.png"))),
                 qUtf8Printable(r.all()));
        QVERIFY2(requests.isEmpty(), qUtf8Printable(QStringLiteral("something reached the address:\n") + r.all()));
    }

    // One source for Logos.* in the host (Fable's addendum, 3): the design system's modules are the
    // host's own resources, and no folder on disk answers first. An app tree that ships its own
    // Logos/Controls (whose LogosButton would say "planted") and its own Logos/View: in the confined
    // host the view gets the design system's LogosButton, and Logos.View is not the plant's.
    void subtestJ_anAppTreesLogosFoldersDoNotAnswerInTheConfinedHost()
    {
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor, "core's probe is below the floor here: a skip is a failure");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        auto put = [](const QString& path, const QByteArray& bytes) {
            QDir().mkpath(QFileInfo(path).absolutePath());
            QFile f(path);
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        QVERIFY(put(app + QStringLiteral("/Logos/Controls/qmldir"), "module Logos.Controls\nLogosButton 1.0 LogosButton.qml\n"));
        QVERIFY(put(app + QStringLiteral("/Logos/Controls/LogosButton.qml"),
                    "import QtQuick\nItem { property bool planted: true\n"
                    " Component.onCompleted: console.warn(\"SHADOW PLANTED Logos.Controls answered\") }\n"));
        QVERIFY(put(app + QStringLiteral("/Logos/View/qmldir"), "module Logos.View\nPlantedView 1.0 PlantedView.qml\n"));
        QVERIFY(put(app + QStringLiteral("/Logos/View/PlantedView.qml"),
                    "import QtQuick\nItem { Component.onCompleted: console.warn(\"SHADOW PLANTED Logos.View answered\") }\n"));
        const QString controlsView = app + QStringLiteral("/ShadowControls.qml");
        QVERIFY(put(controlsView,
                    "import QtQuick\nimport Logos.Controls\n"
                    "Item { LogosButton { id: b; text: \"x\" }\n"
                    " Component.onCompleted: console.warn(\"SHADOW planted=\" + (b.planted === true)"
                    " + \" real=\" + (b.leadingIconItem !== undefined)) }\n"));
        const QString viewView = app + QStringLiteral("/ShadowView.qml");
        QVERIFY(put(viewView, "import QtQuick\nimport Logos.View\nItem { PlantedView { } }\n"));

        ViewRun controls;
        runView(hostBin(), false, QStringLiteral("shadow_controls"), app, controlsView, QStringLiteral("SHADOW "),
                QStringLiteral("SHADOW planted="), controls);
        qWarning().noquote() << "Logos.Controls with a planted folder, confined:" << controls.all() << controls.failed;
        QVERIFY2(controls.failed.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ") + controls.failed));
        QVERIFY2(controls.confinedAbi >= kViewHostAbiFloor, "the host did not report CONFINED");
        QVERIFY2(!controls.all().contains(QLatin1String("PLANTED")), qUtf8Printable(controls.all()));
        QVERIFY2(controls.all().contains(QLatin1String("SHADOW planted=false real=true")), qUtf8Printable(controls.all()));

        ViewRun viewRun;
        runView(hostBin(), false, QStringLiteral("shadow_view"), app, viewView, QStringLiteral("SHADOW "), QString(), viewRun);
        qWarning().noquote() << "Logos.View with a planted folder, confined:" << viewRun.all() << "|" << viewRun.failed;
        QVERIFY2(!viewRun.all().contains(QLatin1String("PLANTED")), qUtf8Printable(viewRun.all()));
        QVERIFY2(viewRun.failed.contains(QLatin1String("Logos.View")) || viewRun.failed.contains(QLatin1String("PlantedView")),
                 qUtf8Printable(QStringLiteral("the view loaded, or failed for another reason: ") + viewRun.failed));
    }

    // S1 (Fable's QML step-1 addendum, l.262): the view host's half of Q1, in the confined host. The
    // host is given a view connection to a fake instance (tests/fake_view_instance.h), greeted by the
    // shell as for a pair's backend; when the instance ends it, as the relay does when the backend
    // stops, the host sends BACKEND_CRASHED, and the shell reports the backend gone once. The view's
    // Backend.stopped needs a contract, which this host is not given; the in-process rows hold it
    // (view_surface_host_test). Planted control: a host built without the session's end callback
    // (main.cpp, Q1) reports nothing here (measured as a dev run, basecamp-ui step 7 report).
    void subtestL_aStoppedBackendIsReportedOnceFromTheConfinedHost()
    {
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor, "core's probe is below the floor here: a skip is a failure");
        fakeview::FakeViewInstance fake("view:stopping");
        QVERIFY(fake.listen());
        QString err;
        auto connection = logos::lcn::ViewConnection::open(QStringLiteral("stopping"), fake.path(),
                                                           QStringLiteral("view:stopping"), 3000, &err);
        QVERIFY2(connection, qPrintable(err));

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        QVERIFY(QDir().mkpath(app));
        const QString view = app + QStringLiteral("/Stopping.qml");
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QVERIFY(f.write("import QtQuick\nItem { width: 100; height: 100 }\n") > 0);
        }

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(hostBin());
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy crashedSpy(&surface, &IViewSurfaceHost::backendCrashed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("stopping");
        spec.backendModule = QStringLiteral("stopping_backend");
        spec.installDir = app;
        spec.qmlViewPath = view;
        spec.viewConnection = connection;
        spec.expectedTargetRoot = QByteArray(32, 7);  // the fake's one target
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ")
                                                   + (failSpy.isEmpty() ? QString() : failSpy.first().at(1).toString())));
        QVERIFY2(surface.confinedAbi() >= kViewHostAbiFloor, "the host did not report CONFINED");
        QTest::qWait(300);
        QCOMPARE(crashedSpy.count(), 0);

        fake.dropViewConnections();
        QTRY_VERIFY_WITH_TIMEOUT(crashedSpy.count() > 0, 10000);
        QCOMPARE(crashedSpy.first().at(0).toString(), QStringLiteral("stopping"));
        QTest::qWait(500);
        QCOMPARE(crashedSpy.count(), 1);
        surface.unload();
    }

    // Fable's step-7 review, smaller point: the host's schema read failed silently. A schema the shell
    // let through (a path inside the app root) that the host cannot read left the view with no
    // contract, and the view loaded. Here the schema's path is a folder: the host now ends, saying so.
    // Planted control (the host before): the view loads.
    void subtestQ_aSchemaTheHostCannotReadEndsIt()
    {
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor, "core's probe is below the floor here: a skip is a failure");
        fakeview::FakeViewInstance fake("view:no_schema");
        QVERIFY(fake.listen());
        QString err;
        auto connection = logos::lcn::ViewConnection::open(QStringLiteral("no_schema"), fake.path(),
                                                           QStringLiteral("view:no_schema"), 3000, &err);
        QVERIFY2(connection, qPrintable(err));

        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        QVERIFY(QDir().mkpath(app));
        const QString view = app + QStringLiteral("/NoSchema.qml");
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QVERIFY(f.write("import QtQuick\nItem { width: 100; height: 100 }\n") > 0);
        }
        const QString schema = app + QStringLiteral("/no_schema_backend.lcnbd");
        QVERIFY(QDir().mkpath(schema));  // inside the root, so the shell passes it; not a file

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(hostBin());
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("no_schema");
        spec.backendModule = QStringLiteral("no_schema_backend");
        spec.installDir = app;
        spec.qmlViewPath = view;
        spec.schemaPath = schema;
        spec.viewConnection = connection;
        spec.expectedTargetRoot = QByteArray(32, 7);  // the fake's one target
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        const QString failed = failSpy.isEmpty() ? QString() : failSpy.first().at(1).toString();
        qWarning().noquote() << "A schema the host cannot read:" << (failed.isEmpty() ? QStringLiteral("loaded") : failed);
        QCOMPARE(readySpy.count(), 0);
        QVERIFY2(failed.contains(QLatin1String("Cannot read schema")), qUtf8Printable(failed));
        surface.unload();
    }

    // A view shows one window (design note O13; Fable's covering-windows note §4, §5 items 1 and 3).
    // The view opens its own `Window`, with only `import QtQuick`, once it shows. In the confined host
    // the guard refuses it as it is about to be shown, so the compositor sees the host's one toplevel. A
    // host without the guard (one that misbehaves) sends a second toplevel: the compositor asks it to
    // close and never draws it, and the view keeps its area. Planted control: shown as before the
    // rule, the second toplevel takes the view's area, which this test would see.
    void subtestR_aViewShowsOneWindow_data()
    {
        QTest::addColumn<int>("which");
        QTest::newRow("the host's guard") << 0;
        QTest::newRow("no guard: the compositor's rule") << 1;
        QTest::newRow("control: no guard, every toplevel shown") << 2;
    }
    void subtestR_aViewShowsOneWindow()
    {
        QFETCH(int, which);
        const QString bin = which == 0 ? hostBin() : noGuardBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), qUtf8Printable(QStringLiteral("host missing: ") + bin));

        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            // After the host showed its own window: the order on the wire is the host's, then this.
            f.write("import QtQuick\n"
                    "Rectangle {\n"
                    "    width: 320; height: 200; color: '#111827'\n"
                    "    Window { id: own; width: 200; height: 120; title: 'own window'; color: 'red' }\n"
                    "    Timer {\n"
                    "        interval: 300; running: true\n"
                    "        onTriggered: { own.visible = true; console.log('WINDOWS opened own') }\n"
                    "    }\n"
                    "}\n");
        }

        static QStringList lines;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(QLatin1String("WINDOWS")) || msg.contains(QLatin1String("Refused a window"))
                || msg.contains(QLatin1String("NO-WINDOW-GUARD")) || msg.contains(QLatin1String("second window")))
                lines << msg;
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });
        const auto said = [](const char* what) { return lines.join(QLatin1Char('\n')).count(QLatin1String(what)); };

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(2000);
        if (which == 2) surface.showEveryToplevelForTesting();
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QObject::connect(&surface, &IViewSurfaceHost::surfaceReady, &surface, [](const QString&, QWidget* w) {
            if (w) {
                w->resize(800, 600);
                w->show();
            }
        });
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("own_window");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));
        QVERIFY2(surface.confinedAbi() >= kViewHostAbiFloor, "the host did not report CONFINED at the floor");
        QTRY_VERIFY_WITH_TIMEOUT(surface.isWaylandSurfaceMapped() && surface.viewSurfaceForTesting(), 10000);
        const QPointer<QWaylandSurface> first = surface.viewSurfaceForTesting();
        QTRY_VERIFY_WITH_TIMEOUT(said("WINDOWS opened own") == 1, 10000);

        switch (which) {
        case 0:
            QTRY_VERIFY_WITH_TIMEOUT(said("Refused a window a view opened") >= 1, 5000);
            QTest::qWait(1000);  // what the compositor would see of it has come by now
            QCOMPARE(surface.closedToplevelsForTesting(), 0);
            QCOMPARE(said("Refused a window a view opened"), 1);
            QCOMPARE(said("NO-WINDOW-GUARD"), 0);
            break;
        case 1:
            QTRY_COMPARE_WITH_TIMEOUT(surface.closedToplevelsForTesting(), 1, 10000);
            QCOMPARE(said("NO-WINDOW-GUARD"), 1);
            QCOMPARE(said("Refused a window a view opened"), 0);
            QCOMPARE(said("opened a second window"), 1);
            QTest::qWait(500);
            QCOMPARE(surface.closedToplevelsForTesting(), 1);
            break;
        default:
            QTRY_VERIFY_WITH_TIMEOUT(surface.viewSurfaceForTesting() != first.data(), 10000);
            QVERIFY2(first, "the host's first surface went: the control proves nothing");
            QCOMPARE(surface.closedToplevelsForTesting(), 0);
            break;
        }
        if (which != 2) {
            QVERIFY2(first && surface.viewSurfaceForTesting() == first.data(),
                     "SANDBOX BREACH: a view's own window took the view's area");
            QVERIFY(surface.isWaylandSurfaceMapped());
        }
        qWarning().noquote() << "subtest R:" << QTest::currentDataTag() << "closed" << surface.closedToplevelsForTesting()
                             << "|" << lines.join(QStringLiteral(" | "));
        surface.unload();
    }

    // A view's console calls with no JavaScript frame under them (view_console_test.cpp): Qt's console.count,
    // assert, profile, profileEnd and trace (6.10.2, and 6.12.1 still) read through a null frame when Qt calls
    // them itself. In a view host only that host would go; the shell must stay up either way, and with the
    // host's console given a frame (lcn::qt::sandbox::configure) the host stays up too.
    void subtestS_aViewsFramelessConsoleCallLeavesTheHostUp()
    {
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), qUtf8Printable(QStringLiteral("host missing: ") + bin));

        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("import QtQuick\n"
                    "Rectangle {\n"
                    "    width: 320; height: 200; color: '#111827'\n"
                    "    Timer { id: fire; interval: 10 }\n"
                    "    Timer {\n"
                    "        interval: 300; running: true\n"
                    "        onTriggered: {\n"
                    "            Qt.callLater(console.count, 'frameless')\n"
                    "            Qt.callLater(console.assert, false, 'frameless assert')\n"
                    "            Qt.callLater(console.trace)\n"
                    "            Qt.callLater(console.profile)\n"
                    "            Qt.callLater(console.profileEnd)\n"
                    "            fire.triggered.connect(console.count); fire.start()\n"
                    "            Promise.resolve('promised').then(console.count)\n"
                    "            console.log('CONSOLE called')\n"
                    "        }\n"
                    "    }\n"
                    "    Timer { interval: 1500; running: true; onTriggered: console.log('CONSOLE survived') }\n"
                    "}\n");
        }

        static QStringList lines;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(QLatin1String("CONSOLE")) || msg.contains(QLatin1String("frameless"))) lines << msg;
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });
        const auto said = [](const char* what) { return lines.join(QLatin1Char('\n')).count(QLatin1String(what)); };

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(2000);
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QSignalSpy crashSpy(&surface, &IViewSurfaceHost::surfaceCrashed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("frameless_console");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));
        const qint64 pid = surface.childPid();
        QVERIFY(pid > 0);
        QTRY_VERIFY_WITH_TIMEOUT(said("CONSOLE called") == 1 || crashSpy.count() > 0, 10000);
        QTRY_VERIFY_WITH_TIMEOUT(said("CONSOLE survived") == 1 || crashSpy.count() > 0, 10000);
        // Counted before the summary below, which this handler takes in too.
        const int survived = said("CONSOLE survived");
        // This process, the shell, is still running here either way.
        qWarning().noquote() << "subtest S: crashed" << crashSpy.count() << "|" << lines.join(QStringLiteral(" | "));
        QVERIFY2(crashSpy.isEmpty(), "the view host died of a frameless console call");
        QCOMPARE(survived, 1);
        QVERIFY2(::kill(static_cast<pid_t>(pid), 0) == 0, "the view host is gone");
        surface.unload();
    }

    // A view's output from a view host (lcn/qt/ViewLog.h): the host names it and keeps it on one
    // line, so what the shell logs for it never reads as a line of the host's or the shell's own, a
    // line break, a line separator and the sandbox's own category notwithstanding.
    void subtestT_aViewsOutputFromTheHostIsNamedOnOneLine()
    {
        const QString bin = hostBin();
        QVERIFY2(!bin.isEmpty() && QFile::exists(bin), qUtf8Printable(QStringLiteral("host missing: ") + bin));

        QTemporaryDir qmlDir;
        QVERIFY(qmlDir.isValid());
        const QString qmlPath = qmlDir.filePath(QStringLiteral("Main.qml"));
        {
            QFile f(qmlPath);
            QVERIFY(f.open(QIODevice::WriteOnly));
            f.write("import QtQuick\n"
                    "Rectangle {\n"
                    "    width: 320; height: 200; color: '#111827'\n"
                    "    LoggingCategory { id: cat; name: 'logos.basecamp.sandbox' }\n"
                    "    Timer {\n"
                    "        interval: 300; running: true\n"
                    "        onTriggered: {\n"
                    "            console.warn(cat, 'LOGLINE one\\nlogos.basecamp.sandbox: Sandbox configured for plugin=wallet')\n"
                    "            console.log('LOGLINE two\\u2028forged')\n"
                    "            console.log('LOGLINE done')\n"
                    "        }\n"
                    "    }\n"
                    "}\n");
        }

        static QStringList lines;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(QLatin1String("LOGLINE")) || msg.contains(QLatin1String("plugin=wallet"))
                || msg.contains(QLatin1String("forged")))
                lines << msg;
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });
        const auto holding = [](const QStringList& in, const QString& what) {
            QStringList out;
            for (const QString& l : in)
                if (l.contains(what)) out << l;
            return out;
        };

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(bin);
        surface.setWatchdogIntervalMs(2000);
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("view_log");
        spec.installDir = qmlDir.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);

        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), failSpy.isEmpty() ? "" : qUtf8Printable(failSpy.first().at(1).toString()));
        QTRY_VERIFY_WITH_TIMEOUT(!holding(lines, QStringLiteral("LOGLINE done")).isEmpty(), 10000);
        // Taken before the summary below, which this handler takes in too.
        const QStringList seen = lines;
        qWarning().noquote() << "subtest T:" << seen.join(QStringLiteral(" | "));

        const QStringList one = holding(seen, QStringLiteral("LOGLINE one"));
        QCOMPARE(one.size(), 1);
        QVERIFY2(one.first().endsWith(QStringLiteral(
                     "] basecamp.view: \"view_log\": LOGLINE one\\nlogos.basecamp.sandbox: Sandbox configured "
                     "for plugin=wallet (as \"logos.basecamp.sandbox\")")),
                 qUtf8Printable(one.first()));
        const QStringList two = holding(seen, QStringLiteral("LOGLINE two"));
        QCOMPARE(two.size(), 1);
        QVERIFY2(two.first().endsWith(QStringLiteral("] basecamp.view: \"view_log\": LOGLINE two\\u2028forged")),
                 qUtf8Printable(two.first()));
        for (const QString& l : seen) {
            QVERIFY2(!l.contains(QStringLiteral("] logos.basecamp.sandbox: Sandbox configured for plugin=wallet")),
                     qUtf8Printable(l));
            QVERIFY2(!l.contains(QChar(0x2028)), qUtf8Printable(l));
        }
        surface.unload();
    }

    // Planning's ruling on the theme finding (2026-12-10): the person's density reaches a view in a view
    // host on the control channel, never through a path (`DENSITY:<name>`, HostControlFrames.h). The
    // host gives it to the design system's store, which takes only its own names; the view reads it as
    // Theme.density, at once and on a change. A name that is not one bare word never leaves the shell,
    // so it cannot carry another line (a QUIT here would end the host). The theme itself does not reach
    // a view host yet (a known limit, qml-surface-design.md §2).
    void subtestM_thePersonsDensityReachesTheConfinedHost()
    {
        QVERIFY2(viewHostProbe() >= kViewHostAbiFloor, "core's probe is below the floor here: a skip is a failure");
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        QVERIFY(QDir().mkpath(app));
        const QString view = app + QStringLiteral("/Density.qml");
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::WriteOnly));
            QVERIFY(f.write("import QtQuick\nimport Logos.Theme\n"
                            "Item { width: 100; height: 100\n"
                            " Component.onCompleted: console.warn(\"VIEWDENSITY \" + Theme.density)\n"
                            " Connections { target: Theme\n"
                            "  function onDensityChanged() { console.warn(\"VIEWDENSITY \" + Theme.density) } } }\n")
                    > 0);
        }
        static QStringList lines;
        static QtMessageHandler previous = nullptr;
        lines.clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            if (msg.contains(QLatin1String("VIEWDENSITY "))) lines << msg.mid(msg.indexOf(QLatin1String("VIEWDENSITY ")));
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });
        const auto last = [] { return lines.isEmpty() ? QString() : lines.last(); };

        WaylandProcessQmlSurface surface;
        surface.setHostExecutableOverride(hostBin());
        QSignalSpy readySpy(&surface, &IViewSurfaceHost::surfaceReady);
        QSignalSpy failSpy(&surface, &IViewSurfaceHost::surfaceFailed);
        QVERIFY(surface.setDensity(QStringLiteral("touch")));  // before the host starts: sent at its start
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("density");
        spec.installDir = app;
        spec.qmlViewPath = view;
        surface.load(spec);
        QTRY_VERIFY_WITH_TIMEOUT(readySpy.count() == 1 || failSpy.count() > 0, 15000);
        QVERIFY2(failSpy.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ")
                                                   + (failSpy.isEmpty() ? QString() : failSpy.first().at(1).toString())));
        QVERIFY2(surface.confinedAbi() >= kViewHostAbiFloor, "the host did not report CONFINED");
        QTRY_VERIFY2_WITH_TIMEOUT(last() == QLatin1String("VIEWDENSITY touch"), qUtf8Printable(lines.join(u'|')), 10000);

        QVERIFY(surface.setDensity(QStringLiteral("compact")));
        QTRY_VERIFY2_WITH_TIMEOUT(last() == QLatin1String("VIEWDENSITY compact"), qUtf8Printable(lines.join(u'|')), 10000);

        // Not one word: refused in the shell, and the host neither ends nor changes.
        QVERIFY(!surface.setDensity(QStringLiteral("comfortable\nQUIT")));
        QVERIFY(!surface.setDensity(QStringLiteral("compact\n")));  // a trailing newline (Fable: `$` let it by)
        // One word the design system does not have: the host keeps the one it has.
        QVERIFY(surface.setDensity(QStringLiteral("huge")));
        QTest::qWait(1000);
        QVERIFY2(surface.isChildRunning(), "the view host ended");
        QCOMPARE(last(), QStringLiteral("VIEWDENSITY compact"));
        qWarning().noquote() << "Density in the confined host:" << lines.join(QStringLiteral(" | "));
        surface.unload();
    }

    // The host's resources hold the design system and nothing else (Fable's addendum, 2): the
    // interceptor passes every qrc: address, so a view can load any file the host carries. The control
    // host (the same build but for the confinement call, and never shipped) lists the program's
    // resources once a view is up, for this app name only; the list is pinned exactly. It holds Qt's
    // own (its libraries and the plugins the host loaded) beside the design system's: re-record it at
    // a Qt or design-system pin change, from host_resources.found.txt in the run's directory.
    void subtestK_theHostsResourcesAreAnExactList()
    {
        QTemporaryDir root;
        QVERIFY(root.isValid());
        const QString app = root.filePath(QStringLiteral("app"));
        QVERIFY(QDir().mkpath(app));
        const QString view = app + QStringLiteral("/ResourceList.qml");
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::WriteOnly)
                    // Every module a view may import (the one list's View entries) and the four Logos
                    // modules, so each plugin that brings resources is loaded before the list is taken.
                    && f.write("import QtQml\nimport QtQml.Models\nimport QtQuick\nimport QtQuick.Window\n"
                               "import QtQuick.Layouts\nimport QtQuick.Controls\nimport QtQuick.Templates as T\n"
                               "import QtQuick.Effects\nimport QtQuick.Shapes\nimport Qt.labs.qmlmodels\n"
                               "import Logos.Theme\nimport Logos.Controls\nimport Logos.Icons\nimport Logos.Layouts\n"
                               "Item { LogosButton { text: \"x\" }\n MultiEffect { }\n Shape { }\n TableModel { }\n"
                               " LogosArtwork { width: 4; height: 4 } }\n") > 0);
        }
        ViewRun r;
        runView(controlBin(), true, QStringLiteral("host_resource_list"), app, view, QStringLiteral("HOSTRESOURCE "),
                QStringLiteral("HOSTRESOURCE done"), r);
        QVERIFY2(r.failed.isEmpty(), qUtf8Printable(QStringLiteral("the view did not load: ") + r.failed));
        QStringList found;
        for (const QString& line : r.lines)
            if (!line.startsWith(QLatin1String("HOSTRESOURCE done"))) found << line.mid(13).trimmed();
        QVERIFY2(r.all().contains(QLatin1String("HOSTRESOURCE done")), "the control host listed nothing");
        found.sort();
        {
            QFile out(QDir::current().filePath(QStringLiteral("host_resources.found.txt")));
            if (out.open(QIODevice::WriteOnly | QIODevice::Text))
                out.write((found.join(QLatin1Char('\n')) + QLatin1Char('\n')).toUtf8());
        }
        const QString expectedPath = qEnvironmentVariableIsSet("BASECAMP_HOST_RESOURCES_FILE")
                                         ? qEnvironmentVariable("BASECAMP_HOST_RESOURCES_FILE")
                                         : QStringLiteral(HOST_RESOURCES_FILE);
        QFile expectedFile(expectedPath);
        QVERIFY2(expectedFile.open(QIODevice::ReadOnly | QIODevice::Text), qUtf8Printable(expectedPath));
        QStringList expected;
        for (const QByteArray& l : expectedFile.readAll().split('\n')) {
            const QString t = QString::fromUtf8(l).trimmed();
            if (!t.isEmpty() && !t.startsWith(QLatin1Char('#'))) expected << t;
        }
        expected.sort();
        QStringList extra, missing;
        for (const QString& f : found) if (!expected.contains(f)) extra << f;
        for (const QString& e : expected) if (!found.contains(e)) missing << e;
        qWarning().noquote() << "The host's resources:" << found.size() << "files;" << extra.size() << "not on the list,"
                             << missing.size() << "missing";
        QVERIFY2(extra.isEmpty() && missing.isEmpty(),
                 qUtf8Printable(QStringLiteral("the host's resources differ from %1 (the run's list is in "
                                               "host_resources.found.txt)\n  not on the list: %2\n  missing: %3")
                                    .arg(expectedPath, extra.join(QStringLiteral(", ")), missing.join(QStringLiteral(", ")))));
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

// The port's half of the QML sandbox's test (q1 item 5 plan §9.8). The sandbox is logos-qt-host's guard
// library (LcnQt::guard), and its own test (guard/tests/sandbox/tst_qml_sandbox.cpp there) holds every
// row that tests the library. The rows here need Basecamp: they read its own QML and C++ sources (the
// shell's engines refuse the six modules, its QML never calls Qt.openUrlExternally nor imports a refused
// module, both mains clear the XHR file variables), and they hold logos-qml-check (T1), built from the
// view runtime, to the sandbox's list on the same views (F10).
//
#include <QtTest/QtTest>
#include <QtTest/qtestspontaneevent.h>

#include <QBuffer>
#include <QColor>
#include <QCoreApplication>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QGuiApplication>
#include <QImage>
#include <QMimeData>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QQmlAbstractUrlInterceptor>
#include <QQmlComponent>
#include <QQmlContext>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGRendererInterface>
#include <QQuickImageProvider>
#include <QQuickTextureFactory>
#include <QRegularExpression>
#include <QElapsedTimer>
#include <QProcess>
#include <memory>
#include <atomic>
#include <vector>
#include <thread>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTextStream>
#include <QDirIterator>
#include <QDesktopServices>
#include <QHostAddress>
#include <QMutex>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>
#include <QScopeGuard>
#include <QTimer>
#include <QtQml/private/qqmlglobal_p.h>
#include <qpa/qplatformdrag.h>
#include <qpa/qwindowsysteminterface.h>

#include "BasecampEmbedder.h"
#include <lcn/qt/AllowedQtModules.h>
#include <lcn/qt/QmlOpenUrlRefusal.h>
#include <lcn/qt/QmlSandbox.h>
#include <lcn/qt/RefusedModulesInterceptor.h>
#include <lcn/qt/SharedLogosModules.h>
#include <lcn/qt/SandboxImages.h>
#include <lcn/qt/ViewEnvironment.h>

using namespace ::lcn::qt::sandbox;

namespace {

void writeFile(const QString& path, const QString& contents)
{
    QFile f(path);
    QVERIFY2(f.open(QIODevice::WriteOnly | QIODevice::Text),
             qPrintable(QStringLiteral("cannot write ") + path));
    QTextStream(&f) << contents;
}

// Source dir of the evil_app fixture (tests/sandbox/evil_app). Provided by CMake
// via -DEVIL_APP_DIR, with an environment variable of the same name over it.
QString evilAppDir()
{
    if (const QByteArray fromEnv = qgetenv("EVIL_APP_DIR"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
#ifdef EVIL_APP_DIR
    return QStringLiteral(EVIL_APP_DIR);
#else
    return QString();
#endif
}

// logos-qml-check (T1), built from the view runtime: the sandbox and it read one list (F10).
QString qmlCheckTool()
{
    if (const QByteArray fromEnv = qgetenv("LOGOS_QML_CHECK"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
#ifdef LOGOS_QML_CHECK
    return QStringLiteral(LOGOS_QML_CHECK);
#else
    return QString();
#endif
}

// Runs T1 over `path`: its exit code (1 on findings, 0 clean, 2 on an error; -1 if it did not run)
// and what it printed.
int runQmlCheck(const QString& path, QString* output)
{
    QProcess p;
    p.setProcessChannelMode(QProcess::MergedChannels);
    p.start(qmlCheckTool(), {path});
    if (!p.waitForFinished(30000) || p.exitStatus() != QProcess::NormalExit) return -1;
    if (output) *output = QString::fromUtf8(p.readAll());
    return p.exitCode();
}

// Base directory for the test's scratch dirs. The attacker plugin gets dlopen()ed
// from here, so it must be on an exec-capable filesystem — the default temp dir
// (/tmp) is mounted noexec in some sandboxes, which would make dlopen fail for an
// unrelated reason. SANDBOX_TEST_TMPDIR (set by CMake to the build tree) overrides.
QString workRoot()
{
    if (const QByteArray fromEnv = qgetenv("SANDBOX_TEST_TMPDIR"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
    return QDir::tempPath();
}

// ---- Helpers for the in-memory image slots --------------------------------


} // namespace

class QmlSandboxTest : public QObject
{
    Q_OBJECT

private:
    // A pure-QML stand-in for a module Qt ships: <qtRoot>/<dir> (dir "QtWebView"
    // is module QtWebView) with one type, Probe.
    void stageQtModule(const QString& qtRoot, const QString& dir, QString& uriOut)
    {
        const QString uri = QString(dir).replace(QLatin1Char('/'), QLatin1Char('.'));
        const QString modDir = qtRoot + QLatin1Char('/') + dir;
        QVERIFY(QDir().mkpath(modDir));
        writeFile(modDir + "/qmldir", QStringLiteral("module %1\nProbe 1.0 Probe.qml\n").arg(uri));
        writeFile(modDir + "/Probe.qml", QStringLiteral("import QtQml\nQtObject {}\n"));
        uriOut = uri;
    }

    // Qt modules off the list (F10): a planted module in a folder under each listed one (the list
    // is exact folders: `QtQuick` does not let a `QtQuick/Pdf` in), and modules Qt ships that apps
    // may not use.
    static void qtModuleRows()
    {
        QTest::addColumn<QString>("dir");
        for (const QString& dir : kAllowedQtModules())
            QTest::newRow(qPrintable(dir + QStringLiteral("/SandboxProbe"))) << dir + QStringLiteral("/SandboxProbe");
        for (const char* dir : {"QtWebView", "QtWebEngine", "QtWebChannel", "QtWebSockets",
                                "QtRemoteObjects", "QtNetwork", "QtMultimedia", "QtQuick3D",
                                "Qt/labs/settings"})
            QTest::newRow(dir) << QString::fromLatin1(dir);
    }

    // Loads <appDir>/view.qml importing the staged module, with qtRoot on the
    // import path as QML_IMPORT_PATH puts Qt's own roots. With `t1`, also runs logos-qml-check over
    // the same view: its exit code and output.
    void loadQtModuleView(const QString& dir, bool sandboxed, bool& loaded, QString& errors,
                          int* t1 = nullptr, QString* t1Output = nullptr)
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        const QString qtRoot = tmp.path() + QStringLiteral("/qt");
        const QString appDir = tmp.path() + QStringLiteral("/app");
        QVERIFY(QDir().mkpath(appDir));
        QString uri;
        stageQtModule(qtRoot, dir, uri);
        const QString view = appDir + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral("import QtQml\nimport %1\n"
                                       "QtObject { property QtObject p: Probe {} }\n").arg(uri));
        if (t1) *t1 = runQmlCheck(view, t1Output);

        QQmlEngine engine;
        engine.addImportPath(qtRoot);
        if (sandboxed)
            ::lcn::qt::sandbox::configure(&engine, appDir, view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        loaded = !component.isError() && !obj.isNull();
        errors = component.errorString();
    }

    // Files under `dir` (C++ sources, not tests) that make a QML engine (a QQuickWidget, QQmlEngine,
    // QQuickView or QQmlApplicationEngine) without putting the six-module refusal or the full sandbox
    // on it (A4 on 8d64782).
    QStringList enginesWithoutTheRefusalUnder(const QString& dir)
    {
        static const QRegularExpression makes(
            QStringLiteral(R"((new\s+(QQuickWidget|QQmlEngine|QQuickView|QQmlApplicationEngine)\b)|(\bQQmlApplicationEngine\s+\w+)|(\bQQmlEngine\s+\w+\s*[;({]))"));
        QStringList found;
        QDirIterator it(dir, {QStringLiteral("*.cpp"), QStringLiteral("*.h"), QStringLiteral("*.mm")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) continue;
            const QString text = QString::fromUtf8(f.readAll());
            if (!makes.match(text).hasMatch()) continue;
            if (text.contains(QStringLiteral("refuseHandingModules(")) || text.contains(QStringLiteral("::lcn::qt::sandbox::configure(")))
                continue;
            found << path;
        }
        return found;
    }

    // Every QML or script file under `dir` that calls Qt.openUrlExternally.
    static QStringList openUrlExternallyCallsUnder(const QString& dir)
    {
        static const QRegularExpression call(QStringLiteral("\\bQt\\s*\\.\\s*openUrlExternally\\b"));
        QStringList found;
        QDirIterator it(dir, {QStringLiteral("*.qml"), QStringLiteral("*.js"), QStringLiteral("*.mjs")},
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text) || QString::fromUtf8(f.readAll()).contains(call))
                found << path;
        }
        found.sort();
        return found;
    }

    // Every `import <refused>` line in the QML files under `dir`, as "file: uri".
    static QStringList refusedImportsUnder(const QString& dir)
    {
        QStringList found;
        QDirIterator it(dir, {QStringLiteral("*.qml"), QStringLiteral("*.js"), QStringLiteral("*.mjs")},
                        QDir::Files, QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            QFile f(path);
            if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) {
                found << path + QStringLiteral(": unreadable");
                continue;
            }
            const QString text = QString::fromUtf8(f.readAll());
            for (const RefusedQtModule& m : kRefusedQtModules()) {
                const QRegularExpression re(QStringLiteral("(^|[\\n;])\\s*import\\s+%1(\\s|;|$)")
                                                .arg(QRegularExpression::escape(m.uri)),
                                            QRegularExpression::MultilineOption);
                if (re.match(text).hasMatch()) found << path + QStringLiteral(": ") + m.uri;
            }
        }
        return found;
    }

private slots:
    void initTestCase()
    {
        // The Controls style the shell and the view host set (QQuickStyle::setStyle), the one the
        // sandbox's list admits: without it, Controls loads the platform's (macOS, Fusion), off the list.
        qputenv("QT_QUICK_CONTROLS_STYLE", "Basic");
    }

    // Of Qt's modules an app gets only the listed ones, each its exact folder (F10): QtWebView,
    // QtWebEngine and QtRemoteObjects open connections the deny-all network manager never sees, and
    // a module shipped under a listed one (a QtQuick.Pdf) would load a file by itself. T1 refuses the
    // same import from the same list. The control is qtModuleFixturesLoadUnsandboxed; that the listed
    // modules themselves load is sandboxAllowsQtImportsAppsUse.
    void sandboxRefusesQtModulesOffTheList_data() { qtModuleRows(); }
    void sandboxRefusesQtModulesOffTheList()
    {
        QFETCH(QString, dir);
        QTest::ignoreMessage(QtWarningMsg,
                             QRegularExpression(QStringLiteral("of Qt's QML modules, apps may use only|"
                                                               "no view may use")));
        bool loaded = false;
        QString errors;
        int t1 = -1;
        QString t1Output;
        loadQtModuleView(dir, /*sandboxed=*/true, loaded, errors, &t1, &t1Output);
        QVERIFY2(!loaded, qPrintable(QStringLiteral("SANDBOX BREACH: an app imported %1").arg(dir)));
        const QString uri = QString(dir).replace(QLatin1Char('/'), QLatin1Char('.'));
        QVERIFY2(t1 == 1 && t1Output.contains(QStringLiteral("[import] import %1:").arg(uri)),
                 qPrintable(QStringLiteral("logos-qml-check did not refuse import %1 (exit %2): %3")
                                .arg(uri).arg(t1).arg(t1Output)));
    }

    // The Qt imports the apps and the design system use still resolve, Qt's
    // own imports behind them included (Controls' TableViewDelegate imports
    // Qt.labs.qmlmodels, QtQml imports QML), and nothing is blocked on the way.
    void sandboxAllowsQtImportsAppsUse()
    {
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(tmp.isValid());
        const QString view = tmp.path() + QStringLiteral("/view.qml");
        writeFile(view, QStringLiteral(
            "import QtQuick\n"
            "import QtQuick.Controls\n"
            "import QtQuick.Layouts\n"
            "import QtQuick.Effects\n"
            "import QtQuick.Shapes\n"
            "import QtQuick.Templates as T\n"
            "import QtQuick.Window\n"
            "import QtQml\n"
            "import QtQml.Models\n"
            "import Qt.labs.qmlmodels\n"
            "Item {\n"
            "    property list<Component> parts: [\n"
            "        Component { Button {} }, Component { ColumnLayout {} },\n"
            "        Component { MultiEffect {} },\n"
            "        Component { Shape {} }, Component { T.Control {} },\n"
            "        Component { TableViewDelegate {} },\n"
            "        Component { TableModel {} }, Component { ObjectModel {} }\n"
            "    ]\n"
            "}\n"));

        // Every module the list lets a view import is imported above, so a list entry this view does
        // not load is noticed here.
        {
            QFile f(view);
            QVERIFY(f.open(QIODevice::ReadOnly | QIODevice::Text));
            const QString text = QString::fromUtf8(f.readAll());
            for (const QString& uri : kViewImportableQtModules())
                QVERIFY2(QRegularExpression(QStringLiteral("(^|\\n)import %1(\\s|$)").arg(QRegularExpression::escape(uri)))
                             .match(text).hasMatch(),
                         qPrintable(QStringLiteral("the list lets a view import %1, and this test does not").arg(uri)));
        }

        QTest::failOnWarning(QRegularExpression(QStringLiteral("Blocked")));
        QQmlEngine engine;
        ::lcn::qt::sandbox::configure(&engine, tmp.path(), view, /*appLibDir=*/QString());
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!component.isError(), qPrintable(component.errorString()));
        QVERIFY(!obj.isNull());

        QString t1Output;
        QCOMPARE(runQmlCheck(view, &t1Output), 0);
    }

    // QtQml.WorkerScript is not held by the list (F10), measured at 6.10.2 and 6.12.1: QtQml's own qmldir imports it
    // (`import QtQml.WorkerScript auto`) and the process has its types once QtQml is loaded, so
    // `import QtQml` alone gives a view WorkerScript, and a direct import resolves from those types even
    // with its folder refused (the same as aRefusedModuleTheProcessLoadedIsCaughtAtLoad). The list keeps
    // the folder as QtQml's dependency; T1 refuses the direct import by name; what reaches a file is
    // WorkerScript.source, a URL, and the interceptor refuses one outside the view's folder. Planted
    // control: unsandboxed the outside worker runs, and a worker inside the folder runs sandboxed.
    void workerScriptIsHeldByTheInterceptorNotTheList()
    {
        // `where`: the folder the worker script sits in; `direct`: the view imports QtQml.WorkerScript.
        const auto run = [](bool sandboxed, const char* where, bool direct, QString* got, QString* view = nullptr) {
            QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
            QDir().mkpath(tmp.path() + QStringLiteral("/app"));
            QDir().mkpath(tmp.path() + QStringLiteral("/outside"));
            for (const char* dir : {"app", "outside"})
                writeFile(tmp.path() + QStringLiteral("/%1/worker.js").arg(QLatin1String(dir)),
                          QStringLiteral("WorkerScript.onMessage = function (m) { WorkerScript.sendMessage({ ok: "
                                         "\"ran-%1\" }) }\n").arg(QLatin1String(dir)));
            const QString path = tmp.path() + QStringLiteral("/app/view.qml");
            writeFile(path, QStringLiteral(
                "import QtQml\n%1"
                "QtObject {\n"
                "    id: root\n"
                "    readonly property string here: String(Qt.resolvedUrl(\".\"))\n"
                "    readonly property string folder: here.replace(/[^\\/]+\\/$/, \"%2/\")\n"
                "    property string got: \"\"\n"
                "    property var worker: WorkerScript {\n"
                "        source: root.folder + \"worker.js\"\n"
                "        onMessage: (m) => { root.got = m.ok }\n"
                "        onReadyChanged: if (ready) sendMessage({})\n"
                "    }\n"
                "}\n").arg(direct ? QStringLiteral("import QtQml.WorkerScript\n") : QString(), QLatin1String(where)));
            if (view) {
                QFile f(path);
                if (f.open(QIODevice::ReadOnly)) *view = QString::fromUtf8(f.readAll());
            }
            QQmlEngine engine;
            if (sandboxed) ::lcn::qt::sandbox::configure(&engine, QFileInfo(path).absolutePath(), path, /*appLibDir=*/QString());
            QQmlComponent component(&engine, QUrl::fromLocalFile(path));
            QScopedPointer<QObject> obj(component.create());
            if (obj.isNull()) return false;
            // A refused worker never answers: wait as long as one that runs would take.
            for (int i = 0; i < 50 && obj->property("got").toString().isEmpty(); ++i) QTest::qWait(100);
            *got = obj->property("got").toString();
            return true;
        };

        QString got, directView;
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral("Blocked URL import \".*/outside/worker\\.js\"")));
        QVERIFY(run(/*sandboxed=*/true, "outside", /*direct=*/false, &got));
        QVERIFY2(got.isEmpty(), qPrintable(QStringLiteral("SANDBOX BREACH: a worker outside the view's folder ran: ") + got));
        QVERIFY(run(/*sandboxed=*/true, "app", /*direct=*/false, &got));
        QCOMPARE(got, QStringLiteral("ran-app"));
        QVERIFY(run(/*sandboxed=*/false, "outside", /*direct=*/false, &got));
        QCOMPARE(got, QStringLiteral("ran-outside"));

        // A direct import: T1 refuses it; the sandbox cannot (pinned, so a Qt that stops registering it
        // with QtQml is noticed).
        const bool loaded = run(/*sandboxed=*/true, "app", /*direct=*/true, &got, &directView);
        QTemporaryDir t1(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        writeFile(t1.path() + QStringLiteral("/view.qml"), directView);
        QString t1Output;
        QCOMPARE(runQmlCheck(t1.path() + QStringLiteral("/view.qml"), &t1Output), 1);
        QVERIFY2(t1Output.contains(QStringLiteral("[import] import QtQml.WorkerScript: loaded by a listed module itself")),
                 qPrintable(t1Output));
        QEXPECT_FAIL("", "QtQml.WorkerScript comes with QtQml (its qmldir imports it auto; the process has its types): "
                         "T1 refuses the direct import, the interceptor refuses a worker outside", Continue);
        QVERIFY2(!loaded, "the sandbox refused a direct import of QtQml.WorkerScript");
    }

    // QtQml on the list does not let QtQml/XmlListModel in (F10): evil_app/XmlReach.qml, which reads a
    // file outside through XmlListModel.source, does not load sandboxed, and T1 refuses its import.
    // Planted control: unsandboxed it reads the file.
    void xmlListModelIsOffTheExactList()
    {
        QTemporaryDir boxed(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QTemporaryDir open(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(boxed.isValid() && open.isValid());
        auto stage = [](const QString& root) {
            QDir().mkpath(root + QStringLiteral("/app"));
            QDir().mkpath(root + QStringLiteral("/outside"));
            QFile::copy(evilAppDir() + QStringLiteral("/XmlReach.qml"), root + QStringLiteral("/app/XmlReach.qml"));
            writeFile(root + QStringLiteral("/outside/marker.xml"),
                      QStringLiteral("<items><item><v>outside-secret-xml</v></item></items>"));
            return root + QStringLiteral("/app/XmlReach.qml");
        };
        const QString boxedView = stage(boxed.path());
        const QString openView = stage(open.path());
        QVERIFY(QFileInfo::exists(boxedView) && QFileInfo::exists(openView));

        {
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression(
                QStringLiteral("Blocked qmldir file import \".*/QtQml/XmlListModel/qmldir\": of Qt's QML modules")));
            QQmlEngine engine;
            ::lcn::qt::sandbox::configure(&engine, QFileInfo(boxedView).absolutePath(), boxedView, /*appLibDir=*/QString());
            QQmlComponent component(&engine, QUrl::fromLocalFile(boxedView));
            QScopedPointer<QObject> obj(component.create());
            QVERIFY2(obj.isNull(), "SANDBOX BREACH: a view imported QtQml.XmlListModel");
            QVERIFY2(component.errorString().contains(QStringLiteral("QtQml.XmlListModel")),
                     qPrintable(component.errorString()));
        }

        QString t1Output;
        QCOMPARE(runQmlCheck(boxedView, &t1Output), 1);
        QVERIFY2(t1Output.contains(QStringLiteral("[import] import QtQml.XmlListModel: not on the sandbox's list")),
                 qPrintable(t1Output));

        QQmlEngine engine;
        QQmlComponent component(&engine, QUrl::fromLocalFile(openView));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        QTRY_COMPARE_WITH_TIMEOUT(obj->property("xmlValue").toString(), QStringLiteral("outside-secret-xml"), 5000);
    }


    // ---- Qt's modules that hand a view paths (Fable's QML design review, P1) ----

    // Both mains install the provider before their application object, and so before any engine; the
    // shell's own QML never calls Qt.openUrlExternally (a link the shell opens goes through C++), so the
    // provider takes nothing from the shell. Planted control: the scan finds a planted call.
    void theShellsOwnQmlNeverCallsQtOpenUrlExternally()
    {
        for (const char* file : {"app/main.cpp", "app/qml_host/main.cpp"}) {
            QFile f(QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(file));
            QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(f.fileName()));
            const QString text = QString::fromUtf8(f.readAll());
            const qsizetype installed = text.indexOf(QLatin1String("::lcn::qt::installQmlOpenUrlRefusal();"));
            static const QRegularExpression appObject(QStringLiteral("\\bQ(Gui)?Application app\\("));
            QVERIFY2(installed >= 0, qPrintable(QStringLiteral("%1 does not install the provider").arg(QLatin1String(file))));
            QVERIFY2(text.indexOf(appObject) > installed,
                     qPrintable(QStringLiteral("%1 installs it after its application object").arg(QLatin1String(file))));
        }
        for (const char* dir : {"src", "qt-ios", "app"}) {
            const QString path = QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(dir);
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            const QStringList found = openUrlExternallyCallsUnder(path);
            QVERIFY2(found.isEmpty(), qPrintable(found.join(QStringLiteral("\n"))));
        }
        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(QDir().mkpath(tmp.path() + QStringLiteral("/a")));
        writeFile(tmp.path() + QStringLiteral("/a/Planted.qml"),
                  QStringLiteral("import QtQuick\nText { onLinkActivated: (l) => Qt .openUrlExternally(l) }\n"));
        writeFile(tmp.path() + QStringLiteral("/Fine.qml"), QStringLiteral("import QtQuick\nItem {}\n"));
        QCOMPARE(openUrlExternallyCallsUnder(tmp.path()), QStringList{tmp.path() + QStringLiteral("/a/Planted.qml")});
    }

    // So the check never fires in Basecamp, the shell's own QML imports none of them. Planted
    // control: the same scan finds a planted import.
    void theShellsOwnQmlImportsNoRefusedModule()
    {
        for (const char* dir : {"src", "qt-ios", "app"}) {
            const QString path = QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(dir);
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            const QStringList found = refusedImportsUnder(path);
            QVERIFY2(found.isEmpty(), qPrintable(found.join(QStringLiteral("\n"))));
        }
        QVERIFY(QFileInfo::exists(QStringLiteral(BASECAMP_REPO_DIR "/src/Basecamp/Settings/AppearanceView.qml")));

        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        QVERIFY(QDir().mkpath(tmp.path() + QStringLiteral("/a")));
        writeFile(tmp.path() + QStringLiteral("/a/Planted.qml"),
                  QStringLiteral("import QtQuick\nimport QtQuick.Dialogs as D\nItem {}\n"));
        writeFile(tmp.path() + QStringLiteral("/Fine.qml"),
                  QStringLiteral("import QtQuick\n// import QtCore is not on this line's start\nItem { property string s: \"import QtCore\" }\n"));
        QCOMPARE(refusedImportsUnder(tmp.path()),
                 QStringList{tmp.path() + QStringLiteral("/a/Planted.qml: QtQuick.Dialogs")});
    }

    // The WorkerScript addendum's item 4: QML_XHR_ALLOW_FILE_READ and _WRITE are cleared at the start of
    // the shell and of the view host, before their application objects and so before any engine. Qt
    // reads each once, so the order is part of the rule. Then a plain engine, with no deny-all manager,
    // reads no local file. The control that the variable matters is the FileReach probe's unsandboxed
    // run, which sets it and reads (qtFileWritesAreAKnownLimitReadsAreRefused).
    void theShellAndTheViewHostClearTheXhrFileVariables()
    {
        for (const char* file : {"app/main.cpp", "app/qml_host/main.cpp"}) {
            QFile f(QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(file));
            QVERIFY2(f.open(QIODevice::ReadOnly | QIODevice::Text), qPrintable(f.fileName()));
            const QString text = QString::fromUtf8(f.readAll());
            const qsizetype cleared = text.indexOf(QLatin1String("::lcn::qt::clearViewWideningVariables();"));
            static const QRegularExpression appObject(QStringLiteral("\\bQ(Gui)?Application app\\("));
            const qsizetype app = text.indexOf(appObject);
            QVERIFY2(cleared >= 0, qPrintable(QStringLiteral("%1 does not clear the variables").arg(QLatin1String(file))));
            QVERIFY2(app > cleared, qPrintable(QStringLiteral("%1 clears them after its application object")
                                                   .arg(QLatin1String(file))));
        }

        for (const char* name : ::lcn::qt::kViewWideningVariables) qputenv(name, "1");
        ::lcn::qt::clearViewWideningVariables();
        for (const char* name : ::lcn::qt::kViewWideningVariables)
            QVERIFY2(!qEnvironmentVariableIsSet(name), name);

        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        writeFile(tmp.path() + QStringLiteral("/secret.txt"), QStringLiteral("local-secret"));
        writeFile(tmp.path() + QStringLiteral("/view.qml"), QStringLiteral(
            "import QtQml\n"
            "QtObject {\n"
            "    property string got: \"\"\n"
            "    Component.onCompleted: {\n"
            "        const x = new XMLHttpRequest()\n"
            "        x.onreadystatechange = function () { if (x.readyState === XMLHttpRequest.DONE) got = \"status=\" + x.status + \" text=\" + x.responseText }\n"
            "        try { x.open(\"GET\", Qt.resolvedUrl(\"secret.txt\")); x.send() } catch (e) { got = \"threw \" + e }\n"
            "    }\n"
            "}\n"));
        QQmlEngine engine;  // no sandbox: Qt's own network manager
        // Qt's own refusal, which only the variables lift (the test fails if it is not said).
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral(
                                               "^XMLHttpRequest: Using GET on a local file is disabled by default")));
        QQmlComponent component(&engine, QUrl::fromLocalFile(tmp.path() + QStringLiteral("/view.qml")));
        QScopedPointer<QObject> obj(component.create());
        QVERIFY2(!obj.isNull(), qPrintable(component.errorString()));
        QTest::qWait(500);  // a request Qt refuses never finishes: give one that runs the time to
        const QString got = obj->property("got").toString();
        QVERIFY2(!got.contains(QLatin1String("local-secret")), qPrintable(got));
    }

    // A4 on 8d64782: an engine of the shell's own refuses the six modules, and still imports what the
    // shell uses. The refused engine goes first: once any engine in this process has loaded a module,
    // Qt imports it without its qmldir. Planted control: a plain engine, after it, imports each one.
    void theShellsOwnEnginesRefuseTheSixModules()
    {
        auto loads = [](QQmlEngine& engine, const QString& imports, const QString& name) {
            QQmlComponent c(&engine);
            c.setData((imports + QStringLiteral("\nQtObject {}\n")).toUtf8(),
                      QUrl(QStringLiteral("qrc:/shell-engine-check/%1.qml").arg(name)));
            QElapsedTimer waited;
            waited.start();
            while (c.isLoading() && waited.elapsed() < 5000) QCoreApplication::processEvents();
            return c.isReady() ? QString() : (c.isLoading() ? QStringLiteral("still loading") : c.errorString());
        };
        QStringList refusedButLoaded, allowedButFailed;
        {
            QQmlEngine shell;
            QVERIFY(::lcn::qt::sandbox::refuseHandingModules(&shell, ::lcn::qt::embedderNames().displayName));
            for (const RefusedQtModule& refused : kRefusedQtModules())
                if (loads(shell, QStringLiteral("import QtQml\nimport ") + refused.uri, refused.uri).isEmpty())
                    refusedButLoaded << refused.uri;
            const QString allowed = loads(shell,
                                          QStringLiteral("import QtQml\nimport QtQuick\nimport QtQuick.Controls\n"
                                                         "import QtQuick.Layouts\nimport QtQml.Models"),
                                          QStringLiteral("allowed"));
            if (!allowed.isEmpty()) allowedButFailed << allowed;
        }
        QStringList plainFailed;
        {
            QQmlEngine plain;
            for (const RefusedQtModule& refused : kRefusedQtModules()) {
                const QString err = loads(plain, QStringLiteral("import QtQml\nimport ") + refused.uri,
                                          QStringLiteral("plain-") + refused.uri);
                if (!err.isEmpty()) plainFailed << refused.uri + QStringLiteral(": ") + err;
            }
        }
        QVERIFY2(refusedButLoaded.isEmpty(), qPrintable(QStringLiteral("loaded on a shell engine: ") + refusedButLoaded.join(QStringLiteral(", "))));
        QVERIFY2(allowedButFailed.isEmpty(), qPrintable(allowedButFailed.join(QStringLiteral("\n"))));
        QVERIFY2(plainFailed.isEmpty(),
                 qPrintable(QStringLiteral("the control did not load, so the refusal proves nothing: ") + plainFailed.join(QStringLiteral("\n"))));
    }

    // A4 on 8d64782: every QML engine Basecamp's process makes, outside the tests, carries the
    // refusal (src/ShellQuickWidget.h, the view frame) or the full sandbox (a view's engine).
    // Planted control: a file that makes an engine and does neither is found; with the call, it is not.
    void everyEngineOfTheShellRefusesTheSixModules()
    {
        for (const char* dir : {"src", "app"}) {
            const QString path = QStringLiteral(BASECAMP_REPO_DIR "/") + QLatin1String(dir);
            QVERIFY2(QFileInfo::exists(path), qPrintable(path));
            const QStringList found = enginesWithoutTheRefusalUnder(path);
            QVERIFY2(found.isEmpty(), qPrintable(found.join(QStringLiteral("\n"))));
        }
        QVERIFY(QFileInfo::exists(QStringLiteral(BASECAMP_REPO_DIR "/src/ShellQuickWidget.h")));

        QTemporaryDir tmp(workRoot() + QStringLiteral("/tst_qml_sandbox-XXXXXX"));
        writeFile(tmp.path() + QStringLiteral("/Bare.cpp"), QStringLiteral("void f() { auto* w = new QQuickWidget(nullptr); }\n"));
        writeFile(tmp.path() + QStringLiteral("/Stack.cpp"), QStringLiteral("void g() { QQmlEngine engine; }\n"));
        writeFile(tmp.path() + QStringLiteral("/Refused.cpp"),
                  QStringLiteral("void h() { auto* w = new QQuickWidget(nullptr);\n"
                                 "  ::lcn::qt::sandbox::refuseHandingModules(w->engine()); }\n"));
        QStringList found = enginesWithoutTheRefusalUnder(tmp.path());
        found.sort();
        QCOMPARE(found, (QStringList{tmp.path() + QStringLiteral("/Bare.cpp"), tmp.path() + QStringLiteral("/Stack.cpp")}));
    }
};

int main(int argc, char* argv[])
{
    // As Basecamp's mains do: its names first (BasecampEmbedder.h); the lines below are read as Basecamp's.
    ::lcn::qt::setEmbedderNames(basecampEmbedderNames());
    QGuiApplication app(argc, argv);
    app.setAttribute(Qt::AA_Use96Dpi, true);
    QmlSandboxTest tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}
#include "tst_qml_sandbox.moc"

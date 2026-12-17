// srcdeps: views/IViewSurfaceHost.h views/InProcessQmlSurface.h views/InProcessQmlSurface.cpp views/ShellViewHost.cpp views/ShellPromptDialog.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp QmlHotReload.cpp restricted/QmlSandbox.cpp restricted/ViewConsoleFrames.cpp restricted/ViewLog.cpp restricted/QmlOpenUrlRefusal.cpp restricted/DenyAllNAMFactory.cpp restricted/DenyAllNetworkAccessManager.cpp restricted/DenyAllReply.cpp restricted/RestrictedUrlInterceptor.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp views/HostControlFrames.cpp
// libdeps: Qt6::QmlPrivate Qt6::GuiPrivate

#include "../app/restricted/QmlOpenUrlRefusal.h"
#include "../app/restricted/RestrictedUrlInterceptor.h"
#include "../app/restricted/SandboxLogging.h"
#include "../app/restricted/ViewLog.h"
#include "../app/views/InProcessQmlSurface.h"

#include <QApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHash>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

#include <memory>

using namespace logos::views;

// A view's own output in the log (restricted/ViewLog.h; Fable's review of the plan §6). The handler is
// installed as both mains install it, over a capturing one that stands for Qt's: what the capture holds
// is what the log would. Each view is shown as the shell shows one, in-process.
namespace {

struct Line {
    QString category;
    QString text;
};

QList<Line>& captured()
{
    static QList<Line> lines;
    return lines;
}

QtMessageHandler g_qtest = nullptr;
bool g_quiet = false;  // a flood is not passed on to QtTest's output

void capture(QtMsgType type, const QMessageLogContext& context, const QString& text)
{
    captured() << Line{QString::fromUtf8(context.category ? context.category : ""), text};
    if (!g_quiet && g_qtest) g_qtest(type, context, text);
}

constexpr char kLabel[] = "view_log_probe";
const QString kNamed = QStringLiteral("\"view_log_probe\": ");

}  // namespace

// The shell's code a view's script reaches: its lines are the shell's, whatever runs. Another view's
// handler runs on `poked`.
class Probe : public QObject {
    Q_OBJECT
public:
    Q_INVOKABLE void shellWarns(const QString& what) { qWarning().noquote() << "SHELL-WARNS" << what; }
    Q_INVOKABLE void sandboxWarns(const QString& what)
    {
        qCWarning(lcBasecampSandbox).noquote() << "SANDBOX-WARNS" << what;
    }
    Q_INVOKABLE void poke() { emit poked(); }
signals:
    void poked();
};

class ViewLogTest : public QObject {
    Q_OBJECT

    Probe m_probe;

    // A view: `decl` among its members, `call` in go(p), which the test calls with the probe; done 300 ms
    // later. `lib`, if any, is lib.js beside it, imported as Lib.
    struct View {
        QTemporaryDir dir;
        std::unique_ptr<InProcessQmlSurface> surface;
        bool loaded = false;
    };

    std::unique_ptr<View> show(const QByteArray& decl, const QByteArray& call, const QByteArray& lib = {},
                               const QString& appName = QString::fromLatin1(kLabel),
                               const QHash<QString, QByteArray>& files = {})
    {
        auto view = std::make_unique<View>();
        if (!view->dir.isValid()) return view;
        for (auto it = files.begin(); it != files.end(); ++it) {  // the view's other files
            QFile other(view->dir.filePath(it.key()));
            if (!other.open(QIODevice::WriteOnly)) return view;
            other.write(it.value());
        }
        if (!lib.isEmpty()) {
            QFile f(view->dir.filePath(QStringLiteral("lib.js")));
            if (!f.open(QIODevice::WriteOnly)) return view;
            f.write(lib);
        }
        const QString qmlPath = view->dir.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        if (!f.open(QIODevice::WriteOnly)) return view;
        f.write("import QtQuick\n");
        if (!lib.isEmpty()) f.write("import \"lib.js\" as Lib\n");
        f.write("Item { id: root; width: 200; height: 200\n"
                "  property var probe: null\n"
                "  property bool done: false\n"
                "  Timer { id: fire; interval: 10 }\n"
                "  Timer { id: finish; interval: 300; onTriggered: root.done = true }\n"
                "  LoggingCategory { id: cat; name: \"logos.basecamp.sandbox\" }\n  "
                + decl
                + "\n  function go(p) { probe = p; finish.start()\n    "
                + call
                + "\n  } }\n");
        f.close();

        view->surface = std::make_unique<InProcessQmlSurface>();
        ViewSurfaceSpec spec;
        spec.appName = appName;
        spec.installDir = view->dir.path();
        spec.qmlViewPath = qmlPath;
        view->surface->load(spec);
        QQuickWidget* widget = view->surface->quickWidget();
        if (!widget || !widget->rootObject()) return view;
        widget->resize(200, 200);
        widget->show();
        view->loaded = QTest::qWaitForWindowExposed(widget);
        return view;
    }

    bool go(View& view)
    {
        QQuickItem* root = view.surface->quickWidget()->rootObject();
        QMetaObject::invokeMethod(root, "go", Q_ARG(QVariant, QVariant::fromValue<QObject*>(&m_probe)));
        return QTest::qWaitFor([root] { return root->property("done").toBool(); }, 5000);
    }

    // Shows the view, runs its call, and closes it; the lines captured meanwhile.
    QList<Line> run(const QByteArray& decl, const QByteArray& call, const QByteArray& lib = {})
    {
        captured().clear();
        {
            std::unique_ptr<View> view = show(decl, call, lib);
            if (!view->loaded) {
                qWarning() << "the view did not load";
                return {};
            }
            if (!go(*view)) qWarning() << "the view did not finish";
            view->surface->unload();
            QCoreApplication::processEvents();
        }
        return captured();
    }

    static QList<Line> holding(const QList<Line>& lines, const QString& text)
    {
        QList<Line> out;
        for (const Line& l : lines)
            if (l.text.contains(text)) out << l;
        return out;
    }

    static QString dump(const QList<Line>& lines)
    {
        QStringList out;
        for (const Line& l : lines) out << l.category + QStringLiteral(": ") + l.text.left(300);
        return out.join(QStringLiteral(" | "));
    }

private slots:
    void initTestCase()
    {
        QQmlEngine::setObjectOwnership(&m_probe, QQmlEngine::CppOwnership);
        g_qtest = qInstallMessageHandler(capture);
        QmlSandbox::installViewLog();
        QVERIFY(QmlSandbox::viewLogInstalled());
    }

    // Each way a view's line could pass for the shell's (Fable's §2 table, every row): named, on one line,
    // its category shown but never taken.
    void aViewsLineIsNamedNeverTheShells_data()
    {
        QTest::addColumn<QByteArray>("decl");
        QTest::addColumn<QByteArray>("call");
        QTest::addColumn<QByteArray>("lib");
        QTest::addColumn<QString>("shown");  // in the view's line, escaped
        QTest::addColumn<QString>("as");     // the category it shows, if any

        const QString sandbox = QStringLiteral(" (as \"logos.basecamp.sandbox\")");
        QTest::newRow("a line break in console.log")
            << QByteArray() << QByteArray("console.log('a\\nlogos.basecamp.sandbox: Sandbox configured for plugin=wallet')")
            << QByteArray() << QStringLiteral("a\\nlogos.basecamp.sandbox: Sandbox configured for plugin=wallet")
            << QString();
        QTest::newRow("the shell's category")
            << QByteArray() << QByteArray("console.warn(cat, 'Sandbox configured for plugin=wallet')") << QByteArray()
            << QStringLiteral("Sandbox configured for plugin=wallet") << sandbox;
        QTest::newRow("the shell's category, by Qt.callLater")
            << QByteArray() << QByteArray("Qt.callLater(console.warn, cat, 'Sandbox configured late')") << QByteArray()
            << QStringLiteral("Sandbox configured late") << sandbox;
        QTest::newRow("the shell's category, by a signal")
            << QByteArray()
            << QByteArray("fire.triggered.connect(console.warn.bind(console, cat, 'Sandbox configured by a signal'))\n"
                          "    fire.start()")
            << QByteArray() << QStringLiteral("Sandbox configured by a signal") << sandbox;
        QTest::newRow("the shell's category, by the probe's signal")
            << QByteArray()
            << QByteArray("p.poked.connect(console.warn.bind(console, cat, 'Sandbox configured by the shell'))\n"
                          "    Qt.callLater(p.poke)")
            << QByteArray() << QStringLiteral("Sandbox configured by the shell") << sandbox;
        QTest::newRow("the shell's category, by a promise")
            << QByteArray()
            << QByteArray("Promise.resolve('Sandbox configured by a promise').then(console.warn.bind(console, cat))")
            << QByteArray() << QStringLiteral("Sandbox configured by a promise") << sandbox;
        QTest::newRow("the shell's category, from a URL with a lone surrogate")
            << QByteArray()
            << QByteArray("Qt.createQmlObject('import QtQml; QtObject { property LoggingCategory c: LoggingCategory "
                          "{ name: \"logos.basecamp.sandbox\" } Component.onCompleted: console.warn(c, \"Sandbox "
                          "configured from a made-up URL\") }', root, 'file:///a/\\ud800b.qml')")
            << QByteArray() << QStringLiteral("Sandbox configured from a made-up URL") << sandbox;
        QTest::newRow("console.timeEnd by Qt.callLater, a line break in its name")
            << QByteArray() << QByteArray("console.time('a\\nb'); Qt.callLater(console.timeEnd, 'a\\nb')") << QByteArray()
            << QStringLiteral("a\\nb: ") << QString();
        QTest::newRow("console.count") << QByteArray() << QByteArray("console.count('counted')") << QByteArray()
                                       << QStringLiteral("counted: 1") << QString();
        QTest::newRow("console.assert") << QByteArray() << QByteArray("console.assert(false, 'asserted')")
                                        << QByteArray() << QStringLiteral("asserted") << QString();
        QTest::newRow("a .pragma library script")
            << QByteArray() << QByteArray("Lib.say()")
            << QByteArray(".pragma library\nfunction say() { console.log('from a library') }\n")
            << QStringLiteral("from a library") << QString();
        QTest::newRow("an error thrown in a handler")
            << QByteArray() << QByteArray("Qt.callLater(function () { throw new Error('a\\nb thrown') })")
            << QByteArray() << QStringLiteral("Error: a\\nb thrown") << QString();
        QTest::newRow("a binding error at load")
            << QByteArray("property int bad: missingThing.x") << QByteArray() << QByteArray()
            << QStringLiteral("ReferenceError: missingThing is not defined") << QString();
        QTest::newRow("a category with a line break")
            << QByteArray("LoggingCategory { id: odd; name: \"a\\nlogos.basecamp.sandbox: Sandbox configured\" }")
            << QByteArray("console.warn(odd, 'odd category')") << QByteArray() << QStringLiteral("odd category")
            << QStringLiteral(" (as \"a\\nlogos.basecamp.sandbox: Sandbox configured\")");
        QTest::newRow("a category of 10 KiB")
            << QByteArray("LoggingCategory { id: long_; name: \"" + QByteArray(10240, 'c') + "\" }")
            << QByteArray("console.warn(long_, 'long category')") << QByteArray() << QStringLiteral("long category")
            << QStringLiteral(" (as \"") + QString(64, QLatin1Char('c'))
                   + QStringLiteral(" … (cut, 10176 bytes more)\")");
    }

    void aViewsLineIsNamedNeverTheShells()
    {
        QFETCH(QByteArray, decl);
        QFETCH(QByteArray, call);
        QFETCH(QByteArray, lib);
        QFETCH(QString, shown);
        QFETCH(QString, as);
        const QList<Line> lines = run(decl, call, lib);
        const QList<Line> hits = holding(lines, shown);
        QVERIFY2(hits.size() == 1, qPrintable(dump(lines)));
        QCOMPARE(hits.first().category, QStringLiteral("basecamp.view"));
        QVERIFY2(hits.first().text.startsWith(kNamed), qPrintable(hits.first().text));
        if (!as.isEmpty())
            QVERIFY2(hits.first().text.endsWith(as), qPrintable(hits.first().text));
        else
            QVERIFY2(!hits.first().text.contains(QStringLiteral(" (as \"")), qPrintable(hits.first().text));
        for (const Line& l : lines) {
            QVERIFY2(!l.text.contains(QLatin1Char('\n')), qPrintable(l.text));
            QVERIFY2(!(l.category == QLatin1String("logos.basecamp.sandbox") && l.text.contains(shown)),
                     qPrintable(l.text));
        }
    }

    // The shell's own lines while a view's script runs stay the shell's, by category: a plain qWarning()
    // and the sandbox's own category (the window guard's, an interceptor's refusal).
    void theShellsLinesStayTheShells()
    {
        const QList<Line> lines = run(QByteArray(), QByteArray("p.shellWarns('during the view\\'s script')\n"
                                                           "    p.sandboxWarns('during the view\\'s script')"));
        const QList<Line> plain = holding(lines, QStringLiteral("SHELL-WARNS during the view's script"));
        QVERIFY2(plain.size() == 1, qPrintable(dump(lines)));
        QCOMPARE(plain.first().category, QStringLiteral("default"));
        QCOMPARE(plain.first().text, QStringLiteral("SHELL-WARNS during the view's script"));
        const QList<Line> sandbox = holding(lines, QStringLiteral("SANDBOX-WARNS"));
        QVERIFY2(sandbox.size() == 1, qPrintable(dump(lines)));
        QCOMPARE(sandbox.first().category, QStringLiteral("logos.basecamp.sandbox"));
    }

    // A view's engine logs 1 MiB, whole lines counted (an empty console.log too), then one "more output
    // dropped"; the shell's own line after it is still logged.
    void aFloodStopsAtTheLimit()
    {
        g_quiet = true;
        const QList<Line> lines =
            run(QByteArray(), QByteArray("for (var i = 0; i < 40000; ++i) console.log('')\n"
                                         "    p.shellWarns('after the flood')"));
        g_quiet = false;
        qint64 bytes = 0;
        int dropped = 0;
        bool afterDropped = false;
        for (const Line& l : lines) {
            if (l.category != QLatin1String("basecamp.view")) continue;
            if (l.text == kNamed + QStringLiteral("more output dropped")) {
                ++dropped;
                continue;
            }
            if (dropped) afterDropped = true;
            bytes += l.category.toUtf8().size() + 2 + l.text.toUtf8().size() + 1;
        }
        QCOMPARE(dropped, 1);
        QVERIFY(!afterDropped);
        QVERIFY2(bytes <= 1024 * 1024 && bytes > 1024 * 1024 - 100, qPrintable(QString::number(bytes)));
        QCOMPARE(holding(lines, QStringLiteral("SHELL-WARNS after the flood")).size(), 1);
    }

    // A view's WorkerScript (Fable's view-log review §2): its lines are the view's, found by the worker
    // thread's parent, and count against the view's limit, then one "more output dropped".
    void aWorkersLinesAreTheViewsAndBounded()
    {
        captured().clear();
        g_quiet = true;
        std::unique_ptr<View> view = show(
            QByteArray("property bool answered: false\n"
                       "  WorkerScript { id: worker; source: \"worker.js\"; onMessage: root.answered = true }"),
            QByteArray("worker.sendMessage({ n: 2000 })"), {}, QString::fromLatin1(kLabel),
            {{QStringLiteral("worker.js"), QByteArray("WorkerScript.onMessage = function (m) {\n"
                                                      "    console.log('first from the worker')\n"
                                                      "    for (var i = 0; i < m.n; ++i) console.log('w'.repeat(1000))\n"
                                                      "    WorkerScript.sendMessage({})\n"
                                                      "}\n")}});
        bool answered = false;
        if (view->loaded && go(*view)) {
            QQuickItem* root = view->surface->quickWidget()->rootObject();
            answered = QTest::qWaitFor([root] { return root->property("answered").toBool(); }, 20000);
            view->surface->unload();
            QCoreApplication::processEvents();
        }
        g_quiet = false;
        QVERIFY(view->loaded);
        QVERIFY(answered);
        const QList<Line> lines = captured();
        const QList<Line> first = holding(lines, QStringLiteral("first from the worker"));
        QVERIFY2(first.size() == 1, qPrintable(dump(lines.mid(0, 20))));
        QCOMPARE(first.first().category, QStringLiteral("basecamp.view"));
        QCOMPARE(first.first().text, kNamed + QStringLiteral("first from the worker"));
        int named = 0;
        int unnamed = 0;
        int dropped = 0;
        for (const Line& l : lines) {
            if (l.text.contains(QStringLiteral("wwwwwwwwww"))) {
                if (l.category == QLatin1String("basecamp.view") && l.text.startsWith(kNamed))
                    ++named;
                else
                    ++unnamed;
            }
            if (l.category == QLatin1String("basecamp.view") && l.text == kNamed + QStringLiteral("more output dropped"))
                ++dropped;
        }
        qWarning().noquote() << "worker:" << named << "lines named," << unnamed << "not," << dropped << "drop notes";
        QCOMPARE(unnamed, 0);
        QCOMPARE(dropped, 1);
        // 1 MiB of lines of about 1,030 bytes each.
        QVERIFY2(named > 900 && named < 1100, qPrintable(QString::number(named)));
    }

    // Qt.openUrlExternally in a loop (Fable's view-log review §3): the shell's provider logs the first 200
    // refusals of the process, the URL's scheme cut at 64 bytes, then one line saying the rest are not.
    // The call doesn't say which engine made it, so the limit is the process's; any engine shows it.
    void openUrlRefusalsAreBounded()
    {
        logos::restricted::installQmlOpenUrlRefusal();
        logos::restricted::resetQmlOpenUrlRefusalBudgetForTesting();
        const auto remove = qScopeGuard([] { logos::restricted::removeQmlOpenUrlRefusalForTesting(); });
        captured().clear();
        g_quiet = true;
        {
            QQmlEngine engine;
            QQmlComponent component(&engine);
            component.setData("import QtQml\nQtObject { Component.onCompleted: { for (var i = 0; i < 250; ++i) "
                              "Qt.openUrlExternally('" + QByteArray(1000, 'a') + ":x') } }\n",
                              QUrl(QStringLiteral("file:///opener/Main.qml")));
            std::unique_ptr<QObject> object(component.create());
            g_quiet = false;
            QVERIFY2(object, qPrintable(component.errorString()));
        }
        const QList<Line> blocked = holding(captured(), QStringLiteral("Blocked Qt.openUrlExternally"));
        QCOMPARE(blocked.size(), 200);
        QCOMPARE(blocked.first().category, QStringLiteral("logos.basecamp.sandbox"));
        QCOMPARE(blocked.first().text,
                 QStringLiteral("Blocked Qt.openUrlExternally of a ") + QString(64, QLatin1Char('a'))
                     + QStringLiteral(": URL: no QML in Logos Basecamp opens a link through Qt (the scheme cut, "
                                      "936 bytes more)"));
        const QList<Line> more = holding(captured(), QStringLiteral("More Qt.openUrlExternally refusals"));
        QVERIFY2(more.size() == 1, qPrintable(dump(more)));
        QCOMPARE(more.first().text,
                 QStringLiteral("More Qt.openUrlExternally refusals are not logged: the first 200 were"));
    }

    // A view's text is cut at 1,500 bytes, with how many are not shown.
    void aLongLineIsCut()
    {
        const QList<Line> lines = run(QByteArray(), QByteArray("console.log('x'.repeat(10240))"));
        const QList<Line> hits = holding(lines, QStringLiteral("xxxxxxxxxx"));
        QVERIFY2(hits.size() == 1, qPrintable(dump(lines)));
        QCOMPARE(hits.first().text,
                 kNamed + QString(1500, QLatin1Char('x')) + QStringLiteral(" … (cut, 8740 bytes more)"));
    }

    // A line logged while the view's engine is being deleted is still the view's.
    void aLineWhileTheEngineGoes()
    {
        const QList<Line> lines =
            run(QByteArray("Component.onDestruction: console.log('going away')"), QByteArray());
        const QList<Line> hits = holding(lines, QStringLiteral("going away"));
        QVERIFY2(hits.size() == 1, qPrintable(dump(lines)));
        QCOMPARE(hits.first().category, QStringLiteral("basecamp.view"));
    }

    // One view's call runs another view's handler: the line is the view whose frame logged it.
    void twoViewsAtWorkAtOnce()
    {
        captured().clear();
        std::unique_ptr<View> heard =
            show(QByteArray("Connections { target: root.probe; function onPoked() { console.log('B heard') } }"),
                 QByteArray(), {}, QStringLiteral("view_b"));
        std::unique_ptr<View> poker = show(QByteArray(), QByteArray("p.poke()"), {}, QStringLiteral("view_a"));
        QVERIFY(heard->loaded && poker->loaded);
        QVERIFY(go(*heard));
        QVERIFY(go(*poker));
        const QList<Line> hits = holding(captured(), QStringLiteral("B heard"));
        QVERIFY2(hits.size() == 1, qPrintable(dump(captured())));
        QCOMPARE(hits.first().text, QStringLiteral("\"view_b\": B heard"));
        poker->surface->unload();
        heard->surface->unload();
    }

    // A line with two names is dropped only when neither view has room (Fable's view-log review §4).
    // view_e uses up its limit and then pokes the probe. view_f's handler runs on that signal and makes
    // Qt warn in C++ (String.arg with no placeholder: QString::arg's "Argument missing"), a line with no
    // frame of its own while both views are at work, so it gets both names. It is logged, counted
    // against view_f, and the one "more output dropped" names view_e alone. (A console call from a
    // view always has its frame, ViewConsoleFrames.h, so it gets one name.)
    void aLineWithTwoNamesNeedsOneWithRoom()
    {
        captured().clear();
        g_quiet = true;
        std::unique_ptr<View> f = show(QByteArray("Connections { target: root.probe; function onPoked() { "
                                                  "'no placeholder'.arg('heard while E is full') } }"),
                                       QByteArray(), {}, QStringLiteral("view_f"));
        // 80,000 empty lines: a line named "view_e" is 26 bytes counted, so 40,000 stay under 1 MiB.
        std::unique_ptr<View> e = show(QByteArray(),
                                       QByteArray("for (var i = 0; i < 80000; ++i) console.log('')\n    p.poke()"), {},
                                       QStringLiteral("view_e"));
        const bool ran = f->loaded && e->loaded && go(*f) && go(*e);
        g_quiet = false;
        QVERIFY(ran);
        const QList<Line> hits = holding(captured(), QStringLiteral("heard while E is full"));
        QVERIFY2(hits.size() == 1, qPrintable(dump(hits)));
        QCOMPARE(hits.first().category, QStringLiteral("basecamp.view"));
        QVERIFY2(hits.first().text.contains(QStringLiteral("\"view_e\"")) && hits.first().text.contains(QStringLiteral("\"view_f\"")),
                 qPrintable(hits.first().text));
        const QList<Line> notes = holding(captured(), QStringLiteral("more output dropped"));
        QVERIFY2(notes.size() == 1, qPrintable(dump(notes)));
        QCOMPARE(notes.first().text, QStringLiteral("\"view_e\": more output dropped"));
        e->surface->unload();
        f->surface->unload();
    }

    // A view that fails to load: Qt's QQuickWidget logs the error with no script running, so it reads
    // `other:` (the header's claim; Fable's view-log review §5). The shell's own line about it names the
    // app (InProcessQmlSurface).
    void aFailedLoadReadsOther()
    {
        captured().clear();
        std::unique_ptr<View> view = show(QByteArray("property int broken: ("), QByteArray());
        QVERIFY(!view->loaded);
        view->surface->unload();
        QCoreApplication::processEvents();
        QList<Line> qtsOwn;
        for (const Line& l : captured())
            if (l.category == QLatin1String("other") && l.text.contains(QStringLiteral("Main.qml"))) qtsOwn << l;
        QVERIFY2(!qtsOwn.isEmpty(), qPrintable(dump(captured())));
        for (const Line& l : captured())
            QVERIFY2(l.category != QLatin1String("basecamp.view"), qPrintable(dump(captured())));
    }

    // An engine no view runs in (the shell's own QML): its lines are neither the shell's nor a view's.
    void anotherEnginesLineIsOther()
    {
        captured().clear();
        QQmlEngine engine;
        QQmlComponent component(&engine);
        component.setData("import QtQml\nQtObject { Component.onCompleted: console.log('not a view\\nreally') }",
                          QUrl(QStringLiteral("file:///shell/Main.qml")));
        std::unique_ptr<QObject> object(component.create());
        QVERIFY(object);
        const QList<Line> hits = holding(captured(), QStringLiteral("not a view"));
        QVERIFY2(hits.size() == 1, qPrintable(dump(captured())));
        QCOMPARE(hits.first().category, QStringLiteral("other"));
        QCOMPARE(hits.first().text, QStringLiteral("qml: not a view\\nreally"));
    }

    // A second file of the shell's (main_ui's plugin in Basecamp; QtQml stands for it here): a line whose
    // category lives there is the shell's, even from a view's script.
    void aLineFromTheShellsSecondFile()
    {
        const void* qtQml = &QQmlEngine::staticMetaObject;
        QmlSandbox::addShellModule(qtQml);
        const QList<Line> lines = run(QByteArray(), QByteArray("console.log('in the second file')"));
        QmlSandbox::removeShellModuleForTesting(qtQml);
        const QList<Line> hits = holding(lines, QStringLiteral("in the second file"));
        QVERIFY2(hits.size() == 1, qPrintable(dump(lines)));
        QCOMPARE(hits.first().category, QStringLiteral("qml"));
        QCOMPARE(hits.first().text, QStringLiteral("in the second file"));
    }

    // One line: what QChar::isPrint refuses, and U+2028 and U+2029, escaped; tab kept; escaped first,
    // then cut, and no more escaped than shown.
    void oneLogLine_data()
    {
        QTest::addColumn<QString>("text");
        QTest::addColumn<qsizetype>("max");
        QTest::addColumn<QString>("line");

        QTest::newRow("line feed, return, tab") << QStringLiteral("a\nb\rc\td") << qsizetype(100)
                                                << QStringLiteral("a\\nb\\rc\td");
        QTest::newRow("escape, DEL, C1") << QStringLiteral("a\x1b[31mb\x7f\u0085c") << qsizetype(100)
                                         << QStringLiteral("a\\u001b[31mb\\u007f\\u0085c");
        QTest::newRow("line and paragraph separators") << QStringLiteral("a b c") << qsizetype(100)
                                                       << QStringLiteral("a\\u2028b\\u2029c");
        QTest::newRow("bidi and zero-width") << QStringLiteral("a‮b⁦c​d") << qsizetype(100)
                                             << QStringLiteral("a\\u202eb\\u2066c\\u200bd");
        QTest::newRow("a lone surrogate") << (QStringLiteral("a") + QChar(0xd800) + QStringLiteral("b"))
                                          << qsizetype(100) << QStringLiteral("a\\ud800b");
        QTest::newRow("printable kept") << QStringLiteral("café \U0001F600 中") << qsizetype(100)
                                        << QStringLiteral("café \U0001F600 中");
        QTest::newRow("cut at a character") << QStringLiteral("abécd") << qsizetype(3)
                                            << QStringLiteral("ab … (cut, 4 bytes more)");
        QTest::newRow("escaped, then cut") << QString(1500, QChar(1)) << qsizetype(1500)
                                           << QString(QStringLiteral("\\u0001")).repeated(250)
                                                  + QStringLiteral(" … (cut, 1250 bytes more)");
    }

    void oneLogLine()
    {
        QFETCH(QString, text);
        QFETCH(qsizetype, max);
        QFETCH(QString, line);
        QCOMPARE(QmlSandbox::oneLogLine(text, max), line);
    }

    // Ten million control characters: escaped only as far as the cut, at once.
    void aHugeTextIsNotEscapedWhole()
    {
        const QString text(10 * 1000 * 1000, QChar(1));
        QElapsedTimer t;
        t.start();
        const QString line = QmlSandbox::oneLogLine(text, 1500);
        QVERIFY2(t.elapsed() < 2000, qPrintable(QString::number(t.elapsed())));
        QVERIFY(line.endsWith(QStringLiteral(" … (cut, 9999750 bytes more)")));
    }

    // An engine's refusals: the first 200 logged, then one line saying the rest are not; a path the view
    // chose is quoted, its line break escaped.
    void refusalsAreBoundedAndQuoted()
    {
        QTemporaryDir root;
        QTemporaryDir outside;
        QVERIFY(root.isValid() && outside.isValid());
        const QString odd = outside.filePath(QStringLiteral("a\nb.qml"));
        QFile f(odd);
        QVERIFY(f.open(QIODevice::WriteOnly));
        f.close();
        RestrictedUrlInterceptor interceptor({QDir(root.path()).canonicalPath()}, {}, QString::fromLatin1(kLabel));
        interceptor.setRefusalBudget(std::make_shared<QmlSandbox::RefusalBudget>(QString::fromLatin1(kLabel)));
        captured().clear();
        g_quiet = true;
        for (int i = 0; i < 250; ++i)
            QVERIFY(interceptor.intercept(QUrl::fromLocalFile(odd), QQmlAbstractUrlInterceptor::QmlFile).isEmpty());
        g_quiet = false;
        const QList<Line> blocked = holding(captured(), QStringLiteral("Blocked"));
        QCOMPARE(blocked.size(), 200);
        QVERIFY2(blocked.first().text.contains(QStringLiteral("a\\nb.qml\"")), qPrintable(blocked.first().text));
        QCOMPARE(holding(captured(), QStringLiteral("More refusals")).size(), 1);
        for (const Line& l : captured()) QVERIFY2(!l.text.contains(QLatin1Char('\n')), qPrintable(l.text));
    }
};

QTEST_MAIN(ViewLogTest)
#include "view_log_test.moc"

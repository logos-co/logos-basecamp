// srcdeps: views/IViewSurfaceHost.h views/InProcessQmlSurface.h views/InProcessQmlSurface.cpp views/ShellViewHost.cpp views/ShellPromptDialog.cpp lcn/ViewConnection.cpp lcn/DaemonCtlClient.cpp lcn/ViewPairs.cpp QmlHotReload.cpp restricted/QmlSandbox.cpp restricted/ViewConsoleFrames.cpp restricted/ViewLog.cpp restricted/DenyAllNAMFactory.cpp restricted/DenyAllNetworkAccessManager.cpp restricted/DenyAllReply.cpp restricted/RestrictedUrlInterceptor.cpp restricted/SandboxImages.cpp restricted/SandboxLogging.cpp views/HostControlFrames.cpp
// libdeps: Qt6::QmlPrivate Qt6::GuiPrivate

#include "../app/restricted/ViewConsoleFrames.h"
#include "../app/views/InProcessQmlSurface.h"

#include <QApplication>
#include <QFile>
#include <QFileInfo>
#include <QQuickItem>
#include <QQuickWidget>
#include <QScopeGuard>
#include <QTemporaryDir>
#include <QtTest>

using namespace logos::views;

// A view's console calls with no JavaScript frame under them. Qt 6.10.2's console.count, assert,
// profile, profileEnd and trace read the calling frame without checking that there is one. When Qt
// calls one itself (Qt.callLater, a signal connected straight to it, a promise's then, a bound copy),
// there is none, and the process dies: with a view shown in the shell, as on the Mac and Windows,
// Basecamp itself. Each row is a view shown as the shell shows one that makes such a call. This test
// process stands for the shell: it must still be running, the view's later timer must still fire, and
// what the call logs must still be logged, from the frame the shell gives it (ViewConsoleFrames.h). A
// call from the view's own code keeps the view's file, as without the shell's members.
class ViewConsoleTest : public QObject {
    Q_OBJECT

    struct Seen {
        bool framed = false;  // the engine's console members are the shell's
        bool after = false;   // the view's timer fired after the call
        QStringList said;     // what was logged meanwhile, as "message @ file:line"
    };

    static QStringList& said()
    {
        static QStringList lines;
        return lines;
    }

    Seen run(const QByteArray& call)
    {
        Seen seen;
        QTemporaryDir tmp;
        if (!tmp.isValid()) return seen;
        const QString qmlPath = tmp.filePath(QStringLiteral("Main.qml"));
        QFile f(qmlPath);
        if (!f.open(QIODevice::WriteOnly)) return seen;
        f.write("import QtQuick\n"
                "Item { id: root; width: 200; height: 200\n"
                "  property bool after: false\n"
                "  Timer { id: fire; interval: 10 }\n"
                "  Timer { id: later; interval: 300; onTriggered: root.after = true }\n"
                "  function go() {\n    "
                + call
                + "\n    later.start() } }\n");
        f.close();

        static QtMessageHandler previous = nullptr;
        said().clear();
        previous = qInstallMessageHandler([](QtMsgType type, const QMessageLogContext& ctx, const QString& msg) {
            said() << QStringLiteral("%1 @ %2:%3").arg(msg, QString::fromUtf8(ctx.file)).arg(ctx.line);
            if (previous) previous(type, ctx, msg);
        });
        const auto unhook = qScopeGuard([] { qInstallMessageHandler(previous); });

        InProcessQmlSurface surface;
        ViewSurfaceSpec spec;
        spec.appName = QStringLiteral("console_probe");
        spec.installDir = tmp.path();
        spec.qmlViewPath = qmlPath;
        surface.load(spec);
        QQuickWidget* widget = surface.quickWidget();
        if (!widget || !widget->rootObject()) {
            qWarning() << "the view did not load" << (widget ? widget->errors() : QList<QQmlError>{});
            return seen;
        }
        seen.framed = ::QmlSandbox::consoleCallsHaveAFrame(widget->engine());
        widget->resize(200, 200);
        widget->show();
        if (!QTest::qWaitForWindowExposed(widget)) return seen;
        QMetaObject::invokeMethod(widget->rootObject(), "go");
        (void)QTest::qWaitFor([widget] { return widget->rootObject()->property("after").toBool(); }, 3000);
        seen.after = widget->rootObject()->property("after").toBool();
        seen.said = said();
        surface.unload();
        QCoreApplication::processEvents();
        return seen;
    }

private slots:
    void aViewsFramelessConsoleCallLeavesTheShellUp_data()
    {
        QTest::addColumn<QByteArray>("call");
        QTest::addColumn<QString>("logged");  // a line the call still logs, if any
        QTest::addColumn<QString>("from");    // the file of that line
        // QJSEngine::evaluate makes the frame's name a file URL.
        const QString frame = QStringLiteral(" @ file:basecamp-console-frame:");
        const QString view = QStringLiteral("Main.qml:");

        QTest::newRow("Qt.callLater(console.count)")
            << QByteArray("Qt.callLater(console.count, 'frameless')") << QStringLiteral("frameless: 1") << frame;
        QTest::newRow("Qt.callLater(console.assert), false")
            << QByteArray("Qt.callLater(console.assert, false, 'frameless assert')")
            << QStringLiteral("frameless assert") << frame;
        QTest::newRow("Qt.callLater(console.trace)") << QByteArray("Qt.callLater(console.trace)") << QString() << QString();
        QTest::newRow("Qt.callLater(console.profile)")
            << QByteArray("Qt.callLater(console.profile)") << QString() << QString();
        QTest::newRow("Qt.callLater(console.profileEnd)")
            << QByteArray("Qt.callLater(console.profileEnd)") << QString() << QString();
        QTest::newRow("a signal connected to console.count")
            << QByteArray("fire.triggered.connect(console.count); fire.start()") << QString() << QString();
        QTest::newRow("a promise's then")
            << QByteArray("Promise.resolve('promised').then(console.count)") << QStringLiteral("promised: 1") << frame;
        QTest::newRow("a bound copy through Qt.callLater")
            << QByteArray("Qt.callLater(console.count.bind(null, 'bound'))") << QStringLiteral("bound: 1") << frame;
        QTest::newRow("Qt.callLater(console.log)")
            << QByteArray("Qt.callLater(console.log, 'frameless log')") << QStringLiteral("frameless log") << frame;
        // Controls: a call from the view's own code has its frame, and Qt's lock on the console stays.
        QTest::newRow("control: a direct call")
            << QByteArray("console.count('direct')") << QStringLiteral("direct: 1") << view;
        QTest::newRow("control: a direct console.log")
            << QByteArray("console.log('direct log')") << QStringLiteral("direct log") << view;
        QTest::newRow("control: the view cannot replace console.count")
            << QByteArray("try { console.count = function () { console.log('replaced') } } catch (e) {}\n"
                          "    console.count('locked')")
            << QStringLiteral("locked: 1") << view;
        QTest::newRow("control: the member keeps its name and Qt's lock")
            << QByteArray("var d = Object.getOwnPropertyDescriptor(console, 'count')\n"
                          "    console.log('named ' + console.count.name + ' ' + d.writable + ' ' + d.configurable)")
            << QStringLiteral("named count false false") << view;
    }

    void aViewsFramelessConsoleCallLeavesTheShellUp()
    {
        QFETCH(QByteArray, call);
        QFETCH(QString, logged);
        QFETCH(QString, from);
        const Seen seen = run(call);
        QVERIFY2(seen.framed, "the view's console members are Qt's own");
        QVERIFY2(seen.after, "the view's timer did not fire after the call");
        if (!logged.isEmpty()) {
            const QStringList lines = seen.said.filter(logged);
            QVERIFY2(lines.size() == 1, qPrintable(seen.said.join(QStringLiteral(" | "))));
            QVERIFY2(lines.first().contains(from), qPrintable(lines.first()));
        }
        QVERIFY2(!seen.said.join(QLatin1Char('\n')).contains(QLatin1String("replaced")),
                 qPrintable(seen.said.join(QStringLiteral(" | "))));
    }
};

QTEST_MAIN(ViewConsoleTest)
#include "view_console_test.moc"

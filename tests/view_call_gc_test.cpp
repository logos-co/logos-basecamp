// Fable's enum + GC rows (native-menus review, addendum; q1 item 5 plan §3), on the Qt Basecamp ships: a
// child process (this binary, --view-call) loads a view sandboxed as Basecamp loads one (logos-qt-host's
// lcn/qt/QmlSandbox.h), which makes one call, collects garbage, runs the event loop once more, collects
// again and exits 0. At Qt 6.10.2 one valid call of Qt.enumValueToString, enumStringToValue or
// enumValueToStrings corrupted memory (an address on the script stack freed as a persistent slot) and the
// process ended at the next garbage collection, Qt's own or the view's gc(): 3 runs of 3 (the owner's Q-F:
// fixed upstream in qtdeclarative 7e1bc819e1, so Basecamp moved to Qt 6.12). logos-qt-host's
// tst_qml_sandbox holds the same rows for the Qt the library pins; these hold the Qt the port ships.
// The setData and loadUrl rows are a known issue: Component.setData or loadUrl on a declared Component,
// then createObject, uses an object index of the old document (QQmlComponentPrivate::clear() keeps
// m_start, Fable's code review of logos-qt-host's item 5, §4): with a new document of one object it ends
// the process at Qt 6.12.1 (setData at 6.10.2 as well), with several it makes the wrong object. A view can
// end the process it runs in; pinned so a Qt that fixes it is noticed (XPASS).

#include "../app/BasecampEmbedder.h"
#include <lcn/qt/QmlSandbox.h>

#include <QFile>
#include <QGuiApplication>
#include <QProcess>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QScopedPointer>
#include <QTemporaryDir>
#include <QTimer>
#include <QtTest/QtTest>

namespace {

// Other.qml beside the view, one object, is a document a call can load.
int viewCallChild(const QString& dir, const QString& decls, const QString& call)
{
    QFile other(dir + QStringLiteral("/Other.qml"));
    if (!other.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 4;
    other.write("import QtQml\nQtObject {}\n");
    other.close();
    const QString view = dir + QStringLiteral("/CallChild.qml");
    QFile f(view);
    if (!f.open(QIODevice::WriteOnly | QIODevice::Truncate)) return 4;
    f.write(QStringLiteral("import QtQuick\n"
                           "Item {\n"
                           "  property string answer: ''\n"
                           "  %1\n"
                           "  Component.onCompleted: {\n"
                           "    answer = String(%2)\n"
                           "    gc()\n"
                           "    Qt.callLater(function () { gc(); console.warn('VIEW-CALL ' + answer); Qt.exit(0) })\n"
                           "  }\n"
                           "}\n")
                .arg(decls, call)
                .toUtf8());
    f.close();
    QQmlEngine engine;
    ::lcn::qt::sandbox::configure(&engine, dir, view, /*appLibDir=*/QString());
    QObject::connect(&engine, &QQmlEngine::exit, QCoreApplication::instance(), &QCoreApplication::exit);
    QQmlComponent component(&engine, QUrl::fromLocalFile(view));
    QScopedPointer<QObject> obj(component.create());
    if (obj.isNull()) {
        qWarning().noquote() << component.errorString();
        return 2;
    }
    QTimer::singleShot(10000, QCoreApplication::instance(), [] { QCoreApplication::exit(3); });
    return QCoreApplication::exec();
}

}  // namespace

class ViewCallGcTest : public QObject {
    Q_OBJECT

private slots:
    void aViewCallThenAGarbageCollectionLeavesTheProcessUp_data()
    {
        QTest::addColumn<QString>("decls");
        QTest::addColumn<QString>("call");
        QTest::addColumn<QString>("answer");
        QTest::addColumn<bool>("knownCrash");
        QTest::newRow("Qt.enumValueToString") << QString() << QStringLiteral("Qt.enumValueToString(Image.Status, Image.Ready)")
                                              << QStringLiteral("Ready") << false;
        QTest::newRow("Qt.enumStringToValue") << QString() << QStringLiteral("Qt.enumStringToValue(Image.Status, \"Ready\")")
                                              << QStringLiteral("1") << false;
        QTest::newRow("Qt.enumValueToStrings") << QString() << QStringLiteral("Qt.enumValueToStrings(Image.Status, Image.Ready)")
                                               << QStringLiteral("Ready") << false;
        QTest::newRow("Component.setData on a declared Component")
            << QStringLiteral("property Component c: Component { QtObject {} }")
            << QStringLiteral("(c.setData(\"import QtQml\\nQtObject {}\\n\", Qt.resolvedUrl(\"x.qml\")), "
                              "c.createObject(null) !== null)")
            << QStringLiteral("true") << true;
        QTest::newRow("Component.loadUrl on a declared Component")
            << QStringLiteral("property Component c: Component { QtObject {} }")
            << QStringLiteral("(c.loadUrl(Qt.resolvedUrl(\"Other.qml\")), c.createObject(null) !== null)")
            << QStringLiteral("true") << true;
    }
    void aViewCallThenAGarbageCollectionLeavesTheProcessUp()
    {
        QFETCH(QString, decls);
        QFETCH(QString, call);
        QFETCH(QString, answer);
        QFETCH(bool, knownCrash);
        QTemporaryDir dir;
        QVERIFY(dir.isValid());
        QProcess p;
        p.setProcessChannelMode(QProcess::MergedChannels);
        QProcessEnvironment env = QProcessEnvironment::systemEnvironment();
        env.insert(QStringLiteral("QT_FORCE_STDERR_LOGGING"), QStringLiteral("1"));
        p.setProcessEnvironment(env);
        p.start(QCoreApplication::applicationFilePath(), {QStringLiteral("--view-call"), dir.path(), decls, call});
        const bool ended = p.waitForFinished(30000);
        if (!ended) p.kill();
        const QString out = QString::fromUtf8(p.readAll());
        const QString end = !ended ? QStringLiteral("hung")
                            : p.exitStatus() == QProcess::CrashExit ? QStringLiteral("crashed")
                                                                    : QStringLiteral("exit %1").arg(p.exitCode());
        qWarning().noquote() << call << "->" << end << out.right(300);
        if (knownCrash)
            QEXPECT_FAIL("", "known issue: a view can end the process it runs in (Qt 6.12.1, see above)", Abort);
        QVERIFY2(end == QLatin1String("exit 0") && out.contains(QStringLiteral("VIEW-CALL ") + answer),
                 qPrintable(QStringLiteral("a view's call and a garbage collection ended the process: ") + end
                            + QLatin1Char('\n') + out));
    }
};

int main(int argc, char* argv[])
{
    ::lcn::qt::setEmbedderNames(basecampEmbedderNames());
    if (argc == 5 && qstrcmp(argv[1], "--view-call") == 0) {
        QGuiApplication app(argc, argv);
        return viewCallChild(QString::fromLocal8Bit(argv[2]), QString::fromLocal8Bit(argv[3]),
                             QString::fromLocal8Bit(argv[4]));
    }
    QGuiApplication app(argc, argv);
    ViewCallGcTest tc;
    QTEST_SET_MAIN_SOURCE_PATH
    return QTest::qExec(&tc, argc, argv);
}

#include "view_call_gc_test.moc"

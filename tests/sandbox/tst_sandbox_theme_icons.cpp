// A theme's icon pack in an app's view: Basecamp's sandbox as PluginLoader sets
// it up, with the design system compiled in as Basecamp has it. Its own binary,
// so tst_qml_sandbox's escape tests keep a process without the design system.

#include <QtTest>

#include <QDir>
#include <QFile>
#include <QQmlComponent>
#include <QQmlEngine>
#include <QRegularExpression>
#include <QTemporaryDir>
#include <QUrl>

#include <memory>

#include <ThemeManager.h>

#include "restricted/QmlSandbox.h"

namespace {

QString workRoot()
{
    if (const QByteArray fromEnv = qgetenv("SANDBOX_TEST_TMPDIR"); !fromEnv.isEmpty())
        return QString::fromLocal8Bit(fromEnv);
    return QDir::tempPath();
}

enum ImageStatus { Null, Ready, Loading, Error };

} // namespace

class SandboxThemeIconsTest : public QObject
{
    Q_OBJECT

private slots:
    // The pack's icon shows in a sandboxed view, and the design system's own
    // again once the theme goes back.
    void sandboxedViewShowsThemeIcons()
    {
        QTemporaryDir themes(workRoot() + QStringLiteral("/tst_theme_icons-XXXXXX"));
        QTemporaryDir app(workRoot() + QStringLiteral("/tst_theme_icons_app-XXXXXX"));
        QVERIFY(themes.isValid() && app.isValid());
        Logos::ThemeManager manager(themes.path());
        const QVariantMap installed = manager.install(QUrl::fromLocalFile(QStringLiteral(ICONS_THEME)));
        QVERIFY2(installed.value("ok").toBool(),
                 qPrintable(installed.value("errors").toStringList().join("; ")));
        QVERIFY(manager.select(QStringLiteral("test.icons")));

        // Uncached: engines share Qt's image cache, and this engine's own
        // provider must draw it.
        const QString view = app.path() + QStringLiteral("/view.qml");
        QFile file(view);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("import QtQuick\nimport Logos.Icons\n"
                   "Image { cache: false; sourceSize: Qt.size(24, 24); source: LogosIcons.check }\n");
        file.close();

        QTest::failOnWarning(QRegularExpression(QStringLiteral("Blocked")));
        QQmlEngine engine;
        QmlSandbox::configure(&engine, app.path(), view, /*appLibDir=*/QString());
        engine.setBaseUrl(QUrl::fromLocalFile(app.path() + QLatin1Char('/')));
        QQmlComponent component(&engine, QUrl::fromLocalFile(view));
        std::unique_ptr<QObject> image(component.create());
        QVERIFY2(image, qPrintable(component.errorString()));

        const QUrl pack = image->property("source").toUrl();
        QCOMPARE(pack.scheme(), QStringLiteral("image"));
        QCOMPARE(pack.host(), QStringLiteral("logos-icons"));
        QTRY_COMPARE(image->property("status").toInt(), int(Ready));
        QCOMPARE(image->property("implicitWidth").toReal(), 24.0);

        QVERIFY(manager.select(QStringLiteral("dark")));
        const QUrl own = image->property("source").toUrl();
        QCOMPARE(own.scheme(), QStringLiteral("qrc"));
        QVERIFY2(own.path().endsWith(QStringLiteral("/Logos/Icons/icons/check.svg")), qPrintable(own.toString()));
        QTRY_COMPARE(image->property("status").toInt(), int(Ready));
    }
};

QTEST_MAIN(SandboxThemeIconsTest)
#include "tst_sandbox_theme_icons.moc"

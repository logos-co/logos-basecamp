// srcdeps: utils/ShellPlugin.cpp
//
// A shell that can't be loaded is an answer, not a crash (app/utils/ShellPlugin.h):
// Window then starts Legacy instead (ShellStart::failed). It stopped Basecamp
// with qFatal before.

#include "utils/ShellPlugin.h"

#include <QDir>
#include <QFile>
#include <QLibraryInfo>
#include <QTemporaryDir>
#include <QTest>

class TestShellPlugin : public QObject
{
    Q_OBJECT

private slots:
    void aMissingShellIsAnError()
    {
        QTemporaryDir dir;
        QString error;
        QVERIFY(!loadShellPlugin(dir.filePath(QStringLiteral("shells/gone/main_ui.so")), &error));
        QVERIFY2(error.contains(QLatin1String("can't load")), qPrintable(error));
    }

    void aFileThatIsntALibraryIsAnError()
    {
        QTemporaryDir dir;
        const QString path = shellPluginPath(dir.path(), QStringLiteral("main_ui"));
        QFile file(path);
        QVERIFY(file.open(QIODevice::WriteOnly));
        file.write("not a library");
        file.close();
        QString error;
        QVERIFY(!loadShellPlugin(path, &error));
        QVERIFY2(error.contains(QLatin1String("can't load")), qPrintable(error));
    }

    // A real Qt plugin, Qt's own minimal platform, is not a shell.
    void aPluginThatIsntAShellIsAnError()
    {
        const QDir platforms(QLibraryInfo::path(QLibraryInfo::PluginsPath) + QStringLiteral("/platforms"));
        const QStringList found = platforms.entryList({ QStringLiteral("*qminimal*") }, QDir::Files);
        if (found.isEmpty())
            QSKIP("no qminimal platform plugin here");
        const QString path = platforms.filePath(found.first());
        QString error;
        QVERIFY(!loadShellPlugin(path, &error));
        QVERIFY2(error.contains(QLatin1String("is not a Basecamp shell")), qPrintable(error));
    }

    void aShellIsAFileInThePluginsDirectory()
    {
        const QString path = shellPluginPath(QStringLiteral("/app/plugins"), QStringLiteral("main_ui/main_ui"));
#if defined(Q_OS_WIN)
        QCOMPARE(path, QStringLiteral("/app/plugins/main_ui/main_ui.dll"));
#elif defined(Q_OS_MAC)
        QCOMPARE(path, QStringLiteral("/app/plugins/main_ui/main_ui.dylib"));
#else
        QCOMPARE(path, QStringLiteral("/app/plugins/main_ui/main_ui.so"));
#endif
    }
};

QTEST_GUILESS_MAIN(TestShellPlugin)
#include "shell_plugin_test.moc"

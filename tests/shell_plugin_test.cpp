// srcdeps: utils/ShellPlugin.cpp utils/ShellStart.cpp
//
// A shell that can't be loaded is an answer, not a crash (app/utils/ShellPlugin.h):
// Window then starts Legacy instead (loadShell, ShellStart::failed). It stopped
// Basecamp with qFatal before.

#include "utils/ShellPlugin.h"
#include "utils/ShellStart.h"
#include "IShellView.h"

#include <QDir>
#include <QFile>
#include <QLibraryInfo>
#include <QTemporaryDir>
#include <QTest>

namespace {

// Legacy and one more, as a build that ships a second shell.
const QList<ShellChoice::Shell> kTwo{
    { ShellChoice::legacy(), QStringLiteral("Basecamp Legacy"), QStringLiteral("main_ui/main_ui") },
    { QStringLiteral("tabs"), QStringLiteral("Tabs"), QStringLiteral("shells/tabs/main_ui") },
};

struct FakeView : IShellView {
    QWidget* createShell(IShellHost*) override { return nullptr; }
    void destroyShell(QWidget*) override {}
    int hostAbiVersion() const override { return 0; }
};

// Loads the plugins in `loads`, fails the rest with "<plugin> is broken", and
// writes down what it was asked for.
struct FakeLoader {
    QStringList loads;
    QStringList asked;
    FakeView view;
    ShellLoader loader()
    {
        return [this](const QString& plugin, QString* error) -> IShellView* {
            asked << plugin;
            if (loads.contains(plugin)) return &view;
            *error = plugin + QStringLiteral(" is broken");
            return nullptr;
        };
    }
};

} // namespace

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

    // Window's sequence (window.cpp): the chosen shell doesn't load, so Legacy
    // does, and Settings is told why. The choice stays.
    void aShellThatDoesntLoadGivesWayToLegacy()
    {
        QTemporaryDir dir;
        QVERIFY(ShellStart::choose(dir.path(), QStringLiteral("tabs"), kTwo));
        ShellStart::Inputs in;
        in.userDirectory = dir.path();
        in.shipped = kTwo;
        ShellStart start(in);
        FakeLoader fake;
        fake.loads = QStringList{ QStringLiteral("main_ui/main_ui") };
        QString error;
        QCOMPARE(loadShell(start, fake.loader(), &error, kTwo), &fake.view);
        QCOMPARE(fake.asked, (QStringList{ QStringLiteral("shells/tabs/main_ui"),
                                           QStringLiteral("main_ui/main_ui") }));
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QCOMPARE(start.setAside().value(QStringLiteral("reason")).toString(), QStringLiteral("failed"));
        QCOMPARE(start.setAside().value(QStringLiteral("error")).toString(),
                 QStringLiteral("shells/tabs/main_ui is broken"));
        QCOMPARE(ShellStart::chosen(dir.path(), kTwo), QStringLiteral("tabs"));
    }

    // The shipped list as it is: BASECAMP_SHELL=basecampium with a
    // Basecampium plugin that doesn't load starts Legacy, and says why.
    void basecampiumThatDoesntLoadGivesWayToLegacy()
    {
        QTemporaryDir dir;
        ShellStart::Inputs in;
        in.userDirectory = dir.path();
        in.environment = QStringLiteral("basecampium");
        ShellStart start(in);
        QCOMPARE(start.shell(), QStringLiteral("basecampium"));
        FakeLoader fake;
        fake.loads = QStringList{ QStringLiteral("main_ui/main_ui") };
        QString error;
        QCOMPARE(loadShell(start, fake.loader(), &error), &fake.view);
        QCOMPARE(fake.asked, (QStringList{ QStringLiteral("basecampium/basecampium"),
                                           QStringLiteral("main_ui/main_ui") }));
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QCOMPARE(start.setAside().value(QStringLiteral("error")).toString(),
                 QStringLiteral("basecampium/basecampium is broken"));
    }

    // Legacy that doesn't load is tried once, and its error is the answer.
    void legacyThatDoesntLoadIsNoShell()
    {
        QTemporaryDir dir;
        ShellStart::Inputs in;
        in.userDirectory = dir.path();
        in.shipped = kTwo;
        ShellStart start(in);
        FakeLoader fake;
        QString error;
        QVERIFY(!loadShell(start, fake.loader(), &error, kTwo));
        QCOMPARE(fake.asked, QStringList{ QStringLiteral("main_ui/main_ui") });
        QCOMPARE(error, QStringLiteral("main_ui/main_ui is broken"));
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

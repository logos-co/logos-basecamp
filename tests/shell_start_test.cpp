// srcdeps: utils/ShellStart.cpp
//
// Which shell a start loads, and what keeps a shell from stopping Basecamp
// (app/utils/ShellStart.h): the marker a start leaves until its shell has
// started, the strikes a marker left behind counts, and a shell that fails to
// load. Each start here is a new ShellStart over one user directory; one never
// finished is a start that crashed.

#include "utils/ShellStart.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSettings>
#include <QTemporaryDir>
#include <QTest>

namespace {

const QString kTabs = QStringLiteral("tabs");

// Legacy and one more, as a build that ships a second shell.
QList<ShellChoice::Shell> twoShells()
{
    return { { ShellChoice::legacy(), QStringLiteral("Basecamp Legacy"), QStringLiteral("main_ui/main_ui") },
             { kTabs, QStringLiteral("Tabs"), QStringLiteral("shells/tabs/main_ui") } };
}

} // namespace

class TestShellStart : public QObject
{
    Q_OBJECT

    QTemporaryDir m_dir;

    QString marker() const { return m_dir.filePath(QStringLiteral("shell-starting")); }

    ShellStart::Inputs inputs(const QString& defaultShell = ShellChoice::legacy()) const
    {
        ShellStart::Inputs in;
        in.userDirectory = m_dir.path();
        in.shipped = twoShells();
        in.defaultShell = defaultShell;
        return in;
    }

    QString chosen() const { return ShellStart::chosen(m_dir.path(), twoShells()); }
    void choose(const QString& id) const { QVERIFY(ShellStart::choose(m_dir.path(), id, twoShells())); }

    static QVariantMap setAside(const QString& reason, const QString& error = {})
    {
        QVariantMap map{ { QStringLiteral("id"), kTabs }, { QStringLiteral("reason"), reason } };
        if (!error.isEmpty()) map.insert(QStringLiteral("error"), error);
        return map;
    }

private slots:
    void init()
    {
        QVERIFY(m_dir.isValid());
        QFile::remove(marker());
        QFile::remove(m_dir.filePath(QStringLiteral("shell.ini")));
    }

    // Legacy is what's left: no marker, and nothing set aside.
    void legacyKeepsNoMarker()
    {
        ShellStart start(inputs());
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QVERIFY(start.setAside().isEmpty());
        QVERIFY(!QFile::exists(marker()));
    }

    void aChosenShellLeavesAMarkerUntilItHasStarted()
    {
        choose(kTabs);
        ShellStart start(inputs());
        QCOMPARE(start.shell(), kTabs);
        QVERIFY(QFile::exists(marker()));
        start.finish();
        QVERIFY(!QFile::exists(marker()));

        ShellStart next(inputs());
        QCOMPARE(next.shell(), kTabs);
        QVERIFY(next.setAside().isEmpty());
    }

    // The strikes: a shell the person chose that didn't start goes back to
    // Legacy at the next start, and Legacy is the choice until they make another.
    void aChosenShellThatDidntStartGivesWayAtOnce()
    {
        choose(kTabs);
        { ShellStart crashed(inputs()); QCOMPARE(crashed.shell(), kTabs); }

        ShellStart start(inputs());
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QCOMPARE(start.setAside(), setAside(QStringLiteral("unfinished")));
        QCOMPARE(chosen(), ShellChoice::legacy());
        QVERIFY(!QFile::exists(marker()));

        ShellStart after(inputs());
        QCOMPARE(after.shell(), ShellChoice::legacy());
        QVERIFY(after.setAside().isEmpty());
    }

    // The default, which nobody chose, gets a second try: one killed start
    // doesn't move a fresh profile off it.
    void theDefaultGivesWayAtTheSecondStrikeInARow()
    {
        { ShellStart crashed(inputs(kTabs)); QCOMPARE(crashed.shell(), kTabs); }
        { ShellStart again(inputs(kTabs)); QCOMPARE(again.shell(), kTabs); QVERIFY(again.setAside().isEmpty()); }

        ShellStart start(inputs(kTabs));
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QCOMPARE(start.setAside(), setAside(QStringLiteral("unfinished")));
        QCOMPARE(ShellStart::chosen(m_dir.path(), twoShells(), kTabs), ShellChoice::legacy());
    }

    void aStartThatGoesWellClearsTheStrikes()
    {
        { ShellStart crashed(inputs(kTabs)); }
        { ShellStart fine(inputs(kTabs)); QCOMPARE(fine.shell(), kTabs); fine.finish(); }
        { ShellStart crashed(inputs(kTabs)); QCOMPARE(crashed.shell(), kTabs); }
        ShellStart start(inputs(kTabs));
        QCOMPARE(start.shell(), kTabs);
    }

    void aShellThatFailsToLoadGivesWayAndStaysChosen()
    {
        choose(kTabs);
        ShellStart start(inputs());
        start.failed(QStringLiteral("built against IShellHost ABI 3"));
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QCOMPARE(start.setAside(), setAside(QStringLiteral("failed"), QStringLiteral("built against IShellHost ABI 3")));
        QCOMPARE(chosen(), kTabs);
        QVERIFY(!QFile::exists(marker()));
    }

    // BASECAMP_SHELL is that run's to say: it counts as chosen, and setting it
    // aside saves nothing.
    void theEnvironmentWinsAndIsNeverSaved()
    {
        ShellStart::Inputs in = inputs();
        in.environment = kTabs;
        { ShellStart crashed(in); QCOMPARE(crashed.shell(), kTabs); }
        ShellStart start(in);
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QCOMPARE(start.setAside(), setAside(QStringLiteral("unfinished")));
        QVERIFY(!QSettings(m_dir.filePath(QStringLiteral("shell.ini")), QSettings::IniFormat)
                     .contains(QStringLiteral("shell")));
    }

    void anUnknownChoiceStartsLegacy()
    {
        QSettings(m_dir.filePath(QStringLiteral("shell.ini")), QSettings::IniFormat)
            .setValue(QStringLiteral("shell"), QStringLiteral("../../evil"));
        ShellStart start(inputs());
        QCOMPARE(start.shell(), ShellChoice::legacy());
        QVERIFY(start.setAside().isEmpty());
        QCOMPARE(chosen(), ShellChoice::legacy());
    }

    // Another instance may share the user directory: no marker, so its
    // starts are never counted here.
    void aSharedUserDirectoryKeepsNoMarker()
    {
        choose(kTabs);
        ShellStart::Inputs in = inputs();
        in.keepsMarker = false;
        { ShellStart crashed(in); QCOMPARE(crashed.shell(), kTabs); }
        QVERIFY(!QFile::exists(marker()));
        ShellStart start(in);
        QCOMPARE(start.shell(), kTabs);
    }

    // A link where the marker goes is neither read nor written through.
    void aLinkIsNeverFollowed()
    {
        choose(kTabs);
        const QString target = m_dir.filePath(QStringLiteral("elsewhere"));
        {
            QFile file(target);
            QVERIFY(file.open(QIODevice::WriteOnly));
            file.write("tabs\n7\n");
        }
        QVERIFY(QFile::link(target, marker()));
        ShellStart start(inputs());
        QCOMPARE(start.shell(), kTabs);
        QVERIFY(!QFileInfo(marker()).isSymLink());
        QFile file(target);
        QVERIFY(file.open(QIODevice::ReadOnly));
        QCOMPARE(file.readAll(), QByteArray("tabs\n7\n"));
        QFile::remove(target);
    }

    // Legacy couldn't be saved as the choice (shell.ini is a folder here): the
    // marker stays, so each start sets the shell aside again instead of trying
    // it with no strikes. A folder of its own: QSettings keeps what this
    // process read of the shared one.
    void aFallbackThatCantBeSavedKeepsItsStrikes()
    {
        QTemporaryDir dir;
        QVERIFY(QDir(dir.path()).mkdir(QStringLiteral("shell.ini")));
        ShellStart::Inputs in = inputs(kTabs);
        in.userDirectory = dir.path();
        { ShellStart crashed(in); }
        { ShellStart again(in); }
        {
            ShellStart start(in);
            QCOMPARE(start.shell(), ShellChoice::legacy());
            start.finish();
            QVERIFY(QFile::exists(dir.filePath(QStringLiteral("shell-starting"))));
        }
        ShellStart next(in);
        QCOMPARE(next.shell(), ShellChoice::legacy());
        QCOMPARE(next.setAside(), setAside(QStringLiteral("unfinished")));
    }

    // A choice made while a shell starts, here or in another instance on this
    // user directory, leaves that start's marker: its crash still counts. Once
    // the shell was set aside, choosing it again starts it.
    void aChoiceMadeWhileAShellStartsKeepsItsMarker()
    {
        choose(kTabs);
        {
            ShellStart crashed(inputs());
            QCOMPARE(crashed.shell(), kTabs);
            choose(kTabs);
            QVERIFY(QFile::exists(marker()));
        }
        {
            ShellStart start(inputs());
            QCOMPARE(start.shell(), ShellChoice::legacy());
            QCOMPARE(start.setAside(), setAside(QStringLiteral("unfinished")));
        }
        choose(kTabs);
        ShellStart again(inputs());
        QCOMPARE(again.shell(), kTabs);
    }

    void onlyAShippedShellCanBeChosen()
    {
        QVERIFY(!ShellStart::choose(m_dir.path(), QStringLiteral("/tmp/evil"), twoShells()));
        QVERIFY(!ShellStart::choose(m_dir.path(), kTabs));
        QCOMPARE(chosen(), ShellChoice::legacy());
    }
};

QTEST_GUILESS_MAIN(TestShellStart)
#include "shell_start_test.moc"

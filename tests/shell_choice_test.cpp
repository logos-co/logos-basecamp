// Which shell Basecamp starts (app/utils/ShellChoice.h). From Alisher's
// prototype's tests (xAlisher/logos-basecamp exp-0.4.2/shell), with Legacy as
// the default until Basecampium is (S4.6).

#include "utils/ShellChoice.h"

#include <QDir>
#include <QTest>

namespace {

// Legacy and one more, as a build that ships a second shell.
const QList<ShellChoice::Shell> kTwo{
    { ShellChoice::legacy(), QStringLiteral("Basecamp Legacy"), QStringLiteral("main_ui/main_ui") },
    { QStringLiteral("tabs"), QStringLiteral("Tabs"), QStringLiteral("shells/tabs/main_ui") },
};

} // namespace

class TestShellChoice : public QObject
{
    Q_OBJECT

private slots:
    void aFreshProfileStartsLegacyUntilS46()
    {
        QCOMPARE(ShellChoice::defaultShell(), ShellChoice::legacy());
        const ShellChoice::Start start = ShellChoice::startShell({}, {});
        QCOMPARE(start.id, ShellChoice::legacy());
        QVERIFY(!start.chosen);
    }

    void aFreshProfileStartsTheDefaultShell()
    {
        const ShellChoice::Start start = ShellChoice::startShell({}, {}, kTwo, QStringLiteral("tabs"));
        QCOMPARE(start.id, QStringLiteral("tabs"));
        QVERIFY(!start.chosen);
    }

    void aDefaultThatIsntShippedMeansLegacy()
    {
        QCOMPARE(ShellChoice::startShell({}, {}, kTwo, QStringLiteral("gone")).id, ShellChoice::legacy());
    }

    void theSavedChoiceStarts()
    {
        const ShellChoice::Start start = ShellChoice::startShell({}, QStringLiteral("tabs"), kTwo);
        QCOMPARE(start.id, QStringLiteral("tabs"));
        QVERIFY(start.chosen);
        QCOMPARE(ShellChoice::startShell({}, ShellChoice::legacy(), kTwo, QStringLiteral("tabs")).id,
                 ShellChoice::legacy());
    }

    void theEnvironmentWins()
    {
        QCOMPARE(ShellChoice::startShell(ShellChoice::legacy(), QStringLiteral("tabs"), kTwo).id,
                 ShellChoice::legacy());
        const ShellChoice::Start start = ShellChoice::startShell(QStringLiteral("tabs"), ShellChoice::legacy(), kTwo);
        QCOMPARE(start.id, QStringLiteral("tabs"));
        QVERIFY(start.chosen);
    }

    // Only a shell shipped with this Basecamp starts: a stray value or a path
    // can't make it load a library.
    void unknownShellsNeverLoad()
    {
        QCOMPARE(ShellChoice::startShell({}, QStringLiteral("/tmp/evil"), kTwo).id, ShellChoice::legacy());
        QCOMPARE(ShellChoice::startShell({}, QStringLiteral("../tabs"), kTwo).id, ShellChoice::legacy());
        QCOMPARE(ShellChoice::startShell(QStringLiteral("other"), {}, kTwo).id, ShellChoice::legacy());
        QCOMPARE(ShellChoice::startShell(QStringLiteral("tabs"), {}).id, ShellChoice::legacy());
    }

    // Basecampium ships beside Legacy, from its own folder in the bundle:
    // BASECAMP_SHELL=basecampium starts it; a fresh profile still starts Legacy.
    void basecampiumShips()
    {
        const auto basecampium = ShellChoice::find(QStringLiteral("basecampium"));
        QVERIFY(basecampium);
        QCOMPARE(basecampium->name, QStringLiteral("Basecampium"));
        QCOMPARE(basecampium->plugin, QStringLiteral("basecampium/basecampium"));
        const ShellChoice::Start start = ShellChoice::startShell(QStringLiteral("basecampium"), {});
        QCOMPARE(start.id, QStringLiteral("basecampium"));
        QVERIFY(start.chosen);
        QCOMPARE(ShellChoice::startShell({}, {}).id, ShellChoice::legacy());
    }

    void aChosenShellFallsBackSooner()
    {
        QCOMPARE(ShellChoice::strikesToFallBack(true), 1);
        QCOMPARE(ShellChoice::strikesToFallBack(false), 2);
    }

    // Legacy ships, first, and every shipped shell is a file in the bundle's
    // plugins directory: nothing reaches out of it.
    void theShippedShellsAreInTheBundle()
    {
        const QList<ShellChoice::Shell> shells = ShellChoice::shipped();
        QVERIFY(!shells.isEmpty());
        QCOMPARE(shells.first().id, ShellChoice::legacy());
        QCOMPARE(shells.first().plugin, QStringLiteral("main_ui/main_ui"));
        for (const ShellChoice::Shell& shell : shells) {
            QVERIFY2(!shell.name.isEmpty(), qPrintable(shell.id));
            QVERIFY2(QDir::isRelativePath(shell.plugin), qPrintable(shell.plugin));
            QCOMPARE(QDir::cleanPath(shell.plugin), shell.plugin);
            QVERIFY2(!shell.plugin.startsWith(QLatin1String("..")), qPrintable(shell.plugin));
        }
    }
};

QTEST_GUILESS_MAIN(TestShellChoice)
#include "shell_choice_test.moc"

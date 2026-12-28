// srcdeps: FrameService.cpp OpenAppsStore.cpp
//
// The frame's part of Basecamp's API on its own, over a fake host: the open
// apps, the app in front, the section shown, and Basecamp's rules for each
// thing a frame asks.

#include "fake_frame_host.h"

#include <QAbstractItemModelTester>
#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

struct Row {
    QString name;
    QString title;
    QString section;
    bool stopped;
    bool operator==(const Row& o) const
    {
        return name == o.name && title == o.title && section == o.section && stopped == o.stopped;
    }
};

QList<Row> rows(const FrameService& frame)
{
    QList<Row> out;
    QAbstractItemModel* apps = frame.apps();
    const QHash<int, QByteArray> roles = apps->roleNames();
    for (int row = 0; row < apps->rowCount(); ++row) {
        const QModelIndex index = apps->index(row, 0);
        out << Row{index.data(roles.key("name")).toString(), index.data(roles.key("title")).toString(),
                   index.data(roles.key("section")).toString(), index.data(roles.key("stopped")).toBool()};
    }
    return out;
}

QStringList names(const TestFrame& frame)
{
    QStringList out;
    for (const Row& row : rows(*frame.service)) out << row.name;
    return out;
}

// A launcher row, as UIPluginManager has it.
QVariant launcherRow(const QString& name, bool missingDeps = false)
{
    return QVariantMap{{"name", name}, {"hasMissingDeps", missingDeps}};
}

} // namespace

class FrameServiceTest : public QObject {
    Q_OBJECT

private slots:
    void anOpenAppIsARow()
    {
        TestFrame frame;
        frame.host->titles.insert("chat_ui", "Chat");
        const QString packages = sectionApp(ShellSection::PackageManager);
        frame.service->appOpened("chat_ui");
        frame.service->appOpened(packages);
        QCOMPARE(rows(*frame.service),
                 (QList<Row>{{"chat_ui", "Chat", "workspace", false},
                             {packages, packages, "package_manager", false}}));
        QCOMPARE(frame.service->apps()->roleNames().values().size(), 4);
        QVERIFY(frame.service->isOpen("chat_ui"));
        QVERIFY(!frame.service->isOpen("notes_ui"));
    }

    // Qt's rules for a model, through each change Basecamp makes.
    void itKeepsQtsModelRules()
    {
        TestFrame frame;
        QAbstractItemModelTester tester(frame.service->apps(),
                                        QAbstractItemModelTester::FailureReportingMode::QtTest);
        frame.service->appOpened("chat_ui");
        frame.service->appOpened("notes_ui");
        frame.service->appOpened("chat_ui");
        frame.service->appStopped("notes_ui");
        frame.service->appClosed("notes_ui");
        frame.service->appClosed("chat_ui");
        QCOMPARE(frame.service->apps()->rowCount(), 0);
    }

    // A frame sees the old row go before the new one comes.
    void aNewViewOfAnOpenAppReplacesIt()
    {
        TestFrame frame;
        frame.service->appOpened("chat_ui");
        frame.service->appStopped("chat_ui");
        QStringList seen;
        connect(frame.service->apps(), &QAbstractItemModel::rowsAboutToBeRemoved, this,
                [&] { seen << "removed"; });
        connect(frame.service->apps(), &QAbstractItemModel::rowsInserted, this, [&] { seen << "added"; });
        QSignalSpy stopped(frame.service.get(), &FrameService::stoppedAppsChanged);
        frame.service->appOpened("chat_ui");
        QCOMPARE(seen, (QStringList{"removed", "added"}));
        QCOMPARE(rows(*frame.service), (QList<Row>{{"chat_ui", "chat_ui", "workspace", false}}));
        QCOMPARE(frame.service->stoppedApps(), QStringList());
        QCOMPARE(stopped.size(), 1);
    }

    // Before the frame says anything, whatever its layout: a new app in the
    // workspace is in front, and the workspace shown. A section's app shows
    // in its section instead, when that is gone to.
    void aNewAppInTheWorkspaceComesToTheFront()
    {
        TestFrame frame;
        frame.service->goTo(ShellSection::Settings);
        frame.service->appOpened("chat_ui");
        QCOMPARE(frame.service->front(), QString("chat_ui"));
        QCOMPARE(frame.service->section(), QString("workspace"));
        frame.service->appOpened("wallet_ui");
        QCOMPARE(frame.service->front(), QString("wallet_ui"));

        frame.service->goTo(ShellSection::Settings);
        frame.service->appOpened(sectionApp(ShellSection::AppManager));
        QCOMPARE(frame.service->front(), QString("wallet_ui"));
        QCOMPARE(frame.service->section(), QString("settings"));
    }

    void openingAnAppStartsItOrShowsIt()
    {
        TestFrame frame;
        QSignalSpy fronts(frame.service.get(), &FrameService::frontChanged);
        QVERIFY(!frame.service->open({}));
        // On its way: in front already, as the launcher shows it. Started a
        // turn later, loading from now.
        QVERIFY(frame.service->open("chat_ui"));
        QCOMPARE(frame.service->front(), QString("chat_ui"));
        QCOMPARE(fronts.size(), 1);
        QVERIFY(frame.host->calls.isEmpty());
        QCOMPARE(frame.service->loadingApps(), QStringList{"chat_ui"});
        QTRY_COMPARE(frame.host->calls, QStringList{"load chat_ui"});

        // Open: shown, in the workspace, and a recent app again.
        frame.service->appOpened("chat_ui");
        frame.service->goTo(ShellSection::Settings);
        frame.host->calls.clear();
        fronts.clear();
        QVERIFY(frame.service->open("chat_ui"));
        QCOMPARE(frame.host->calls, QStringList{"reopened chat_ui"});
        QCOMPARE(frame.service->section(), QString("workspace"));
        QCOMPARE(fronts.size(), 1);
    }

    // A section's app is shown as its section, started there the first time.
    void openingASectionsAppShowsItsSection()
    {
        TestFrame frame;
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(frame.service->open(apps));
        QCOMPARE(frame.service->section(), QString("app_manager"));
        QTRY_COMPARE(frame.host->calls, QStringList{"load " + apps});
        QCOMPARE(frame.service->front(), QString());
    }

    // Standalone mode has no Package Manager: its app is docked like any other.
    void aSectionAppIsDockedWhereItsSectionIsntOffered()
    {
        TestFrame frame({ShellSection::Workspace, ShellSection::Settings});
        const QString packages = sectionApp(ShellSection::PackageManager);
        QCOMPARE(frame.service->sections(), (QStringList{"workspace", "settings"}));
        QCOMPARE(frame.service->sectionApp("package_manager"), QString());
        QVERIFY(!frame.service->go("package_manager"));
        QCOMPARE(frame.service->section(), QString("workspace"));
        QVERIFY(frame.host->calls.isEmpty());

        frame.service->appOpened(packages);
        QCOMPARE(rows(*frame.service).first().section, QString("workspace"));
        QCOMPARE(frame.service->front(), packages);
        QVERIFY(frame.service->close(packages));
    }

    void sectionsAreGoneToOnlyWhereOffered()
    {
        TestFrame frame;
        QSignalSpy changes(frame.service.get(), &FrameService::sectionChanged);
        QCOMPARE(frame.service->sections(),
                 (QStringList{"workspace", "app_manager", "package_manager", "settings"}));
        QCOMPARE(frame.service->sectionApp("app_manager"), sectionApp(ShellSection::AppManager));
        QCOMPARE(frame.service->sectionApp("settings"), QString());
        QVERIFY(!frame.service->go("nowhere"));
        QVERIFY(!frame.service->go({}));
        QVERIFY(!frame.service->goTo(7));
        QVERIFY(frame.service->go("settings"));
        QVERIFY(frame.service->go("settings"));
        QCOMPARE(frame.service->section(), QString("settings"));
        QCOMPARE(changes.size(), 1);
        QVERIFY(frame.host->calls.isEmpty());
    }

    // Its app starts the first time, and again once it closed or failed to;
    // not while it loads, nor while it is open.
    void aSectionsAppStartsWhenItIsShown()
    {
        TestFrame frame;
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(frame.service->go("app_manager"));
        QTRY_COMPARE(frame.host->calls, QStringList{"load " + apps});
        frame.host->loading << apps;
        frame.service->go("workspace");
        frame.service->go("app_manager");
        QCOMPARE(frame.host->calls.size(), 1);
        frame.host->loading.clear();
        frame.service->appOpened(apps);
        frame.service->go("workspace");
        frame.service->go("app_manager");
        QCOMPARE(frame.host->calls.size(), 1);
        frame.service->appClosed(apps);
        frame.service->go("workspace");
        frame.service->go("app_manager");
        QTRY_COMPARE(frame.host->calls, (QStringList{"load " + apps, "load " + apps}));
    }

    // The load waits a turn, the click that asked still being handled; asked
    // again meanwhile, the app is loading already.
    void anAppAskedForTwiceInATurnStartsOnce()
    {
        TestFrame frame;
        const QString apps = sectionApp(ShellSection::AppManager);
        QSignalSpy loading(frame.service.get(), &FrameService::loadingAppsChanged);
        QVERIFY(frame.service->go("app_manager"));
        QVERIFY(frame.service->go("workspace"));
        QVERIFY(frame.service->go("app_manager"));
        QVERIFY(frame.service->open(apps));
        QVERIFY(frame.service->open("chat_ui"));
        QVERIFY(frame.service->open("chat_ui"));
        QVERIFY(frame.host->calls.isEmpty());
        QCOMPARE(frame.service->loadingApps(), (QStringList{apps, "chat_ui"}));
        QCOMPARE(loading.size(), 2);
        QTRY_COMPARE(frame.host->calls, (QStringList{"load " + apps, "load chat_ui"}));
        // Asked of the host: loading as it says, here nothing.
        QCOMPARE(frame.service->loadingApps(), QStringList());
        QCOMPARE(loading.size(), 4);
    }

    void onlyAnOpenAppInTheWorkspaceIsBroughtToTheFront()
    {
        TestFrame frame;
        frame.service->appOpened("chat_ui");
        frame.service->appOpened("notes_ui");
        frame.service->appOpened(sectionApp(ShellSection::AppManager));
        QSignalSpy fronts(frame.service.get(), &FrameService::frontChanged);
        QSignalSpy launcher(frame.service.get(), &FrameService::launcherAppsChanged);
        QVERIFY(frame.service->bringToFront("chat_ui"));
        QVERIFY(frame.service->bringToFront("chat_ui"));
        QVERIFY(!frame.service->bringToFront("wallet_ui"));
        QVERIFY(!frame.service->bringToFront(sectionApp(ShellSection::AppManager)));
        QCOMPARE(frame.service->front(), QString("chat_ui"));
        // The frame's home.
        QVERIFY(frame.service->bringToFront({}));
        QCOMPARE(frame.service->front(), QString());
        // Only what changed: no launcher row reads the app in front.
        QCOMPARE(fronts.size(), 2);
        QCOMPARE(launcher.size(), 0);
    }

    // An app going clears the front only if it was the app in front. The
    // frame shows its home as it goes, as it pleases (Legacy a turn later):
    // an app on its way stays in front, and one whose load ended without it
    // doesn't.
    void anAppGoingLeavesTheAppOnItsWay()
    {
        TestFrame frame;
        frame.service->appOpened("chat_ui");
        frame.service->open("wallet_ui");
        frame.host->loading << "wallet_ui";
        bool tookItDuring = true;
        connect(frame.service->apps(), &QAbstractItemModel::rowsRemoved, this,
                [&] { tookItDuring = frame.service->bringToFront({}); });
        frame.service->appClosed("chat_ui");
        QVERIFY(!tookItDuring);
        QVERIFY(!frame.service->bringToFront({}));
        QCOMPARE(frame.service->front(), QString("wallet_ui"));

        frame.service->appOpened("wallet_ui");
        frame.service->appClosed("wallet_ui");
        QCOMPARE(frame.service->front(), QString());

        // Asked to load, on its way before the host has it.
        frame.service->open("notes_ui");
        QCOMPARE(frame.service->front(), QString("notes_ui"));
        QVERIFY(!frame.service->bringToFront({}));
        // Refused while loading: no longer on its way.
        QTRY_VERIFY(frame.host->calls.contains("load notes_ui"));
        QVERIFY(frame.service->bringToFront({}));
        QCOMPARE(frame.service->front(), QString());
    }

    // Its load failed or was refused: what was in front comes back, unless
    // the person moved on or it came after all.
    void anAppThatDoesntComeGivesTheFrontBack()
    {
        TestFrame frame;
        frame.service->appOpened("chat_ui");
        frame.service->appOpened("notes_ui");
        QVERIFY(frame.service->bringToFront("chat_ui"));

        frame.service->open("wallet_ui");
        frame.service->open("calc_ui");   // behind it too, chat_ui
        frame.service->appFailed("calc_ui");
        QCOMPARE(frame.service->front(), QString("chat_ui"));
        frame.service->appFailed("wallet_ui");
        QCOMPARE(frame.service->front(), QString("chat_ui"));

        frame.service->open("wallet_ui");
        QVERIFY(frame.service->bringToFront("notes_ui"));
        frame.service->appFailed("wallet_ui");
        QCOMPARE(frame.service->front(), QString("notes_ui"));

        frame.service->open("wallet_ui");
        frame.service->appOpened("wallet_ui");
        frame.service->appFailed("wallet_ui");
        QCOMPARE(frame.service->front(), QString("wallet_ui"));
    }

    // At start, with nothing open, a load waits for the installed packages,
    // and App Manager's, asked for meanwhile, replaces it (UIPluginManager's
    // parkedLoadDropped): the front goes home, App Manager stays shown.
    void anAppDroppedForASectionsAppGivesTheFrontBack()
    {
        TestFrame frame;
        frame.service->open("wallet_ui");
        QVERIFY(frame.service->go("app_manager"));
        QCOMPARE(frame.service->front(), QString("wallet_ui"));
        frame.service->appFailed("wallet_ui");
        QCOMPARE(frame.service->front(), QString());
        QCOMPARE(frame.service->section(), QString("app_manager"));
    }

    // At start, App Manager's load waits for the installed packages, and an
    // app asked for meanwhile replaces it (parkedLoadDropped): Applications,
    // shown, would wait for nothing, so the workspace shows, with the app on
    // its way in front. Shown again, the section starts its app again.
    void aSectionsAppThatDoesntComeLeavesItsSection()
    {
        TestFrame frame;
        const QString apps = sectionApp(ShellSection::AppManager);
        QVERIFY(frame.service->go("app_manager"));
        QVERIFY(frame.service->open("wallet_ui"));
        QTRY_COMPARE(frame.host->calls, (QStringList{"load " + apps, "load wallet_ui"}));
        frame.service->appFailed(apps);
        QCOMPARE(frame.service->section(), QString("workspace"));
        QCOMPARE(frame.service->front(), QString("wallet_ui"));
        QVERIFY(frame.service->go("app_manager"));
        QTRY_COMPARE(frame.host->calls.size(), 3);
        QCOMPARE(frame.host->calls.last(), "load " + apps);
    }

    // Not the section shown, or open after all, or asked for again: nothing
    // moves.
    void onlyTheShownSectionsAppThatDoesntComeMovesIt()
    {
        TestFrame frame;
        const QString apps = sectionApp(ShellSection::AppManager);
        const QString packages = sectionApp(ShellSection::PackageManager);
        QVERIFY(frame.service->go("package_manager"));
        frame.service->appFailed(apps);
        QCOMPARE(frame.service->section(), QString("package_manager"));

        frame.service->appOpened(packages);
        frame.service->appFailed(packages);
        QCOMPARE(frame.service->section(), QString("package_manager"));

        QTRY_VERIFY(frame.host->calls.contains("load " + packages));
        frame.service->appClosed(packages);
        frame.host->loading << packages;
        frame.service->appFailed(packages);
        QCOMPARE(frame.service->section(), QString("package_manager"));
    }

    // The host may refuse a load inside load() itself (a missing dependency):
    // the section shown leaves too.
    void aSectionsAppRefusedAtOnceLeavesItsSection()
    {
        TestFrame frame;
        const QString apps = sectionApp(ShellSection::AppManager);
        frame.host->onLoad = [&frame](const QString& name) { frame.service->appFailed(name); };
        QVERIFY(frame.service->go("app_manager"));
        QCOMPARE(frame.service->section(), QString("app_manager"));
        QTRY_COMPARE(frame.service->section(), QString("workspace"));
        QCOMPARE(frame.host->calls, (QStringList{"load " + apps}));
    }

    // Nothing open behind it any more, or the frame showed its home
    // meanwhile: the home.
    void anAppThatDoesntComeLeavesTheHome()
    {
        TestFrame frame;
        frame.service->appOpened("chat_ui");
        frame.service->open("wallet_ui");
        frame.service->appClosed("chat_ui");
        frame.service->appFailed("wallet_ui");
        QCOMPARE(frame.service->front(), QString());

        frame.service->appOpened("chat_ui");
        frame.service->open("wallet_ui");
        QVERIFY(!frame.service->bringToFront({}));
        frame.service->appFailed("wallet_ui");
        QCOMPARE(frame.service->front(), QString());
        QVERIFY(frame.service->isOpen("chat_ui"));

        // Standalone mode's first app, the same.
        TestFrame start;
        start.host->loading << "chat_ui";
        start.service->startWith("chat_ui");
        start.service->appFailed("chat_ui");
        QCOMPARE(start.service->front(), QString());
    }

    // Asked to present the app in front, the frame hears it again: its own
    // word of what is in front may come a turn late.
    void presentingAnAppShowsItWhereverItIs()
    {
        TestFrame frame;
        const QString apps = sectionApp(ShellSection::AppManager);
        frame.service->appOpened("chat_ui");
        frame.service->appOpened(apps);
        frame.service->goTo(ShellSection::Settings);
        QSignalSpy fronts(frame.service.get(), &FrameService::frontChanged);
        frame.service->present("chat_ui");
        frame.service->present("chat_ui");
        QCOMPARE(frame.service->section(), QString("workspace"));
        QCOMPARE(fronts.size(), 2);

        frame.service->present(apps);
        QCOMPARE(frame.service->section(), QString("app_manager"));
        QCOMPARE(frame.service->front(), QString("chat_ui"));

        frame.service->present("notes_ui");   // not open: nothing
        QCOMPARE(frame.service->section(), QString("app_manager"));
        QCOMPARE(fronts.size(), 2);
    }

    void closingAndReopeningGoToBasecamp()
    {
        TestFrame frame;
        const QString packages = sectionApp(ShellSection::PackageManager);
        frame.service->appOpened("chat_ui");
        frame.service->appOpened(packages);
        QVERIFY(frame.service->close("chat_ui"));
        QVERIFY(!frame.service->close("notes_ui"));
        // A section's app is part of Basecamp: reopened, never closed.
        QVERIFY(!frame.service->close(packages));
        QVERIFY(frame.service->reopen(packages));
        QVERIFY(frame.service->reopen("chat_ui"));
        QVERIFY(!frame.service->reopen("notes_ui"));
        QCOMPARE(frame.host->calls,
                 (QStringList{"unload chat_ui", "restart " + packages, "restart chat_ui"}));
        // Basecamp says when the row goes.
        QVERIFY(frame.service->isOpen("chat_ui"));
    }

    void aStopChangesOneRowOnce()
    {
        TestFrame frame;
        frame.service->appOpened("chat_ui");
        QSignalSpy data(frame.service->apps(), &QAbstractItemModel::dataChanged);
        QSignalSpy stopped(frame.service.get(), &FrameService::stoppedAppsChanged);
        // Stopped again is no news, but chat_ui is open all the same.
        QTest::failOnWarning(QRegularExpression(R"(no open app "chat_ui")"));
        frame.service->appStopped("chat_ui");
        frame.service->appStopped("chat_ui");
        QTest::ignoreMessage(QtWarningMsg, R"(FrameService: no open app "notes_ui" to show stopped)");
        frame.service->appStopped("notes_ui");
        QCOMPARE(data.size(), 1);
        QCOMPARE(data.first().at(2).value<QList<int>>(), QList<int>{FrameApps::StoppedRole});
        QCOMPARE(stopped.size(), 1);
        QCOMPARE(frame.service->stoppedApps(), QStringList{"chat_ui"});
        QVERIFY(rows(*frame.service).first().stopped);

        frame.service->appClosed("chat_ui");
        QCOMPARE(frame.service->stoppedApps(), QStringList());
        QCOMPARE(stopped.size(), 2);
    }

    // Standalone mode's app under development: its section at once, or in
    // front once it arrives.
    void theFirstAppOfAStartShows()
    {
        TestFrame frame;
        const QString packages = sectionApp(ShellSection::PackageManager);
        frame.host->loading << packages;
        frame.service->startWith(packages);
        QCOMPARE(frame.service->section(), QString("package_manager"));
        QVERIFY(frame.host->calls.isEmpty());

        TestFrame other;
        other.host->loading << "chat_ui";
        other.service->startWith("chat_ui");
        QCOMPARE(other.service->front(), QString("chat_ui"));
        QCOMPARE(other.service->section(), QString("workspace"));
        QVERIFY(other.host->calls.isEmpty());
    }

    // Its load was refused at once (missing dependencies): it isn't asked
    // for again, which would say so twice, nor shown.
    void aFirstAppThatDidntStartIsLeft()
    {
        TestFrame frame;
        frame.service->startWith(sectionApp(ShellSection::PackageManager));
        frame.service->startWith("chat_ui");
        QVERIFY(frame.host->calls.isEmpty());
        QCOMPARE(frame.service->section(), QString("workspace"));
        QCOMPARE(frame.service->front(), QString());
    }

    // The app in front stays while Settings is up, but isn't on screen. A
    // section's app is on screen with its section, whichever app is in front:
    // it once had to be that app too, so App Manager never was (basecamp#578).
    void onScreenIsTheAppInFrontInTheWorkspaceOrASectionShown()
    {
        TestFrame frame;
        QVERIFY(!frame.service->isOnScreen({}));
        const QString apps = sectionApp(ShellSection::AppManager);
        frame.service->appOpened(apps);
        frame.service->goTo(ShellSection::AppManager);
        QVERIFY(frame.service->isOnScreen(apps));
        frame.service->appOpened("notes_ui");
        frame.service->appOpened("chat_ui");
        QVERIFY(frame.service->isOnScreen("chat_ui"));
        QVERIFY(!frame.service->isOnScreen("notes_ui"));
        QVERIFY(!frame.service->isOnScreen(apps));
        frame.service->goTo(ShellSection::Settings);
        QCOMPARE(frame.service->front(), QString("chat_ui"));
        QVERIFY(!frame.service->isOnScreen("chat_ui"));
        frame.service->goTo(ShellSection::AppManager);
        QVERIFY(frame.service->isOnScreen(apps));
        QVERIFY(!frame.service->isOnScreen({}));
    }

    void readsWhatBasecampHolds()
    {
        const QVariantMap build{{"version", "0.5.0"}, {"kind", "portable"},
                                {"standalone", false}, {"mocked", false}};
        TestFrame frame(allSections(), build);
        frame.host->launcher = {QVariantMap{{"name", "chat_ui"}, {"isLoaded", false}}};
        frame.host->loading = {"chat_ui"};
        QCOMPARE(frame.service->launcherApps(), frame.host->launcher);
        QCOMPARE(frame.service->loadingApps(), QStringList{"chat_ui"});
        QCOMPARE(frame.service->build(), build);
        QCOMPARE(frame.service->section(), QString("workspace"));
        QCOMPARE(frame.service->front(), QString());
    }

    // ── Reopening the apps open at the last quit ───────────────────────────

    // The workspace apps, in the order they opened, and the one in front;
    // not a section's app, and nothing of a quit's closing.
    void itKeepsTheOpenApps()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        TestFrame frame;
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        frame.service->appOpened("chat_ui");
        frame.service->appOpened(sectionApp(ShellSection::AppManager));
        frame.service->appOpened("notes_ui");
        QVERIFY(frame.service->bringToFront("chat_ui"));
        QCOMPARE(OpenAppsStore(path).apps().names, (QStringList{"chat_ui", "notes_ui"}));
        QCOMPARE(OpenAppsStore(path).apps().front, QString("chat_ui"));

        frame.service->appClosed("chat_ui");
        QCOMPARE(OpenAppsStore(path).apps().names, QStringList{"notes_ui"});
        QCOMPARE(OpenAppsStore(path).apps().front, QString());

        frame.service->stopKeepingOpenApps();
        frame.service->appClosed("notes_ui");
        QCOMPARE(OpenAppsStore(path).apps().names, QStringList{"notes_ui"});
    }

    // Once the installed apps are known, each kept app that is still
    // installed, can start and isn't a section's, in its place however they
    // arrive, without
    // taking the front; then the one in front last, as nothing else is.
    void restoringReopensTheKeptApps()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        const QString apps = sectionApp(ShellSection::AppManager);
        OpenAppsStore(path).setApps({{"chat_ui", "gone_ui", "broken_ui", apps, "notes_ui"}, "chat_ui"});
        TestFrame frame;
        QAbstractItemModelTester tester(frame.service->apps(),
                                        QAbstractItemModelTester::FailureReportingMode::QtTest);
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui"),
                                launcherRow("broken_ui", true), launcherRow(apps)};
        frame.service->setReopenSettleMs(50);
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));

        QVERIFY(frame.service->restoreApps());
        QVERIFY(!frame.service->restoreApps());
        QVERIFY(frame.host->calls.isEmpty());
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls, (QStringList{"load chat_ui", "load notes_ui"}));
        QVERIFY(OpenAppsStore(path).reopening());
        QCOMPARE(OpenAppsStore(path).apps().names, (QStringList{"chat_ui", "notes_ui"}));
        // The frame following its home, none in front: no choice.
        QVERIFY(frame.service->bringToFront(""));

        frame.service->appOpened("notes_ui");
        QCOMPARE(frame.service->front(), QString());
        frame.service->appOpened("chat_ui");
        QCOMPARE(names(frame), (QStringList{"chat_ui", "notes_ui"}));
        QCOMPARE(frame.service->front(), QString("chat_ui"));
        QCOMPARE(OpenAppsStore(path).apps().names, (QStringList{"chat_ui", "notes_ui"}));
        QCOMPARE(OpenAppsStore(path).apps().front, QString("chat_ui"));
        QVERIFY(OpenAppsStore(path).reopening());
        QTRY_VERIFY(!OpenAppsStore(path).reopening());
    }

    // A link's app in front and the person in Settings stay so; an app
    // asked for while it comes back comes to the front.
    void reopeningLeavesTheFrontAndSectionAlone()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui", "notes_ui", "calc_ui"}, "chat_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui"),
                                launcherRow("calc_ui"), launcherRow("wallet_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->open("wallet_ui"));
        frame.service->appOpened("wallet_ui");
        QVERIFY(frame.service->restoreApps());
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls.size(), 4);
        QVERIFY(frame.service->go("settings"));

        frame.service->appOpened("chat_ui");
        frame.service->appOpened("notes_ui");
        QCOMPARE(frame.service->section(), QString("settings"));
        QCOMPARE(frame.service->front(), QString("wallet_ui"));

        QVERIFY(frame.service->open("calc_ui"));
        frame.service->appOpened("calc_ui");
        QCOMPARE(frame.service->section(), QString("workspace"));
        QCOMPARE(frame.service->front(), QString("calc_ui"));
        QCOMPARE(names(frame), (QStringList{"wallet_ui", "chat_ui", "notes_ui", "calc_ui"}));
    }

    // Ending while another section shows, the one in front last is in front
    // of the workspace for when it shows, and kept so.
    void theKeptFrontIsInFrontWhateverTheSection()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "notes_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->restoreApps());
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls.size(), 2);
        QVERIFY(frame.service->go("settings"));
        frame.service->appOpened("chat_ui");
        frame.service->appOpened("notes_ui");
        QCOMPARE(frame.service->section(), QString("settings"));
        QCOMPARE(frame.service->front(), QString("notes_ui"));
        QCOMPARE(OpenAppsStore(path).apps().front, QString("notes_ui"));
    }

    // A link's load of a kept app, replaced at start by a click on another:
    // still reopened.
    void aKeptAppReplacedAtStartIsStillReopened()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui"}, "chat_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->restoreApps());
        QVERIFY(frame.service->open("chat_ui"));
        QTRY_COMPARE(frame.host->calls, QStringList{"load chat_ui"});
        frame.service->appFailed("chat_ui");
        QCOMPARE(OpenAppsStore(path).apps().names, QStringList{"chat_ui"});
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls, (QStringList{"load chat_ui", "load chat_ui"}));
    }

    // A kept app asked for before the installed apps are known: asked for
    // once, in its place, and in front as asked.
    void aKeptAppOnItsWayIsAskedForOnce()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "chat_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->restoreApps());
        QVERIFY(frame.service->open("notes_ui"));
        QTRY_COMPARE(frame.host->calls, QStringList{"load notes_ui"});
        frame.host->loading << "notes_ui";
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls, (QStringList{"load notes_ui", "load chat_ui"}));
        frame.service->appOpened("notes_ui");
        frame.service->appOpened("chat_ui");
        QCOMPARE(names(frame), (QStringList{"chat_ui", "notes_ui"}));
        QCOMPARE(frame.service->front(), QString("notes_ui"));
    }

    // A quit keeps what is open then, even after a start that changed
    // nothing (a shell that doesn't reopen them).
    void aQuitKeepsWhatIsOpenEvenUnchanged()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui"}, "chat_ui"});
        TestFrame frame;
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        frame.service->stopKeepingOpenApps();
        QCOMPARE(OpenAppsStore(path).apps().names, QStringList());
    }

    // An app that doesn't come is done with too; the one in front last
    // didn't come, so the home stays.
    void anAppThatDoesntComeEndsTheReopening()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "notes_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui")};
        frame.service->setReopenSettleMs(50);
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->restoreApps());
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls.size(), 2);
        frame.service->appOpened("chat_ui");
        frame.service->appFailed("notes_ui");
        QCOMPARE(frame.service->front(), QString());
        QCOMPARE(OpenAppsStore(path).apps().names, QStringList{"chat_ui"});
        QTRY_VERIFY(!OpenAppsStore(path).reopening());
    }

    // A start that didn't get that far, a crash most likely: forgotten as
    // this start keeps them, so a shell that never asks can't leave them to
    // the next.
    void afterAStartThatDidntFinishReopeningNothingIsReopened()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        {
            OpenAppsStore crashed(path);
            crashed.setApps({{"chat_ui"}, "chat_ui"});
            crashed.setReopening(true);
        }
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui")};
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("not reopening chat_ui"));
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(!OpenAppsStore(path).reopening());
        QCOMPARE(OpenAppsStore(path).apps().names, QStringList());
        QVERIFY(!frame.service->restoreApps());
        QVERIFY(frame.host->waiting.empty());
    }

    // A start that can't mark itself reopening them reopens none: one that
    // brings Basecamp down would come back at every start.
    void aStartThatCantMarkItselfReopensNothing()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui"}, "chat_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->restoreApps());
        QVERIFY(QFile::remove(path));
        QVERIFY(QDir().mkdir(path));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("failed to write"));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("not reopening chat_ui"));
        frame.host->appsKnown();
        QTest::qWait(20);
        QVERIFY(frame.host->calls.isEmpty());
        // Not one coming back: opened, it is in front.
        QVERIFY(QDir().rmdir(path));
        frame.service->appOpened("chat_ui");
        QCOMPARE(frame.service->front(), QString("chat_ui"));
    }

    // A link's app still on its way when the rest came back, that then
    // doesn't come, gives the front to the one in front at the last quit;
    // as it does failing first.
    void aLinksAppThatDoesntComeLeavesTheKeptFront()
    {
        for (const bool failsFirst : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath("open-apps.ini");
            OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "chat_ui"});
            TestFrame frame;
            frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui"),
                                    launcherRow("wallet_ui")};
            frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
            QVERIFY(frame.service->open("wallet_ui"));
            QVERIFY(frame.service->restoreApps());
            frame.host->appsKnown();
            QTRY_COMPARE(frame.host->calls.size(), 3);
            frame.host->loading << "wallet_ui";
            // The frame showing its home again, which it already shows: no
            // choice.
            QVERIFY(!frame.service->bringToFront(""));
            const auto walletFails = [&frame]() {
                frame.host->loading.removeAll("wallet_ui");
                frame.service->appFailed("wallet_ui");
            };
            if (failsFirst) walletFails();
            frame.service->appOpened("chat_ui");
            frame.service->appOpened("notes_ui");
            if (!failsFirst) {
                QCOMPARE(frame.service->front(), QString("wallet_ui"));
                QVERIFY(!frame.service->bringToFront(""));
                walletFails();
            }
            QCOMPARE(frame.service->front(), QString("chat_ui"));
        }
    }

    // That fallback is for that wait only: the link's app, once it came (its
    // Reopen failing then), or didn't, or the person moved on while it came,
    // or another app was shown meanwhile, then asked for again and not
    // coming, leaves the home.
    void theLastQuitsFallbackIsForThatWaitOnly()
    {
        enum Then { Arrives, Fails, MovesOn, Presented };
        for (const Then then : {Arrives, Fails, MovesOn, Presented}) {
            QTemporaryDir dir;
            const QString path = dir.filePath("open-apps.ini");
            OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "chat_ui"});
            TestFrame frame;
            frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui"),
                                    launcherRow("wallet_ui")};
            frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
            QVERIFY(frame.service->open("wallet_ui"));
            QVERIFY(frame.service->restoreApps());
            frame.host->appsKnown();
            QTRY_COMPARE(frame.host->calls.size(), 3);
            frame.host->loading << "wallet_ui";
            const auto walletFails = [&frame]() {
                frame.host->loading.removeAll("wallet_ui");
                frame.service->appFailed("wallet_ui");
            };
            frame.service->appOpened("chat_ui");
            frame.service->appOpened("notes_ui");
            switch (then) {
            case Arrives:
                frame.host->loading.removeAll("wallet_ui");
                frame.service->appOpened("wallet_ui");
                frame.service->appGoing("wallet_ui");
                frame.service->appFailed("wallet_ui");
                break;
            case Fails:
                walletFails();
                QCOMPARE(frame.service->front(), QString("chat_ui"));
                QVERIFY(frame.service->bringToFront(""));
                break;
            case MovesOn:
                QVERIFY(frame.service->bringToFront("chat_ui"));
                QVERIFY(frame.service->bringToFront(""));
                break;
            case Presented:
                // An intent's provider, while the link's app still comes.
                frame.service->present("notes_ui");
                QCOMPARE(frame.service->front(), QString("notes_ui"));
                break;
            }
            if (then == Presented) {
                QVERIFY(frame.service->open("wallet_ui"));
                frame.service->appClosed("notes_ui");
            } else {
                QCOMPARE(frame.service->front(), QString());
                QVERIFY(frame.service->open("wallet_ui"));
            }
            QTRY_COMPARE(frame.host->calls.size(), 4);
            frame.host->loading << "wallet_ui";
            walletFails();
            QCOMPARE(frame.service->front(), QString());
        }
    }

    // The one in front at the last quit that is a section's app now, open
    // as its section, isn't put in front: when they came, nor as a link's
    // app's fallback.
    void aKeptFrontNowASectionsAppIsntPutInFront()
    {
        for (const bool link : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath("open-apps.ini");
            const QString apps = sectionApp(ShellSection::AppManager);
            OpenAppsStore(path).setApps({{"chat_ui", apps}, apps});
            TestFrame frame;
            frame.host->launcher = {launcherRow("chat_ui"), launcherRow(apps),
                                    launcherRow("wallet_ui")};
            frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
            if (link) QVERIFY(frame.service->open("wallet_ui"));
            QVERIFY(frame.service->restoreApps());
            frame.host->appsKnown();
            QTRY_VERIFY(frame.host->calls.contains("load chat_ui"));
            if (link) frame.host->loading << "wallet_ui";
            QVERIFY(frame.service->go("app_manager"));
            frame.service->appOpened(apps);
            frame.service->appOpened("chat_ui");
            if (link) {
                frame.host->loading.removeAll("wallet_ui");
                frame.service->appFailed("wallet_ui");
            }
            QCOMPARE(frame.service->front(), QString());
        }
    }

    // The home the person goes to from an app while they come stays: from
    // the link's app in front, or from the app shown while the link's app is
    // on its way (which then doesn't come); and is kept so.
    void aHomeChosenWhileReopeningStays()
    {
        for (const bool onItsWay : {false, true}) {
            QTemporaryDir dir;
            const QString path = dir.filePath("open-apps.ini");
            OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "chat_ui"});
            TestFrame frame;
            frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui"),
                                    launcherRow("wallet_ui"), launcherRow("calc_ui")};
            frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
            if (onItsWay) frame.service->appOpened("calc_ui");
            QVERIFY(frame.service->open("wallet_ui"));
            QVERIFY(frame.service->restoreApps());
            frame.host->appsKnown();
            QTRY_COMPARE(frame.host->calls.size(), 3);
            if (onItsWay) frame.host->loading << "wallet_ui";
            else frame.service->appOpened("wallet_ui");

            QCOMPARE(frame.service->bringToFront(""), !onItsWay);
            frame.service->appOpened("chat_ui");
            frame.service->appOpened("notes_ui");
            if (onItsWay) {
                frame.host->loading.removeAll("wallet_ui");
                frame.service->appFailed("wallet_ui");
            }
            QCOMPARE(frame.service->front(), QString());
            QCOMPARE(OpenAppsStore(path).apps().front, QString());
        }
    }

    // A frame that shows its home as the app in front goes, before the
    // service has moved the front, chose nothing: the kept front comes.
    void aHomeAsTheFrontGoesIsNoChoice()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "chat_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui"),
                                launcherRow("wallet_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->open("wallet_ui"));
        frame.service->appOpened("wallet_ui");
        QVERIFY(frame.service->restoreApps());
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls.size(), 3);
        QObject::connect(frame.service->apps(), &QAbstractItemModel::rowsRemoved,
                         frame.service.get(), [&frame]() { frame.service->bringToFront(""); });
        frame.service->appClosed("wallet_ui");
        frame.service->appOpened("chat_ui");
        frame.service->appOpened("notes_ui");
        QCOMPARE(frame.service->front(), QString("chat_ui"));
    }

    // What opens before the shell asks (a link that started Basecamp) doesn't
    // take the place of what was open at the last quit, nor lose it.
    void anAppOpenedFirstIsReopenedBeside()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui"}, "chat_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("wallet_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        frame.service->appOpened("wallet_ui");
        QVERIFY(frame.service->restoreApps());
        QCOMPARE(OpenAppsStore(path).apps().names, (QStringList{"wallet_ui", "chat_ui"}));
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls, QStringList{"load chat_ui"});
    }

    // Quitting while they come is no crash, and keeps them all.
    void quittingWhileReopeningKeepsThem()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore(path).setApps({{"chat_ui", "notes_ui"}, "chat_ui"});
        TestFrame frame;
        frame.host->launcher = {launcherRow("chat_ui"), launcherRow("notes_ui")};
        frame.service->keepOpenApps(std::make_unique<OpenAppsStore>(path));
        QVERIFY(frame.service->restoreApps());
        frame.host->appsKnown();
        QTRY_COMPARE(frame.host->calls.size(), 2);
        frame.service->appOpened("chat_ui");
        frame.service->stopKeepingOpenApps();
        frame.service->appFailed("notes_ui");
        frame.service->appClosed("chat_ui");
        QVERIFY(!OpenAppsStore(path).reopening());
        QCOMPARE(OpenAppsStore(path).apps().names, (QStringList{"chat_ui", "notes_ui"}));
        QCOMPARE(OpenAppsStore(path).apps().front, QString("chat_ui"));
    }

    // Standalone mode and another instance keep none: refused.
    void restoringIsRefusedWithoutAStore()
    {
        TestFrame frame;
        QVERIFY(!frame.service->restoreApps());
    }
};

QTEST_GUILESS_MAIN(FrameServiceTest)
#include "frame_service_test.moc"

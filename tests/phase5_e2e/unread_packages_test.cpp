// The installed packages while the Package Manager does not answer (PackageCoordinator, as the shell module builds it): an
// answer that failed is not "nothing is installed". What was known stays, and it is asked again until there is an answer.
// logosd and lcn_call are played.
#include "../support/PlayedLcnCall.h"

#include "AppsModel.h"
#include "CoreModuleManager.h"
#include "PackageCoordinator.h"
#include "UIPluginManager.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>

#include <memory>

namespace {

const QString kApp = QStringLiteral("kept_app");

}  // namespace

class UnreadPackagesTest : public QObject {
    Q_OBJECT

    struct Shell {
        QTemporaryDir dir{QDir::tempPath() + QStringLiteral("/up-XXXXXX")};
        std::unique_ptr<played::Logosd> logosd;
        std::unique_ptr<played::LcnCall> lcnCall;
        std::unique_ptr<logos::lcn::LcnCoreRuntime> core;
        std::unique_ptr<CoreModuleManager> modules;
        std::unique_ptr<UIPluginManager> plugins;
        AppsModel apps;
        std::unique_ptr<PackageCoordinator> packages;

        explicit Shell(bool packageManager = true) {
            played::makeSession(dir.path(), packageManager);
            logosd = std::make_unique<played::Logosd>(dir.path() + QStringLiteral("/run/logosctl.sock"));
            lcnCall = std::make_unique<played::LcnCall>(dir.path() + QStringLiteral("/run/lcn_call.sock"));
            logos::lcn::NodeConnectionConfig c;
            c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
            c.sessionDir = dir.path();
            core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(c));
            core->start();
            modules = std::make_unique<CoreModuleManager>(core.get());
            plugins = std::make_unique<UIPluginManager>(modules.get());
            packages = std::make_unique<PackageCoordinator>(modules.get(), plugins.get(), &apps);
        }
        // One package, `half_app`, in these versions, and an instance of this module of it, if any. `big_app` is there when it needs one of them.
        void has(const QStringList& versions, const QStringList& modules, const QString& instanceOf, const QString& needed = {}) {
            if (!instanceOf.isEmpty()) logosd->addInstance("m-1", instanceOf.toStdString());
            nowHas(versions, modules, needed);
            lcnCall->works = true;
            packages->refresh();
            QTRY_VERIFY_WITH_TIMEOUT(packages->dependencyDataReady(), 20000);
        }
        void nowHas(const QStringList& versions, const QStringList& modules, const QString& needed = {}) {   // and the shell has not read it
            const auto identity = [](const char* package, const QString& version) { return QJsonObject{{"package", package}, {"version", version}}; };
            QJsonArray declared, records;
            for (const QString& m : modules) declared << QJsonObject{{"module", m}};
            if (!needed.isEmpty())
                records << QJsonObject{{"identity", identity("big_app", "1.0.0")},
                                       {"resolved_dependencies", QJsonArray{QJsonObject{{"identity", identity("half_app", needed)}}}}};
            for (const QString& v : versions) records << QJsonObject{{"identity", identity("half_app", v)}, {"modules", declared}};
            lcnCall->setInstalled(QJsonDocument(records).toJson(QJsonDocument::Compact), {});
        }
        // App Manager asks, or another app, and the person says yes: "done", or why it did not go. A no closes a sheet that has no Yes too.
        QString uninstalls(const QStringList& names, bool byBasecampsOwn = true, bool isYes = true) {
            QString heard;
            bool isShown = false;
            notice.clear();
            notPossible.clear();
            packages->setIntentResponder([&heard](const QString&, bool ok, const QString& error, const QVariant&, std::function<void(bool)> told) {
                heard = ok ? QStringLiteral("done") : error;
                if (told) told(true);
            });
            const auto sheet = QObject::connect(packages.get(), &PackageCoordinator::uninstallPlanRequested, [this, &isShown](const QVariantMap& plan) {
                isShown = true;
                versionShown = plan.value(QStringLiteral("removable")).toList().value(0).toMap().value(QStringLiteral("version")).toString();
                notPossible = plan.value(QStringLiteral("notPossible")).toString();
            });
            const auto told = QObject::connect(packages.get(), &PackageCoordinator::changeNotice,
                                               [this](const QString&, const QString&, const QString& message) { notice << message; });
            packages->beginPackageConfirmation(QStringLiteral("h1"), QStringLiteral("basecamp.confirm_uninstall"), {{QStringLiteral("names"), names}},
                                               byBasecampsOwn ? QStringLiteral("main_ui") : QStringLiteral("some_app"));
            [&] { QTRY_VERIFY_WITH_TIMEOUT(isShown, 20000); }();
            if (meanwhile) std::exchange(meanwhile, {})();
            if (!isYes) names.size() > 1 ? packages->cancelMultiUninstall(names) : packages->cancelPendingAction(names.first());
            else if (names.size() > 1) packages->confirmUninstallMultiCascade(QStringLiteral("h1"), names);
            else packages->confirmUninstallCascade(QStringLiteral("h1"), names.first(), {}, {}, false);
            [&] { QTRY_VERIFY_WITH_TIMEOUT(!heard.isEmpty(), 20000); }();
            QObject::disconnect(sheet);
            QObject::disconnect(told);
            packages->setIntentResponder({});
            return heard;
        }
        QString versionShown, notPossible;   // in the sheet that asked
        QStringList notice;                  // what the person was told after their yes
        std::function<void()> meanwhile;     // while the next sheet is on the screen
        ~Shell() {
            packages.reset();
            plugins.reset();
            modules.reset();
            logos::lcn::workers::waitAll(10000);
        }
    };

    static void nothingWent(Shell& s) {
        QVERIFY(s.lcnCall->removals().empty() && s.logosd->retired().empty());
        for (const auto& i : s.logosd->stopped()) QCOMPARE(i, std::string("basecamp_view"));   // the sweep when the shell connects
    }

private slots:
    void initTestCase() {
        static QTemporaryDir user;
        qputenv("LOGOS_USER_DIR", user.path().toUtf8());
    }

    void aFailedReadIsAskedAgain() {
        Shell s;
        QVERIFY(s.core->hasAnswered());
        QSignalSpy ready(s.packages.get(), &PackageCoordinator::dependencyDataReadyChanged);
        QSignalSpy read(s.packages.get(), &PackageCoordinator::installedPackagesRead);
        QSignalSpy unknown(s.packages.get(), &PackageCoordinator::installedUnknownChanged);
        s.packages->refresh();
        // Nothing says that there are no apps.
        QVERIFY(s.packages->installedUnknown() && !s.packages->dependencyDataReady());
        QTRY_VERIFY_WITH_TIMEOUT(s.lcnCall->lists >= 1, 20000);
        QCOMPARE(unknown.count(), 1);
        QCOMPARE(ready.count() + read.count(), 0);

        // Nobody refreshes: it asks by itself, more than once.
        QTRY_VERIFY_WITH_TIMEOUT(s.lcnCall->lists >= 3, 20000);
        QVERIFY(s.packages->installedUnknown());
        s.lcnCall->works = true;
        QTRY_VERIFY_WITH_TIMEOUT(s.packages->dependencyDataReady(), 20000);
        QVERIFY(!s.packages->installedUnknown());
        QCOMPARE(s.packages->installType(kApp), QStringLiteral("user"));
        QCOMPARE(read.count(), 1);
        QCOMPARE(unknown.count(), 2);

        // And then no more.
        const int asked = s.lcnCall->lists;
        QTest::qWait(3000);
        QCOMPARE(s.lcnCall->lists.load(), asked);

        // A later read that fails takes nothing away.
        s.lcnCall->works = false;
        bool told = false;
        s.packages->whenInstalledRead([&] { told = true; });
        QVERIFY(!told);
        QTRY_VERIFY_WITH_TIMEOUT(told, 20000);   // who waits goes on without it
        QCOMPARE(s.packages->installType(kApp), QStringLiteral("user"));
        QVERIFY(!s.packages->installedUnknown() && s.packages->dependencyDataReady());
        QCOMPARE(read.count(), 1);
        s.lcnCall->works = true;
        QTRY_COMPARE_WITH_TIMEOUT(read.count(), 2, 20000);
    }

    // What the shell does not show as an app is a package all the same: a module on its own, or an app whose install ended before its view had
    // an instance (G1507). Only the Package Manager's record has its version.
    void aPackageThatIsNoAppHereIsUninstalled_data() {
        QTest::addColumn<QString>("instanceOf");
        QTest::addColumn<QStringList>("versions");
        QTest::addColumn<QStringList>("modules");
        const QStringList app{"half_view", "half_backend"}, module{"half_module"};
        QTest::newRow("an app: only its package is there") << QString() << QStringList{"2.1.0"} << app;
        QTest::newRow("an app: its backend is there too") << "half_backend" << QStringList{"2.1.0"} << app;
        QTest::newRow("a module that nobody has set up") << QString() << QStringList{"2.1.0"} << module;
        QTest::newRow("a module that is set up") << "half_module" << QStringList{"2.1.0"} << module;
        QTest::newRow("two versions: the first, which is the highest") << "half_module" << QStringList{"2.1.0", "2.0.0"} << module;
    }
    void aPackageThatIsNoAppHereIsUninstalled() {
        QFETCH(QString, instanceOf);
        QFETCH(QStringList, versions);
        QFETCH(QStringList, modules);
        Shell s;
        s.has(versions, modules, instanceOf);
        QCOMPARE(s.uninstalls({"half_app"}), QStringLiteral("done"));
        QCOMPARE(s.versionShown, QStringLiteral("2.1.0"));
        QVERIFY(s.lcnCall->removals() == std::vector<std::string>{"half_app 2.1.0"});
        QVERIFY(s.logosd->retired() == (instanceOf.isEmpty() ? std::vector<std::string>{} : std::vector<std::string>{"m-1"}));
        // It is still no app of the shell's: a tile or a link to it asks for its install.
        QSignalSpy launched(s.packages.get(), &PackageCoordinator::launchAppRequested), asked(s.packages.get(), &PackageCoordinator::installRequested);
        s.packages->openApp(QStringLiteral("half_app"), QString(), /*allowFastLaunch=*/true);
        QVERIFY(launched.isEmpty() && asked.count() == 1);
        QVERIFY(!s.apps.rowDataByName(QStringLiteral("half_app"), QString()).value(QStringLiteral("isInstalled")).toBool());
    }

    // What the Package Manager would refuse at the end does not begin: until G1507 the instances were stopped and retired first.
    void whatCannotBeRemovedIsNotTouched_data() {
        QTest::addColumn<QStringList>("versions");
        QTest::addColumn<QString>("needed");
        QTest::addColumn<QString>("says");
        QTest::newRow("another package needs it") << QStringList{"2.1.0"} << "2.1.0" << "half_app is needed by big_app.";
        // Which version its instance runs is not known, and it would go with the free one.
        QTest::newRow("another package needs its other version") << QStringList{"2.1.0", "2.0.0"} << "2.0.0" << "half_app is needed by big_app.";
        QTest::newRow("it is not installed") << QStringList{} << QString() << "half_app is not among the installed packages.";
    }
    void whatCannotBeRemovedIsNotTouched() {
        QFETCH(QStringList, versions);
        QFETCH(QString, needed);
        QFETCH(QString, says);
        Shell s;
        s.has(versions, {"half_module"}, "half_module", needed);
        // The sheet says so in place of the question, and who asked hears what they would after a no.
        QCOMPARE(s.uninstalls({"half_app"}, /*byBasecampsOwn=*/false, /*isYes=*/false), QStringLiteral("cancelled"));
        QCOMPARE(s.notPossible, says);
        // It came to be so after the question: which packages need it the person reads, and only Basecamp's own managers hear.
        QCOMPARE(s.uninstalls({"half_app"}), QStringLiteral("half_app was not uninstalled: %1 Nothing was removed.").arg(says));
        QCOMPARE(s.notice, needed.isEmpty() ? QStringList() : QStringList{says + QStringLiteral(" Nothing was removed.")});
        const QString heard = s.uninstalls({"half_app"}, /*byBasecampsOwn=*/false);
        QCOMPARE(heard.contains(QStringLiteral("big_app")), false);
        QCOMPARE(heard == QLatin1String("half_app was not uninstalled: another app needs it"), !needed.isEmpty());
        QCOMPARE(s.notice.size(), needed.isEmpty() ? 0 : 1);
        nothingWent(s);
    }
    // By command, say: the shell hears of it only when it reads the lists again.
    void whatCameOrWentByAnotherWayCounts() {
        const QStringList module{"half_module"};
        {
            Shell s;
            s.has({}, module, "half_module");
            s.nowHas({"2.1.0"}, module);
            QCOMPARE(s.uninstalls({"half_app"}), QStringLiteral("done"));
            QCOMPARE(s.notPossible, QString());
            QCOMPARE(s.versionShown, QStringLiteral("2.1.0"));
            QVERIFY(s.lcnCall->removals() == std::vector<std::string>{"half_app 2.1.0"});
        }
        {
            Shell s;
            s.has({"2.1.0"}, module, "half_module", "2.1.0");
            s.nowHas({"2.1.0"}, module);   // nobody needs it any more
            QCOMPARE(s.uninstalls({"half_app"}), QStringLiteral("done"));
            QCOMPARE(s.notPossible, QString());
        }
        Shell s;
        s.has({"2.1.0"}, module, "half_module");
        s.meanwhile = [&] { s.nowHas({"2.1.0"}, module, "2.1.0"); };
        QCOMPARE(s.uninstalls({"half_app"}), QStringLiteral("half_app was not uninstalled: half_app is needed by big_app. Nothing was removed."));
        QCOMPARE(s.notPossible, QString());
        nothingWent(s);
        // And it counts for which of several goes first.
        Shell two;
        two.has({"2.1.0"}, module, "half_module");
        two.meanwhile = [&] { two.nowHas({"2.1.0"}, module, "2.1.0"); };
        QCOMPARE(two.uninstalls({"half_app", "big_app"}), QStringLiteral("done"));
        QVERIFY(two.lcnCall->removals() == (std::vector<std::string>{"big_app 1.0.0", "half_app 2.1.0"}));
    }
    // The Package Manager knows of a need that its records do not show.
    void thePackageManagersOwnRefusalNamesNoPackageToWhoAsked() {
        for (const bool isOwn : {true, false}) {
            Shell s;
            s.has({"2.1.0"}, {"half_module"}, QString());
            s.lcnCall->refusesRemovals("package-in-use", "half_app@2.1.0 is needed by big_app@1.0.0");
            const QString heard = s.uninstalls({"half_app"}, isOwn);
            QVERIFY(s.lcnCall->removals() == std::vector<std::string>{"half_app 2.1.0"});
            QCOMPARE(heard.contains(QStringLiteral("big_app")), isOwn);
            if (!isOwn) QCOMPARE(heard, QStringLiteral("half_app was not uninstalled: another app needs it"));
            QCOMPARE(s.notice.size(), 1);
            QVERIFY2(s.notice.first().contains(QStringLiteral("is needed by big_app@1.0.0")), qUtf8Printable(s.notice.first()));
        }
    }
    // Of several that go together one is needed by a package that stays.
    void oneOfSeveralIsNeeded() {
        Shell s;
        s.has({"2.1.0"}, {"half_module"}, "half_module", "2.1.0");
        s.uninstalls({"half_app", "other_app"}, /*byBasecampsOwn=*/false, /*isYes=*/false);
        QCOMPARE(s.notPossible, QStringLiteral("half_app is needed by big_app.\nother_app is not among the installed packages."));
        const QString heard = s.uninstalls({"half_app", "other_app"}, /*byBasecampsOwn=*/false);
        QVERIFY2(heard.startsWith(QStringLiteral("Not uninstalled: ")) && heard.contains(QStringLiteral("half_app (another app needs it)")) &&
                     !heard.contains(QStringLiteral("big_app")), qUtf8Printable(heard));
        QCOMPARE(s.notice, QStringList{QStringLiteral("half_app is needed by big_app. Nothing was removed.")});
        nothingWent(s);
        s.uninstalls({"half_app", "big_app"}, /*byBasecampsOwn=*/false, /*isYes=*/false);
        QCOMPARE(s.notPossible, QString());   // together they can go
    }
    // logosd answers such a retirement with "ok" and an error in it, and the instance stays: it is asked once more, at the revision of then.
    void anInstanceThatChangesMeanwhileIsRetiredAllTheSame() {
        Shell s;
        s.has({"2.1.0"}, {"half_module"}, "half_module");
        s.logosd->beforeNext("retire_module", "half_module", /*byCommand=*/false);
        QCOMPARE(s.uninstalls({"half_app"}), QStringLiteral("done"));
        QCOMPARE(s.logosd->asked("retire_module"), 2);
        QVERIFY(s.logosd->retired() == std::vector<std::string>{"m-1"});
        QVERIFY(s.lcnCall->removals() == std::vector<std::string>{"half_app 2.1.0"});
    }
    // It is no "yes" either, and the next step would remove the package.
    void aRetirementWhoseAnswerCannotBeReadIsNone() {
        for (const auto& [answer, says] : {std::pair{played::Value::array({}), "the Runtime's answer cannot be read"},
                                           std::pair{played::Value::map({played::field("error", played::Value::map({}))}), "the Runtime refused it without a reason"}}) {
            Shell s;
            s.has({"2.1.0"}, {"half_module"}, "half_module");
            s.logosd->answers("retire_module", answer);
            const QString heard = s.uninstalls({"half_app"});
            QVERIFY2(heard.contains(QLatin1String(says)) && heard.endsWith(QStringLiteral("The package was not removed.")), qUtf8Printable(heard));
            QVERIFY(s.lcnCall->removals().empty());
        }
    }
    void beforeTheListIsReadNothingIsTouched() {
        Shell s;
        s.logosd->addInstance("m-1", "half_app");
        const QString heard = s.uninstalls({"half_app"});
        QCOMPARE(heard, QStringLiteral("half_app was not uninstalled: The installed packages could not be read. Try again in a moment. Nothing was removed."));
        QCOMPARE(s.notPossible, QString());
        nothingWent(s);
    }
    // The reading after the yes fails: nothing goes by the lists of before, whatever they say. The person hears it, and whoever asked too.
    void withoutAListOfNowNothingIsTouched() {
        const QString says = QStringLiteral("The installed packages could not be read. Try again in a moment. Nothing was removed.");
        for (const bool wasNeeded : {false, true}) {
            Shell s;
            s.has({"2.1.0"}, {"half_module"}, "half_module", wasNeeded ? "2.1.0" : QString());
            s.meanwhile = [&] { s.lcnCall->works = false; };
            QCOMPARE(s.uninstalls({"half_app"}, /*byBasecampsOwn=*/false), QStringLiteral("half_app was not uninstalled: ") + says);
            QCOMPARE(s.notice, QStringList{says});
            nothingWent(s);
        }
    }
    // The same for several: one reading, and one notice for all that are left.
    void ofSeveralTheRestStaysOnce() {
        const QString says = QStringLiteral("The installed packages could not be read. Try again in a moment.");
        for (const bool isOneGone : {false, true}) {
            Shell s;
            s.has({"2.1.0"}, {"half_module"}, "half_module", "2.1.0");
            s.meanwhile = [&] { isOneGone ? s.lcnCall->endsWithARemoval = true : s.lcnCall->works = false; };
            QCOMPARE(s.uninstalls({"half_app", "big_app"}, /*byBasecampsOwn=*/false),
                     QStringLiteral("Not uninstalled: %1 (%2)").arg(isOneGone ? "half_app" : "half_app, big_app", says));
            QCOMPARE(s.notice, QStringList{says});
            if (!isOneGone) nothingWent(s);
            else QVERIFY(s.lcnCall->removals() == std::vector<std::string>{"big_app 1.0.0"} && s.logosd->retired().empty());
        }
    }
    // It is no package, whatever its own file says.
    void anAppOfBasecampsOwnIsNotTouched() {
        for (const char* version : {"", ",\"version\":\"1.0.0\""}) {
            Shell s;
            s.logosd->addInstance("m-1", "half_app");
            s.lcnCall->setInstalled(QByteArray("[{\"name\":\"half_app\",\"installType\":\"embedded\"") + version + "}]", {});
            s.lcnCall->works = true;
            s.packages->refresh();
            QTRY_VERIFY_WITH_TIMEOUT(s.packages->dependencyDataReady(), 20000);
            const QString heard = s.uninstalls({"half_app"});
            QVERIFY2(heard.contains(QStringLiteral("comes with Logos Basecamp and is not uninstalled")), qUtf8Printable(heard));
            nothingWent(s);
        }
    }
    // Both are to go, in whichever order they were named: the one that needs the other goes first, and then the other is free.
    void aPackageGoesTogetherWithTheOneThatNeedsIt() {
        for (const QStringList& names : {QStringList{"half_app", "big_app"}, QStringList{"big_app", "half_app"}}) {
            Shell s;
            s.has({"2.1.0"}, {"half_module"}, "half_module", "2.1.0");
            QCOMPARE(s.uninstalls(names), QStringLiteral("done"));
            QVERIFY(s.lcnCall->removals() == (std::vector<std::string>{"big_app 1.0.0", "half_app 2.1.0"}));
            QVERIFY(s.logosd->retired() == std::vector<std::string>{"m-1"});
        }
    }

    void aNodeWithoutAPackageManagerHasNoPackages() {
        Shell s(/*packageManager=*/false);
        s.packages->refresh();
        QTRY_VERIFY_WITH_TIMEOUT(!s.packages->installedUnknown() && s.packages->dependencyDataReady(), 20000);
        QTest::qWait(3000);
        QCOMPARE(s.lcnCall->lists.load(), 1);
    }

    void aCatalogueThatCouldNotBeReadIsReadAtTheNextNeed() {
        Shell s;
        int went = 0;
        s.packages->whenCatalogLoaded([&] { ++went; });
        QVERIFY(s.packages->appsLoading());
        QTRY_COMPARE_WITH_TIMEOUT(went, 1, 20000);   // who waits goes on without it
        QVERIFY(!s.packages->catalogFetched() && !s.packages->appsLoading());
        s.lcnCall->works = true;
        s.packages->whenCatalogLoaded([&] { ++went; });
        s.packages->whenCatalogLoaded([&] { ++went; });   // one reading serves both
        QTRY_COMPARE_WITH_TIMEOUT(went, 3, 20000);
        QVERIFY(s.packages->catalogFetched());
        s.packages->requestCatalog();
        QTest::qWait(200);
        QCOMPARE(s.lcnCall->catalogs.load(), 2);
    }

    // An app was installed after the question that is out: its answer does not know it.
    void whoWaitsGetsAListFromAfterTheyAsked() {
        Shell s;
        s.lcnCall->works = true;
        s.lcnCall->hold();
        s.packages->refresh();
        QTRY_COMPARE_WITH_TIMEOUT(s.lcnCall->lists.load(), 1, 20000);
        s.lcnCall->setPackage("new_app");
        int told = 0;
        bool knew = true;
        for (int i = 0; i < 2; ++i)
            s.packages->whenInstalledRead([&] {
                ++told;
                knew = knew && s.packages->installType(QStringLiteral("new_app")) == QLatin1String("user");
            });
        QTest::qWait(200);
        QCOMPARE(told, 0);
        s.lcnCall->letAnswer();
        QTRY_COMPARE_WITH_TIMEOUT(told, 2, 20000);
        QVERIFY(knew);
        QCOMPARE(s.lcnCall->lists.load(), 2);
    }

    // The same for a catalogue: whoever changed it is told once, of the one that was read after the change.
    void aCatalogueThatChangedMeanwhileIsReadAgain() {
        Shell s;
        s.lcnCall->works = true;
        QSignalSpy done(s.packages.get(), &PackageCoordinator::repositoryOperationCompleted);
        s.lcnCall->hold();
        s.packages->requestCatalog();
        QTRY_COMPARE_WITH_TIMEOUT(s.lcnCall->catalogs.load(), 1, 20000);
        s.lcnCall->setPackage("new_app");
        s.packages->refreshCatalogs();
        s.packages->refreshCatalogs();
        bool knew = false;
        s.packages->whenCatalogLoaded([&] { knew = !s.apps.rowDataByName(QStringLiteral("new_app"), QString()).isEmpty(); });
        QTest::qWait(200);
        QCOMPARE(done.count(), 0);
        s.lcnCall->letAnswer();
        QTRY_COMPARE_WITH_TIMEOUT(done.count(), 1, 20000);
        QVERIFY(knew && done.first().at(2).toBool());
        QTest::qWait(200);
        QCOMPARE(done.count(), 1);
        QCOMPARE(s.lcnCall->catalogs.load(), 2);
    }
};

QTEST_MAIN(UnreadPackagesTest)
#include "unread_packages_test.moc"

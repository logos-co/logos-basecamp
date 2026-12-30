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
        ~Shell() {
            packages.reset();
            plugins.reset();
            modules.reset();
            logos::lcn::workers::waitAll(10000);
        }
    };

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

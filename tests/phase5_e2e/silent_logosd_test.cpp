// The window while logosd and the Package Manager say nothing: it runs on, whatever it reads again by itself or because a person asks
// for it, and what they say in the end is on its pages. MainUIBackend with all that it owns is the window's own; logosd, lcn_call
// and intents_module are played.
#include "../support/PlayedLcnCall.h"

#include "CoreModuleManager.h"
#include "MainUIBackend.h"
#include "ModuleInstanceModel.h"
#include "PackageCoordinator.h"
#include "intents/IntentsModuleHost.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"

#include <QApplication>
#include <QElapsedTimer>
#include <QPointer>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>

#include <algorithm>
#include <memory>

namespace {

// The longest that the window's thread did not come round.
class Heartbeat : public QObject {
public:
    Heartbeat() {
        m_since.start();
        connect(&m_timer, &QTimer::timeout, this, [this]() { m_longest = std::max(m_longest, m_since.restart()); });
        m_timer.start(10);
    }
    qint64 longest() const { return std::max(m_longest, m_since.elapsed()); }
    void again() { m_longest = 0; m_since.restart(); }

private:
    QTimer m_timer;
    QElapsedTimer m_since;
    qint64 m_longest = 0;
};

QStringList names(const QAbstractItemModel* model) {
    const int role = model->roleNames().key("name");
    QStringList out;
    for (int row = 0; row < model->rowCount(); ++row) out << model->index(row, 0).data(role).toString();
    return out;
}

// The window with all that it owns, which has read everything once; logosd, lcn_call and intents_module are played.
struct Shown {
    QTemporaryDir user, dir{QDir::tempPath() + QStringLiteral("/sl-XXXXXX")};
    std::unique_ptr<played::Logosd> logosd;
    std::unique_ptr<played::LcnCall> packages;
    std::unique_ptr<logos::lcn::LcnCoreRuntime> core;
    std::unique_ptr<MainUIBackend> window;
    QPointer<IntentsModuleHost> intents;
    QPointer<PackageCoordinator> apps;

    ~Shown() {   // nobody reads by `core` any more when it goes
        window.reset();
        if (logosd) logosd->letAnswer();
        if (packages) packages->letAnswer();
        (void)logos::lcn::workers::waitAll(60000);
    }
    void open() {
        qputenv("LOGOS_USER_DIR", user.path().toUtf8());
        played::makeSession(dir.path(), /*packageManager=*/true);
        logosd = std::make_unique<played::Logosd>(dir.path() + QStringLiteral("/run/logosctl.sock"));
        logosd->setModules({"intents_module", "first_module"});
        packages = std::make_unique<played::LcnCall>(dir.path() + QStringLiteral("/run/lcn_call.sock"));
        packages->works = true;
        packages->hold();

        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = dir.path();
        core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(c));
        core->start();
        QVERIFY(core->hasAnswered());
        LogosBasecamp::HostProfile profile;
        profile.useUserModules = false;
        profile.intentsModule = true;
        intents = new IntentsModuleHost([](const QString& method, const QVariantList&, IntentsModuleHost::Reply reply) {
            reply(method == QLatin1String("claim") ? QStringLiteral(R"({"ok":true,"secret":"s","presenter_id":"basecamp_shell"})") : QStringLiteral(R"({"ok":true,"items":[]})"));
        });
        window = std::make_unique<MainUIBackend>(core.get(), profile, intents);
        apps = window->findChild<PackageCoordinator*>();
        QVERIFY(apps);
        window->appsInspectorShown();
        QVERIFY(window->modulesLoading());   // there is no list to show yet
        packages->letAnswer();
        QTRY_VERIFY(!window->modulesLoading());
        intents->claim();
        QTRY_VERIFY(intents->isReady());
        QTRY_VERIFY(window->dependencyDataReady());
        QTRY_VERIFY(names(window->coreModulesModel()).contains(QStringLiteral("first_module")));
    }
};

}  // namespace

class SilentLogosdTest : public QObject {
    Q_OBJECT

private slots:
    void theWindowRunsOnAndShowsTheAnswersInTheEnd_data() {
        QTest::addColumn<bool>("asked");
        QTest::addColumn<bool>("opened");
        QTest::newRow("nobody touches it") << false << false;
        QTest::newRow("the inspectors are opened") << false << true;
        QTest::newRow("everything is read again") << true << false;
    }
    void theWindowRunsOnAndShowsTheAnswersInTheEnd() {
        QFETCH(bool, asked);
        QFETCH(bool, opened);
        Shown s;
        s.open();
        if (QTest::currentTestFailed()) return;
        played::Logosd& logosd = *s.logosd;
        played::LcnCall& packages = *s.packages;
        auto& window = s.window;
        const auto& apps = s.apps;

        // From here on nobody answers. The window reads its modules every two seconds by itself, and all else as after a link, an
        // app that opened, a Reload in Settings, and a new catalogue.
        QSignalSpy catalogue(window.get(), &MainUIBackend::repositoryOperationCompleted);
        logosd.hold();
        packages.hold();
        Heartbeat heart;
        if (asked) {
            window->refreshUiModules();
            window->refreshCoreModules();
            window->refreshCatalogs();
        }
        if (opened) {
            window->appsInspectorShown();
            window->moduleInspectorShown();
        }
        QTest::qWait(9000);
        QVERIFY2(heart.longest() < 1000, qPrintable(QStringLiteral("the window stood still for %1 ms").arg(heart.longest())));
        qInfo() << "the longest pause of the window:" << heart.longest() << "ms";
        // What was known is still there, and the pages say that they wait for what somebody asked.
        QCOMPARE(window->modulesLoading(), asked);
        QCOMPARE(window->appsLoading(), asked);
        QVERIFY(catalogue.isEmpty());
        QVERIFY(names(window->coreModulesModel()).contains(QStringLiteral("first_module")));
        QCOMPARE(apps->installType(QStringLiteral("kept_app")), QStringLiteral("user"));

        logosd.setModules({"intents_module", "second_module"});
        packages.setPackage("new_app");
        logosd.letAnswer();
        packages.letAnswer();
        heart.again();
        QTRY_VERIFY_WITH_TIMEOUT(names(window->coreModulesModel()).contains(QStringLiteral("second_module")), 20000);
        QVERIFY(!names(window->coreModulesModel()).contains(QStringLiteral("first_module")));
        QTRY_VERIFY_WITH_TIMEOUT(!window->modulesLoading() && !window->appsLoading(), 20000);
        QCOMPARE(catalogue.count(), asked ? 1 : 0);
        QVERIFY(!asked || catalogue.first().at(2).toBool());
        window->refreshUiModules();
        QTRY_COMPARE_WITH_TIMEOUT(apps->installType(QStringLiteral("new_app")), QStringLiteral("user"), 20000);
        QVERIFY2(heart.longest() < 1000, qPrintable(QStringLiteral("the window stood still for %1 ms").arg(heart.longest())));

        // It ends without waiting for them.
        logosd.hold();
        packages.hold();
        window->refreshUiModules();
        QTest::qWait(100);
        heart.again();
        window->beginShutdown();
        window.reset();
        QVERIFY(heart.longest() < 1000);
        logosd.letAnswer();
        packages.letAnswer();
        QVERIFY(logos::lcn::workers::waitAll(20000));
    }

    void aModuleStartsBesideTheWindow_data() {
        QTest::addColumn<bool>("byHand");
        QTest::newRow("intents_module, which had stopped") << false;
        QTest::newRow("Load in the Module Inspector, twice") << true;
    }
    void aModuleStartsBesideTheWindow() {
        QFETCH(bool, byHand);
        Shown s;
        s.open();
        if (QTest::currentTestFailed()) return;

        // logosd takes the start and does not answer it.
        Heartbeat heart;
        s.logosd->holdEach("start_module");
        if (byHand) {
            s.window->loadCoreModule(QStringLiteral("second_module"));
            s.window->loadCoreModule(QStringLiteral("second_module"));
        } else {
            s.logosd->setModules({"first_module"});
        }
        QTRY_COMPARE_WITH_TIMEOUT(s.logosd->asked("start_module"), 1, 20000);
        QTest::qWait(5000);
        QVERIFY2(heart.longest() < 1000, qPrintable(QStringLiteral("the window stood still for %1 ms").arg(heart.longest())));
        QCOMPARE(s.logosd->asked("start_module"), 1);

        // What it says in the end is on the page, and the window ends while the next start waits.
        s.logosd->setModules({"intents_module", "first_module", "second_module"});
        s.logosd->letAnswer();
        QTRY_VERIFY_WITH_TIMEOUT(names(s.window->coreModulesModel()).contains(QStringLiteral("second_module")), 20000);
        QTRY_VERIFY_WITH_TIMEOUT(s.intents->isReady(), 20000);
        s.logosd->holdEach("start_module");
        s.window->loadCoreModule(QStringLiteral("third_module"));
        QTRY_COMPARE_WITH_TIMEOUT(s.logosd->asked("start_module"), 2, 20000);
        heart.again();
        s.window->beginShutdown();
        s.window.reset();
        QVERIFY(heart.longest() < 1000);
        s.logosd->letAnswer();
        QVERIFY(logos::lcn::workers::waitAll(20000));
    }

    void whatTheNodeThatWasLeftHasIsForgotten_data() {
        QTest::addColumn<bool>("own");
        QTest::newRow("for one that does not answer") << false;
        QTest::newRow("for one of its own, which cannot start") << true;
    }
    void whatTheNodeThatWasLeftHasIsForgotten() {
        QFETCH(bool, own);
        Shown s;
        s.open();
        if (QTest::currentTestFailed()) return;
        QTRY_COMPARE(s.apps->installType(QStringLiteral("kept_app")), QStringLiteral("user"));
        QVERIFY(!s.window->installedUnknown());

        // One reading of its packages is still out.
        s.packages->hold();
        const int lists = s.packages->lists;
        s.window->refreshUiModules();
        QTRY_COMPARE(s.packages->lists.load(), lists + 1);
        QTemporaryDir other(QDir::tempPath() + QStringLiteral("/sl-XXXXXX"));
        QFile inTheWay(other.filePath(QStringLiteral("f")));   // where its folder would be
        QVERIFY(inTheWay.open(QIODevice::WriteOnly));
        logos::lcn::NodeConnectionConfig c;
        c.mode = own ? logos::lcn::NodeConnectionMode::ManagedLocal : logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = own ? inTheWay.fileName() : other.path();
        QVERIFY(!s.window->findChild<CoreModuleManager*>()->switchNodeMode(c));

        // Not known is not "nothing is installed". What the reading brings is not this node's, and the other one is asked for nothing.
        for (int look = 0; look < 2; ++look) {
            QVERIFY(s.window->installedUnknown());
            QVERIFY(s.apps->installType(QStringLiteral("kept_app")).isEmpty());
            QCOMPARE(s.packages->lists.load(), lists + 1);
            s.packages->letAnswer();
            QTest::qWait(8000);
        }
    }
};

QTEST_MAIN(SilentLogosdTest)
#include "silent_logosd_test.moc"

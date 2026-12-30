// The window while logosd and the Package Manager say nothing: it runs on, whatever it reads again by itself or because a person asks
// for it, and what they say in the end is on its pages. MainUIBackend with all that it owns is the window's own; logosd, lcn_call
// and intents_module are played.
#include "../support/PlayedLcnCall.h"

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
        QTemporaryDir user, dir(QDir::tempPath() + QStringLiteral("/sl-XXXXXX"));
        qputenv("LOGOS_USER_DIR", user.path().toUtf8());
        played::makeSession(dir.path(), /*packageManager=*/true);
        played::Logosd logosd(dir.path() + QStringLiteral("/run/logosctl.sock"));
        logosd.setModules({"intents_module", "first_module"});
        played::LcnCall packages(dir.path() + QStringLiteral("/run/lcn_call.sock"));
        packages.works = true;
        packages.hold();

        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = dir.path();
        logos::lcn::LcnCoreRuntime core(std::move(c));
        core.start();
        QVERIFY(core.hasAnswered());
        LogosBasecamp::HostProfile profile;
        profile.useUserModules = false;
        profile.intentsModule = true;
        QPointer<IntentsModuleHost> intents = new IntentsModuleHost([](const QString& method, const QVariantList&, IntentsModuleHost::Reply reply) {
            reply(method == QLatin1String("claim") ? QStringLiteral(R"({"ok":true,"secret":"s","presenter_id":"basecamp_shell"})") : QStringLiteral(R"({"ok":true,"items":[]})"));
        });
        auto window = std::make_unique<MainUIBackend>(&core, profile, intents);
        const QPointer<PackageCoordinator> apps = window->findChild<PackageCoordinator*>();
        QVERIFY(apps);
        window->appsInspectorShown();
        QVERIFY(window->modulesLoading());   // there is no list to show yet
        packages.letAnswer();
        QTRY_VERIFY(!window->modulesLoading());
        intents->claim();
        QTRY_VERIFY(intents->isReady());
        QTRY_VERIFY(window->dependencyDataReady());
        QTRY_VERIFY(names(window->coreModulesModel()).contains(QStringLiteral("first_module")));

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
};

QTEST_MAIN(SilentLogosdTest)
#include "silent_logosd_test.moc"

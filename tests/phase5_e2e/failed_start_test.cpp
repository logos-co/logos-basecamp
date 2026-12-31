// An app whose backend does not start. The Runtime answers a start that began and failed like any other, with the state that it ended in:
// the app does not open then, the person reads why, and its backend is stopped, or logosd would try on behind an app that nobody sees.
// UIPluginManager as the shell module builds it; logosd is played.
#include "../support/PlayedLogosd.h"

#include "CoreModuleManager.h"
#include "PluginLoader.h"
#include "UIPluginManager.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"
#include "views/IViewSurfaceHost.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

#include <memory>

namespace {

const QString kApp = QStringLiteral("notes_ui");
const QString kBackend = QStringLiteral("notes_ui_backend");
const QString kNeeded = QStringLiteral("store_module");   // another module, which other apps may use as well

// A view that is there at once.
class Surface final : public logos::views::IViewSurfaceHost {
public:
    explicit Surface(QObject* parent) : IViewSurfaceHost(parent) {}
    QWidget* widget() const override { return m_container.get(); }
    QQuickWidget* quickWidget() const override { return nullptr; }
    LogosQmlBridge* bridge() const override { return nullptr; }
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession() const override { return {}; }
    QString appName() const override { return m_app; }
    QString backendModule() const override { return {}; }
    bool isLoaded() const override { return true; }
    void load(const logos::views::ViewSurfaceSpec& spec) override {
        m_app = spec.appName;
        emit surfaceReady(m_app, m_container.get());
    }
    bool reload() override { return false; }
    void unload() override {}
    void stopView() override {}

private:
    std::unique_ptr<QWidget> m_container = std::make_unique<QWidget>();
    QString m_app;
};

const played::Start kFails{"error", "initialization-failed", "_MODULE_init() failed with MODULE_ERROR"};
const played::Start kForAnother{"error", "initialization-failed", "_MODULE_init() failed with VERSION_MISMATCH"};

played::Start after(int readings, played::Start start) {
    start.underWay = readings;
    return start;
}

}  // namespace

Q_DECLARE_METATYPE(played::Start)

class FailedStartTest : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<played::Logosd> m_logosd;
    std::unique_ptr<logos::lcn::LcnCoreRuntime> m_core;
    std::unique_ptr<CoreModuleManager> m_modules;
    std::unique_ptr<UIPluginManager> m_manager;

private slots:
    void initTestCase() {
        qRegisterMetaType<QWidget*>("QWidget*");
        PluginLoader::setFormASurfaceFactory([](QObject* parent) -> logos::views::IViewSurfaceHost* { return new Surface(parent); });
    }
    void init() {
        m_dir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/fs-XXXXXX"));
        qputenv("LOGOS_USER_DIR", m_dir->path().toUtf8());
        played::makeSession(m_dir->path(), /*packageManager=*/false);
        m_logosd = std::make_unique<played::Logosd>(m_dir->path() + QStringLiteral("/run/logosctl.sock"));
        m_logosd->setModules({});
        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = m_dir->path();
        m_core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(c));
        m_core->start();
        QVERIFY(m_core->hasAnswered());
        m_modules = std::make_unique<CoreModuleManager>(m_core.get());
        m_manager = std::make_unique<UIPluginManager>(m_modules.get());
        const QVariantList installed{QVariantMap{
            {QStringLiteral("name"), kApp},
            {QStringLiteral("view"), QStringLiteral("Main.qml")},
            {QStringLiteral("backend"), kBackend},
            {QStringLiteral("dependencies"), QVariantList{kNeeded}},
            {QStringLiteral("installDir"), m_dir->filePath(kApp)},
            {QStringLiteral("installType"), QStringLiteral("user")}}};
        QVERIFY(QMetaObject::invokeMethod(m_manager.get(), "onUiPluginsFetched", Q_ARG(QVariantList, installed)));
    }
    void cleanup() {
        m_manager.reset();
        m_modules.reset();
        m_core.reset();
        m_logosd.reset();
        QVERIFY(logos::lcn::workers::waitAll(60000));
    }

    void anAppOpensOnlyWithWhatItNeeds_data() {
        QTest::addColumn<QString>("module");
        QTest::addColumn<played::Start>("start");
        QTest::addColumn<QString>("says");   // empty: the app opens
        const QString failed = QStringLiteral("notes_ui cannot open: %1 did not start: initialization-failed (_MODULE_init() failed with MODULE_ERROR)");
        const QString own = QStringLiteral(
            "This app was made for another version of Logos Core and cannot start here. To use it, uninstall it and install it again. "
            "What it has kept so far stays on this computer, but the new install starts without it.\n\n"
            "notes_ui_backend did not start: initialization-failed (_MODULE_init() failed with VERSION_MISMATCH)");
        const QString needed = QStringLiteral(
            "This app needs store_module, which was made for another version of Logos Core and cannot start here. To use it, uninstall this app "
            "and all others that need store_module, and install them again. What they have kept so far stays on this computer, but the new "
            "installs start without it.\n\n"
            "store_module did not start: initialization-failed (_MODULE_init() failed with VERSION_MISMATCH)");
        QTest::newRow("all of it starts") << kBackend << played::Start{} << QString();
        QTest::newRow("its backend fails") << kBackend << kFails << failed.arg(kBackend);
        QTest::newRow("its backend was made for another version") << kBackend << kForAnother << own;
        QTest::newRow("a module that it needs fails") << kNeeded << kFails << failed.arg(kNeeded);
        QTest::newRow("a module that it needs was made for another version") << kNeeded << kForAnother << needed;
        QTest::newRow("it ends without a word why") << kBackend << played::Start{"error"}
                                                    << QStringLiteral("notes_ui cannot open: notes_ui_backend did not start: logosd gave no reason");
        QTest::newRow("it is stopped meanwhile") << kBackend << played::Start{"unloaded"}
                                                 << QStringLiteral("notes_ui cannot open: notes_ui_backend did not start: it was stopped");
        // logosd tries again by itself, and Basecamp's question comes into such a try.
        QTest::newRow("a try of logosd's ends well") << kBackend << after(3, {}) << QString();
        QTest::newRow("a try of logosd's fails") << kBackend << after(3, kForAnother) << own;
        // As long as Basecamp waits, and it is still starting: the view waits for it.
        QTest::newRow("it takes very long") << kBackend << after(100000, {}) << QString();
    }
    void anAppOpensOnlyWithWhatItNeeds() {
        QFETCH(QString, module);
        QFETCH(played::Start, start);
        QFETCH(QString, says);
        m_logosd->startsAs(module.toStdString(), start);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        QSignalSpy ready(m_manager.get(), &UIPluginManager::appReady);
        m_manager->loadUiModule(kApp);
        QTRY_VERIFY_WITH_TIMEOUT(notice.count() + ready.count() > 0, 60000);
        QCOMPARE(notice.isEmpty() ? QString() : notice.first().at(1).toString(), says);
        QCOMPARE(m_manager->surfaceFor(kApp) != nullptr, says.isEmpty());
        QVERIFY(m_manager->loadingModules().isEmpty());
        // The app's own is stopped after every failure. What other apps use too is left as it is.
        const std::vector<std::string> stopped = says.isEmpty() ? std::vector<std::string>{} : std::vector{kBackend.toStdString()};
        QTRY_COMPARE(m_logosd->stopped(), stopped);
        QTest::qWait(200);
        QCOMPARE(m_logosd->stopped(), stopped);
    }

    // The button in the page of the modules.
    void aModuleThatIsStartedAgainSaysHowItEnded() {
        QString why;
        QVERIFY(m_modules->recoverModule(kNeeded, &why));
        QVERIFY(why.isEmpty());
        m_logosd->startsAs(kNeeded.toStdString(), kFails);
        QVERIFY(!m_modules->recoverModule(kNeeded, &why));
        QCOMPARE(why, QStringLiteral("initialization-failed (_MODULE_init() failed with MODULE_ERROR)"));
    }
};

QTEST_MAIN(FailedStartTest)
#include "failed_start_test.moc"

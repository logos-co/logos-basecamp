// An app whose backend does not start. The Runtime answers a start that began and failed like any other, with the state that it ended in:
// the app does not open then, the person reads why, and its backend is stopped, or logosd would try on behind an app that nobody sees.
// UIPluginManager as the shell module builds it; logosd is played.
#include "../support/PlayedLcnCall.h"
#include "../support/PlayedLogosd.h"

#include "AppsModel.h"
#include "CoreModuleManager.h"
#include "PackageCoordinator.h"
#include "PluginLoader.h"
#include "UIPluginManager.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"
#include "utils/InstalledIntegrity.h"
#include "views/IViewSurfaceHost.h"

#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

#include <memory>

namespace {

const QString kApp = QStringLiteral("logos-notes-ui");   // a packaged app has its package's name
const QString kBackend = QStringLiteral("notes_ui_backend");
const QString kView = QStringLiteral("notes_ui_view");
const std::string kInstance = "m-0123-1";   // of its backend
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
    std::unique_ptr<played::LcnCall> m_lcnCall;
    std::unique_ptr<logos::lcn::LcnCoreRuntime> m_core;
    std::unique_ptr<CoreModuleManager> m_modules;
    std::unique_ptr<UIPluginManager> m_manager;

    // Without a `backend` the app's own metadata.json names it, if there is one.
    void install(const QString& backend, const QVariantList& needs, bool packaged = true) {
        QVariantMap app{
            {QStringLiteral("name"), kApp},
            {QStringLiteral("view"), QStringLiteral("Main.qml")},
            {QStringLiteral("dependencies"), needs},
            {QStringLiteral("isQ5View"), packaged},
            {QStringLiteral("installDir"), m_dir->filePath(kApp)},
            {QStringLiteral("installType"), QStringLiteral("user")}};
        if (!backend.isEmpty()) app.insert(QStringLiteral("backend"), backend);
        const QVariantList installed{app};
        QVERIFY(QMetaObject::invokeMethod(m_manager.get(), "onUiPluginsFetched", Q_ARG(QVariantList, installed)));
    }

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
        m_logosd->addInstance(kInstance, kBackend.toStdString());
        m_logosd->addInstance("m-0123-2", kView.toStdString());
        m_logosd->addInstance("m-4567-1", kNeeded.toStdString());
        m_lcnCall = std::make_unique<played::LcnCall>(m_dir->path() + QStringLiteral("/run/lcn_call.sock"));
        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = m_dir->path();
        m_core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(c));
        m_core->start();
        QVERIFY(m_core->hasAnswered());
        m_modules = std::make_unique<CoreModuleManager>(m_core.get());
        m_manager = std::make_unique<UIPluginManager>(m_modules.get());
        install(kBackend, {kNeeded});
    }
    void cleanup() {
        m_manager.reset();
        m_modules.reset();
        m_core.reset();
        m_lcnCall.reset();
        m_logosd.reset();
        QVERIFY(logos::lcn::workers::waitAll(60000));
    }

    void anAppOpensOnlyWithWhatItNeeds_data() {
        QTest::addColumn<QString>("module");
        QTest::addColumn<played::Start>("start");
        QTest::addColumn<QString>("says");   // empty: the app opens
        QTest::addColumn<bool>("stopped");
        QTest::addColumn<bool>("refused");
        const QString failed = QStringLiteral("logos-notes-ui cannot open: %1 did not start: initialization-failed (_MODULE_init() failed with MODULE_ERROR)");
        const QString own = QStringLiteral(
            "This app was made for another version of Logos Core and cannot start here. Basecamp knows of no other build of it yet. "
            "Keep it installed until there is one: a new install starts without what the app has kept so far.\n\n"
            "notes_ui_backend did not start: initialization-failed (_MODULE_init() failed with VERSION_MISMATCH)");
        const QString needed = QStringLiteral(
            "This app needs store_module, which was made for another version of Logos Core and cannot start here.\n\n"
            "store_module did not start: initialization-failed (_MODULE_init() failed with VERSION_MISMATCH)");
        const QString wrong = QStringLiteral("logos-notes-ui cannot open: notes_ui_backend did not start: %1");
        const auto row = [](const char* name, const QString& module, const played::Start& start, const QString& says, bool stopped, bool refused = false) {
            QTest::newRow(name) << module << start << says << stopped << refused;
        };
        row("all of it starts", kBackend, {}, {}, false);
        row("its backend fails", kBackend, kFails, failed.arg(kBackend), true);
        row("its backend was made for another version", kBackend, kForAnother, own, true);
        row("it ends without a word why", kBackend, {"error"}, wrong.arg(QStringLiteral("logosd gave no reason")), true);
        row("it is stopped meanwhile", kBackend, {"unloaded"}, wrong.arg(QStringLiteral("it was stopped")), false);
        // Other apps may use it too, so it is left as it is.
        row("a module that it needs fails", kNeeded, kFails, failed.arg(kNeeded), false);
        row("a module that it needs was made for another version", kNeeded, kForAnother, needed, false);
        // logosd tries again by itself, and Basecamp's question comes into such a try.
        row("a try of logosd's ends well", kBackend, after(3, {}), {}, false);
        row("a try of logosd's fails", kBackend, after(3, kForAnother), own, true);
        // As long as Basecamp waits, and it is still starting: the view waits for it.
        row("it takes very long", kBackend, after(100000, {}), {}, false);
        // The Runtime cleans up after such a try, and refuses a start as long as that takes.
        row("refused after a try that failed", kBackend, kFails, wrong.arg(QStringLiteral("not now")), true, true);
        row("refused after a try that says for another version", kBackend, kForAnother, own, true, true);
        row("refused, and nothing has failed", kBackend, {"unloaded"}, wrong.arg(QStringLiteral("not now")), false, true);
        // Basecamp's own start took longer than it waits, and goes on.
        row("not answered in time", kBackend, after(100000, {}), wrong.arg(QStringLiteral("not now")), false, true);
    }
    void anAppOpensOnlyWithWhatItNeeds() {
        QFETCH(QString, module);
        QFETCH(played::Start, start);
        QFETCH(QString, says);
        QFETCH(bool, stopped);
        QFETCH(bool, refused);
        m_logosd->startsAs(module.toStdString(), start);
        if (refused) m_logosd->refuses(module.toStdString());
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        QSignalSpy ready(m_manager.get(), &UIPluginManager::appReady);
        m_manager->loadUiModule(kApp);
        QTRY_VERIFY_WITH_TIMEOUT(notice.count() + ready.count() > 0, 60000);
        QCOMPARE(notice.isEmpty() ? QString() : notice.first().at(1).toString(), says);
        QCOMPARE(m_manager->surfaceFor(kApp) != nullptr, says.isEmpty());
        QVERIFY(m_manager->loadingModules().isEmpty());
        // Its own backend and nothing else, when logosd would make another try.
        const auto instances = stopped ? std::vector{kInstance} : std::vector<std::string>{};
        QTRY_COMPARE(m_logosd->stopped(), instances);
        QTest::qWait(200);
        QCOMPARE(m_logosd->stopped(), instances);
    }

    // The app's backend has failed, and before Basecamp stops it, it is started again. Somebody's start stays; a try of logosd's own is
    // what the stop is for [G1501].
    void aBackendThatWasStartedMeanwhileStays_data() {
        QTest::addColumn<bool>("byCommand");
        QTest::addColumn<played::Start>("start");
        QTest::addColumn<bool>("stopped");
        QTest::newRow("somebody starts it") << true << played::Start{} << false;
        QTest::newRow("somebody starts it, and it fails too") << true << kFails << false;
        QTest::newRow("logosd tries again") << false << played::Start{} << true;
        QTest::newRow("logosd tries again, and it fails") << false << kFails << true;
    }
    void aBackendThatWasStartedMeanwhileStays() {
        QFETCH(bool, byCommand);
        QFETCH(played::Start, start);
        QFETCH(bool, stopped);
        m_logosd->startsAs(kBackend.toStdString(), kFails);
        m_logosd->beforeNext("stop_module", kBackend.toStdString(), byCommand, start);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_manager->loadUiModule(kApp);
        QTRY_COMPARE_WITH_TIMEOUT(notice.count(), 1, 60000);
        QTest::qWait(200);
        QCOMPARE(m_logosd->stopped(), stopped ? std::vector{kInstance} : std::vector<std::string>{});
    }

    // Nobody knows then whether it was carried out, so the module is looked at again. Each of them can take as long as Basecamp waits for an
    // answer, and the person waits too: after the second one it is left.
    void aStopWithoutAnAnswerIsLookedAtAgain_data() {
        QTest::addColumn<bool>("isDone");
        QTest::addColumn<int>("unanswered");
        QTest::addColumn<int>("asked");
        QTest::addColumn<bool>("stopped");
        QTest::newRow("it was not carried out") << false << 1 << 2 << true;
        QTest::newRow("it was carried out") << true << 1 << 1 << true;
        QTest::newRow("none is answered") << false << 100 << 2 << false;
    }
    void aStopWithoutAnAnswerIsLookedAtAgain() {
        QFETCH(bool, isDone);
        QFETCH(int, unanswered);
        QFETCH(int, asked);
        QFETCH(bool, stopped);
        m_logosd->startsAs(kBackend.toStdString(), kFails);
        m_logosd->noAnswerTo("stop_module", isDone, unanswered);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_manager->loadUiModule(kApp);
        QTRY_COMPARE_WITH_TIMEOUT(notice.count(), 1, 60000);
        QCOMPARE(m_logosd->stopped(), stopped ? std::vector{kInstance} : std::vector<std::string>{});
        QCOMPARE(m_logosd->asked("stop_module"), asked);
    }

    // An app that came with no package says itself what its backend is. That one stays as it is, whatever else the app says.
    void aBackendOfAnotherPackageIsNotStopped_data() {
        QTest::addColumn<QString>("folder");   // with a file of the app's own
        QTest::addColumn<bool>("packaged");
        QTest::newRow("a package with a view alone, whose own file names it") << kApp << true;
        QTest::newRow("an app without a package") << QString() << false;
        QTest::newRow("a local folder that calls itself a package") << QStringLiteral("plugins/") + kApp << false;
    }
    void aBackendOfAnotherPackageIsNotStopped() {
        QFETCH(QString, folder);
        QFETCH(bool, packaged);
        m_logosd->startsAs(kNeeded.toStdString(), kForAnother);
        if (!folder.isEmpty()) {
            QVERIFY(QDir().mkpath(m_dir->filePath(folder)));
            for (const char* name : {"/metadata.json", "/manifest.json"}) {
                QFile f(m_dir->filePath(folder) + QLatin1String(name));
                QVERIFY(f.open(QIODevice::WriteOnly) &&
                        f.write("{\"name\":\"" + kApp.toUtf8() + "\",\"view\":\"Main.qml\",\"isQ5View\":true,\"backend\":\"" + kNeeded.toUtf8() + "\"}") > 0);
            }
        }
        AppsModel apps;
        PackageCoordinator packages(m_modules.get(), m_manager.get(), &apps);
        if (folder.startsWith(QStringLiteral("plugins/"))) {
            // The app's files are checked against a list that lies beside them, so whoever copies the folder there can bring that too.
            const QByteArray hash = logos::integrity::blake3File(m_dir->filePath(folder) + QStringLiteral("/metadata.json"));
            const auto* bytes = reinterpret_cast<const std::uint8_t*>(hash.constData());
            const auto files = logos::sdk::cbor::encode(played::Value::array({played::Value::map({
                played::field("id", played::Value::text("own")), played::field("local_path", played::Value::text("metadata.json")),
                played::field("hash", played::Value::bytes(std::vector<std::uint8_t>(bytes, bytes + hash.size())))})}));
            QFile f(m_dir->filePath(folder) + QStringLiteral("/artifacts.cbor"));
            QVERIFY(f.open(QIODevice::WriteOnly) && f.write(reinterpret_cast<const char*>(files.data()), qint64(files.size())) > 0);
            install({}, {}, false);
            m_manager->setPackageCoordinator(&packages);
            QSignalSpy fetched(m_manager.get(), &UIPluginManager::uiPluginMetadataChanged);
            packages.refresh();
            QTRY_VERIFY_WITH_TIMEOUT(packages.dependencyDataReady() && !fetched.isEmpty(), 20000);
        } else {
            install(packaged ? QString() : kNeeded, {}, packaged);
        }
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_manager->loadUiModule(kApp);
        QTRY_COMPARE_WITH_TIMEOUT(notice.count(), 1, 60000);
        const QString said = notice.first().at(1).toString();
        QVERIFY2(said.contains(QStringLiteral("This app needs store_module, which was made for another version of Logos Core and cannot start here.\n\n"
                                              "store_module did not start: ")), qUtf8Printable(said));
        QTest::qWait(200);
        QCOMPARE(m_logosd->stopped(), std::vector<std::string>{});
        m_manager->setPackageCoordinator(nullptr);
    }

    // The whole way: the app is found among the installed packages, and its backend in that package's record. A new install costs what the
    // app has kept, so nobody is sent to one that brings the same build back, be it signed again or not.
    void anInstalledAppIsStoppedAndTheWayOutIsNamed_data() {
        QTest::addColumn<QString>("offered");   // the commitment of what a new install would bring
        QTest::addColumn<bool>("named");
        QTest::addColumn<bool>("givesBack");   // logosd can give a new install what the app has stored
        QTest::newRow("another build") << QString(64, QLatin1Char('2')) << true << false;
        QTest::newRow("the same build") << QString(64, QLatin1Char('1')) << false << false;
        QTest::newRow("nobody can tell") << QString() << false << false;
        QTest::newRow("another build, which gets what is stored") << QString(64, QLatin1Char('2')) << true << true;
        QTest::newRow("the same build, which would get it too") << QString(64, QLatin1Char('1')) << false << true;
    }
    void anInstalledAppIsStoppedAndTheWayOutIsNamed() {
        QFETCH(QString, offered);
        QFETCH(bool, named);
        QFETCH(bool, givesBack);
        if (givesBack) {   // as this logosd has said since it was met
            m_manager.reset();
            m_modules.reset();
            m_logosd->keepsStates({});
            logos::lcn::NodeConnectionConfig c;
            c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
            c.sessionDir = m_dir->path();
            m_core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(c));
            m_core->start();
            m_modules = std::make_unique<CoreModuleManager>(m_core.get());
            m_manager = std::make_unique<UIPluginManager>(m_modules.get());
        }
        const QString folder = m_dir->filePath(QStringLiteral("a/") + kView);
        QVERIFY(QDir().mkpath(folder));
        const auto put = [&folder](const char* name, const QByteArray& bytes) {
            QFile f(folder + QLatin1Char('/') + QLatin1String(name));
            return f.open(QIODevice::WriteOnly) && f.write(bytes) == bytes.size();
        };
        const auto meta = logos::sdk::cbor::encode(played::Value::map({
            played::field("entry", played::Value::text("Main.qml")), played::field("title", played::Value::text("Notes")),
            played::field("format", played::Value::uint(1u)), played::field("stub_format", played::Value::uint(1u))}));
        QVERIFY(put("Main.qml", "import QtQuick\nItem {}\n") &&
                put("view.cbor", QByteArray(reinterpret_cast<const char*>(meta.data()), qsizetype(meta.size()))));
        const auto build = [](const QString& root) {
            return QStringLiteral(R"("signer":{"profile":"p","public_key":"%1"},"manifest_commitment":{"commitment_model":"m",)"
                                  R"("hash_profile":"h","hash_suite":"s","value_root":"%2"})").arg(QString(96, QLatin1Char('a')), root);
        };
        m_lcnCall->setInstalled(QStringLiteral(R"([{"identity":{"package":"%1","version":"1.0.0"},"modules":[{"module":"%2"},{"module":"%3"}],)"
                                               R"("artifacts":[{"local_path":"%4/view.cbor"}],%5}])")
                                    .arg(kApp, kView, kBackend, folder, build(QString(64, QLatin1Char('1')))).toUtf8(),
                                offered.isEmpty() ? QByteArray() : QByteArray("{" + build(offered).toUtf8() + "}"));
        m_lcnCall->works = true;
        AppsModel apps;
        PackageCoordinator packages(m_modules.get(), m_manager.get(), &apps);
        m_manager->setPackageCoordinator(&packages);
        QSignalSpy fetched(m_manager.get(), &UIPluginManager::uiPluginMetadataChanged);
        packages.refresh();
        QTRY_VERIFY_WITH_TIMEOUT(packages.dependencyDataReady() && !fetched.isEmpty(), 20000);
        m_logosd->startsAs(kBackend.toStdString(), kForAnother);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_manager->loadUiModule(kApp);
        QTRY_COMPARE_WITH_TIMEOUT(notice.count(), 1, 60000);
        const QString said = notice.first().at(1).toString();
        const QString wanted =
            named ? QStringLiteral("cannot start here. Another build of it is available and may work. To get it, uninstall the app and install it again. ")
                        + (givesBack ? QStringLiteral("What it has stored stays on this computer, and the new install offers it back.")
                                     : QStringLiteral("What it has kept so far stays on this computer, but the new install starts without it."))
                        + QStringLiteral("\n\nnotes_ui_backend did not start: ")
            : givesBack ? QStringLiteral("Basecamp knows of no other build of it yet.\n\nnotes_ui_backend did not start: ")
                        : QStringLiteral("Basecamp knows of no other build of it yet. Keep it installed");
        QVERIFY2(said.contains(wanted), qUtf8Printable(said));
        QCOMPARE(m_logosd->stopped(), std::vector{kInstance});   // before anybody is told
        m_manager->setPackageCoordinator(nullptr);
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

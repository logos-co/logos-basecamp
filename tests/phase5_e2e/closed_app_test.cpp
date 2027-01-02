// An app whose tab is closed runs no more [G1547]: its view ends first, by its own surface, and then the modules that its package brought.
// And an app that came by itself is opened as it runs: what somebody has stopped since is not started again [G1517].
// UIPluginManager and PackageCoordinator as the shell module builds them; logosd and the Package Manager are played.
#include "../support/PlayedLcnCall.h"
#include "../support/PlayedLogosd.h"

#include "AppsModel.h"
#include "CoreModuleManager.h"
#include "PackageCoordinator.h"
#include "PluginLoader.h"
#include "UIPluginManager.h"
#include "lcn/LcnCoreRuntime.h"
#include "lcn/WorkerThreads.h"
#include "views/IViewSurfaceHost.h"

#include <QElapsedTimer>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QTimer>
#include <QWidget>

#include <algorithm>
#include <functional>
#include <memory>

namespace {

const QString kNotes = QStringLiteral("logos-notes-ui"), kBoard = QStringLiteral("logos-board-ui");   // the board needs the notes' package
const std::string kBackend = "notes_ui_backend", kIndex = "notes_index", kView = "notes_ui_view";     // no name is made from the app's
const std::string kBoardBackend = "board_engine", kBoardView = "board_ui_view";
const QString kBoardViewInstance = QStringLiteral("m-0123-4");
const QString kClock = QStringLiteral("logos-clock-ui");   // has to do with none of them
const std::string kClockView = "clock_ui_view", kClockBackend = "clock_ui_backend";
const QString kHall = QStringLiteral("logos-hall-ui");   // needs the board's package
const std::string kHallView = "hall_ui_view", kHallBackend = "hall_ui_backend";
const std::string kStore = "store_module";   // of another package, which has no view

const std::vector<std::string> kAll{kView, kBackend, kIndex, kBoardView, kBoardBackend, kClockView, kClockBackend, kHallView, kHallBackend, kStore};

using Did = std::vector<std::string>;

// A view that is there at once, or fails at once. It runs on when its tab is closed, until the test ends it.
class Surface final : public logos::views::IViewSurfaceHost {
public:
    static inline std::function<void(const std::string& view)> s_runs;
    static inline bool s_fails = false;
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
        if (std::exchange(s_fails, false)) {
            emit surfaceFailed(m_app, QStringLiteral("it cannot be shown"));
            return;
        }
        s_runs(spec.viewModule.toStdString());
        emit surfaceReady(m_app, m_container.get());
    }
    bool reload() override { return false; }
    void unload() override {}
    void stopView() override {}

private:
    std::unique_ptr<QWidget> m_container = std::make_unique<QWidget>();
    QString m_app;
};

}  // namespace

class ClosedAppTest : public QObject {
    Q_OBJECT

    std::unique_ptr<QTemporaryDir> m_dir;
    std::unique_ptr<played::Logosd> m_logosd;
    std::unique_ptr<played::LcnCall> m_lcnCall;
    std::unique_ptr<logos::lcn::LcnCoreRuntime> m_core;
    std::unique_ptr<CoreModuleManager> m_modules;
    std::unique_ptr<UIPluginManager> m_manager;
    std::unique_ptr<AppsModel> m_apps;
    std::unique_ptr<PackageCoordinator> m_packages;

    QString record(const QString& package, const std::vector<std::string>& modules, const QString& needs = {}) {
        const QString folder = m_dir->filePath(QStringLiteral("a/") + QString::fromStdString(modules.front()));
        if (!QDir().mkpath(folder)) qFatal("no folder");
        const auto put = [&folder](const char* name, const QByteArray& bytes) {
            QFile f(folder + QLatin1Char('/') + QLatin1String(name));
            if (!f.open(QIODevice::WriteOnly) || f.write(bytes) != bytes.size()) qFatal("not written");
        };
        const auto meta = logos::sdk::cbor::encode(played::Value::map({
            played::field("entry", played::Value::text("Main.qml")), played::field("title", played::Value::text("An app")),
            played::field("format", played::Value::uint(1u)), played::field("stub_format", played::Value::uint(1u))}));
        put("Main.qml", "import QtQuick\nItem {}\n");
        put("view.cbor", QByteArray(reinterpret_cast<const char*>(meta.data()), qsizetype(meta.size())));
        QStringList named;
        for (const std::string& m : modules) named << QStringLiteral(R"({"module":"%1"})").arg(QString::fromStdString(m));
        const QString needed = needs.isEmpty() ? QString() : QStringLiteral(R"({"identity":{"package":"%1","version":"1.0.0"}})").arg(needs);
        return QStringLiteral(R"({"identity":{"package":"%1","version":"1.0.0"},"modules":[%2],"artifacts":[{"local_path":"%3/view.cbor"}],)"
                              R"("resolved_dependencies":[%4]})").arg(package, named.join(QLatin1Char(',')), folder, needed);
    }
    bool isOpen(const QString& app) const { return m_manager->isUiAppLoaded(app); }
    void open(const QString& app) {
        m_manager->loadUiModule(app);
        QTRY_VERIFY_WITH_TIMEOUT(isOpen(app), 20000);
    }
    void close(const QString& app) {
        m_manager->unloadUiModule(app);
        QTRY_VERIFY(!isOpen(app));
    }
    // What was asked for since the last time, in its order.
    Did did() {
        Did now = m_logosd->did();
        const Did since(now.begin() + std::ptrdiff_t(m_had), now.end());
        m_had = now.size();
        return since;
    }
    std::size_t m_had = 0;
    Did quitEnds() {
        QSet<QString> running;
        for (const std::string& module : kAll)
            if (m_logosd->runs(module)) running.insert(QString::fromStdString(module));
        Did modules;
        for (const QString& m : m_manager->endedByAQuit(running)) modules.push_back(m.toStdString());
        std::sort(modules.begin(), modules.end());
        return modules;
    }

private slots:
    void initTestCase() {
        qRegisterMetaType<QWidget*>("QWidget*");
        PluginLoader::setFormASurfaceFactory([](QObject* parent) -> logos::views::IViewSurfaceHost* { return new Surface(parent); });
    }
    void init() {
        m_had = 0;
        m_dir = std::make_unique<QTemporaryDir>(QDir::tempPath() + QStringLiteral("/ca-XXXXXX"));
        qputenv("LOGOS_USER_DIR", m_dir->path().toUtf8());
        played::makeSession(m_dir->path(), /*packageManager=*/false);
        m_logosd = std::make_unique<played::Logosd>(m_dir->path() + QStringLiteral("/run/logosctl.sock"));
        m_logosd->setModules({});
        m_logosd->listsWhatRuns();
        int n = 0;
        for (const std::string& module : kAll)
            m_logosd->addInstance("m-0123-" + std::to_string(++n), module);
        Surface::s_runs = [this](const std::string& view) { m_logosd->starts(view); };
        m_lcnCall = std::make_unique<played::LcnCall>(m_dir->path() + QStringLiteral("/run/lcn_call.sock"));
        m_lcnCall->setInstalled(QStringLiteral("[%1,%2,%3,%4]").arg(record(kNotes, {kView, kIndex, kBackend}),
                                                                    record(kBoard, {kBoardView, kBoardBackend}, kNotes),
                                                                    record(kClock, {kClockView, kClockBackend}),
                                                                    record(kHall, {kHallView, kHallBackend}, kBoard)).toUtf8(), QByteArray());
        m_lcnCall->works = true;
        logos::lcn::NodeConnectionConfig c;
        c.mode = logos::lcn::NodeConnectionMode::ExternalLocal;
        c.sessionDir = m_dir->path();
        m_core = std::make_unique<logos::lcn::LcnCoreRuntime>(std::move(c));
        m_core->start();
        QVERIFY(m_core->hasAnswered());
        m_modules = std::make_unique<CoreModuleManager>(m_core.get());
        m_manager = std::make_unique<UIPluginManager>(m_modules.get());
        m_apps = std::make_unique<AppsModel>();
        m_packages = std::make_unique<PackageCoordinator>(m_modules.get(), m_manager.get(), m_apps.get());
        m_manager->setPackageCoordinator(m_packages.get());
        QSignalSpy fetched(m_manager.get(), &UIPluginManager::uiPluginMetadataChanged);
        m_packages->refresh();
        QTRY_VERIFY_WITH_TIMEOUT(m_packages->dependencyDataReady() && !fetched.isEmpty(), 20000);
        // Somebody runs the other package's module, and a part of the notes' own that no view starts.
        m_logosd->starts(kStore);
        m_logosd->starts(kIndex);
        open(kNotes);
        QCOMPARE(did(), Did{"start_module " + kBackend});
    }
    void cleanup() {
        m_logosd->letAnswer();
        m_manager->setPackageCoordinator(nullptr);
        m_packages.reset();
        m_manager.reset();
        QVERIFY(logos::lcn::workers::waitAll(60000));
        m_modules.reset();
        m_core.reset();
        m_lcnCall.reset();
        m_logosd.reset();
    }

    void itsOwnModulesEndAfterItsView() {
        close(kNotes);
        QTest::qWait(700);
        QCOMPARE(did(), Did{});   // its view has not ended yet
        m_logosd->ends(kView);
        QTRY_COMPARE(m_logosd->did().size() - m_had, 2u);
        QTest::qWait(300);
        QCOMPARE(did(), (Did{"stop_module " + kBackend, "stop_module " + kIndex}));
        open(kNotes);
        QCOMPARE(did(), Did{"start_module " + kBackend});
    }

    // logosd takes long for the stop: the window goes on, another app opens, and the one that is opened again comes with its backend.
    void openedWhileItsModulesEnd() {
        m_logosd->holdEach("stop_module");
        close(kNotes);
        m_logosd->ends(kView);
        QTRY_COMPARE(m_logosd->asked("stop_module"), 1);
        QElapsedTimer since;
        since.start();
        qint64 longest = 0;
        QTimer beat;
        connect(&beat, &QTimer::timeout, this, [&] { longest = std::max(longest, since.restart()); });
        beat.start(10);
        m_manager->loadUiModule(kNotes);
        QTest::qWait(1500);
        QVERIFY2(longest < 700, qPrintable(QString::number(longest)));
        open(kClock);
        QCOMPARE(did(), Did{"start_module " + kClockBackend});
        QVERIFY(!isOpen(kNotes));
        m_logosd->stopsTake(1500);   // from its answer on
        m_logosd->letAnswer();
        QTRY_VERIFY_WITH_TIMEOUT(isOpen(kNotes), 20000);
        QCOMPARE(did(), (Did{"stop_module " + kBackend, "stop_module " + kIndex, "start_module " + kBackend}));
        QVERIFY(m_logosd->runs(kBackend));
    }

    // Opened again before anything of it was stopped: it goes on as it ran.
    void openedBeforeItsModulesEnd() {
        close(kNotes);
        open(kNotes);
        m_logosd->ends(kView);
        QTest::qWait(700);
        QCOMPARE(did(), Did{});
    }

    void anAppThatAnotherOneNeeds_data() {
        QTest::addColumn<bool>("opensAgain");
        QTest::newRow("until the other one is closed") << false;
        QTest::newRow("and is open again by then") << true;
    }
    void anAppThatAnotherOneNeeds() {
        QFETCH(bool, opensAgain);
        open(kBoard);
        QCOMPARE(did(), Did{"start_module " + kBoardBackend});
        QTest::ignoreMessage(QtInfoMsg, "logos-notes-ui was closed; notes_ui_backend notes_index goes on, since logos-board-ui needs it");
        close(kNotes);
        m_logosd->ends(kView);
        QTest::qWait(700);
        QCOMPARE(did(), Did{});
        if (opensAgain) open(kNotes);
        close(kBoard);
        m_logosd->ends(kBoardView);
        QTRY_VERIFY(!m_logosd->runs(kBoardBackend));
        if (!opensAgain) QTRY_VERIFY(!m_logosd->runs(kIndex));
        QTest::qWait(700);
        QCOMPARE(did(), opensAgain ? Did{"stop_module " + kBoardBackend}
                                   : (Did{"stop_module " + kBoardBackend, "stop_module " + kBackend, "stop_module " + kIndex}));
    }

    // Nobody sees the other package's app, and its backend runs: somebody has started it by command.
    void whatRunsWithoutATabNeedsItToo() {
        m_logosd->starts(kBoardBackend);
        QTest::ignoreMessage(QtInfoMsg, "logos-notes-ui was closed; notes_ui_backend notes_index goes on, since logos-board-ui needs it");
        close(kNotes);
        m_logosd->ends(kView);
        QTest::qWait(700);
        QCOMPARE(did(), Did{});
    }

    // Started by command after the tab was closed: that run is somebody else's [G1501].
    void aStartAfterItIsLeftAlone() {
        close(kNotes);
        QTRY_VERIFY(m_logosd->asked("get_readiness") >= 2);   // it has looked what ran
        m_logosd->ends(kBackend);
        m_logosd->starts(kBackend);
        m_logosd->ends(kView);
        QTRY_VERIFY(!m_logosd->runs(kIndex));
        QTest::qWait(300);
        QCOMPARE(did(), Did{"stop_module " + kIndex});
        QVERIFY(m_logosd->runs(kBackend));
    }

    void aStopThatFailsIsInTheLog() {
        m_logosd->noAnswerTo("stop_module", /*isDone=*/false, 2);
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression(QStringLiteral(
            "^LcnCoreRuntime: m-0123-2 runs on after logos-notes-ui was closed and is not stopped: its stop failed: ")));
        close(kNotes);
        m_logosd->ends(kView);
        QTRY_VERIFY_WITH_TIMEOUT(!m_logosd->runs(kIndex), 20000);   // the next one is stopped all the same
        QVERIFY(m_logosd->runs(kBackend));
        open(kNotes);
    }

    void anAppThatIsNotShown() {
        m_logosd->starts(kBoardBackend);
        (void)did();
        Surface::s_fails = true;
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_manager->loadUiModule(kBoard);
        QTRY_COMPARE_WITH_TIMEOUT(notice.count(), 1, 20000);
        QTRY_VERIFY(!m_logosd->runs(kBoardBackend));
        QCOMPARE(did(), Did{"stop_module " + kBoardBackend});
    }

    // After a crash, or a stop by command, the open apps come back to the next window.
    void theEndOfTheWindowStopsNothing() {
        open(kBoard);
        (void)did();
        close(kBoard);   // its view does not end, and right after this the window does
        QTest::qWait(300);
        m_manager->shutdown();
        QVERIFY(logos::lcn::workers::waitAll(1000));   // the window's end waits for 1.5 s
        QTest::qWait(300);
        QCOMPARE(did(), Did{});
    }

    void anAppThatCameByItself_data() {
        QTest::addColumn<Did>("ran");     // when its view came
        QTest::addColumn<Did>("ended");   // since then, by somebody else
        QTest::addColumn<Did>("starts");
        const Did start{"start_module " + kBoardBackend};
        QTest::newRow("it runs") << Did{kBoardView, kBoardBackend} << Did{} << Did{};
        QTest::newRow("somebody has started its view alone") << Did{kBoardView} << Did{} << start;
        QTest::newRow("its backend was stopped") << Did{kBoardView, kBoardBackend} << Did{kBoardBackend} << Did{};
        QTest::newRow("it was stopped") << Did{kBoardView, kBoardBackend} << Did{kBoardBackend, kBoardView} << Did{};
        QTest::newRow("its view was started alone, and stopped") << Did{kBoardView} << Did{kBoardView} << Did{};
    }
    void anAppThatCameByItself() {
        QFETCH(const Did, ran);
        QFETCH(const Did, ended);
        QFETCH(const Did, starts);
        CameByItself came{kBoardViewInstance, {}};
        for (const std::string& module : ran) {
            m_logosd->starts(module);
            came.ran << QString::fromStdString(module);
        }
        for (const std::string& module : ended) m_logosd->ends(module);
        m_manager->openWhatCame(kBoard, came);
        QTRY_VERIFY_WITH_TIMEOUT(isOpen(kBoard), 20000);
        QCOMPARE(did(), starts);
    }

    // The person hears nothing of it, unless they have asked for the app meanwhile: then it opens.
    void anAppThatCameAndIsGone_data() {
        QTest::addColumn<bool>("asks");
        QTest::newRow("") << false;
        QTest::newRow("the person has clicked on it") << true;
    }
    void anAppThatCameAndIsGone() {
        QFETCH(const bool, asks);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_manager->openWhatCame(kBoard, {kBoardViewInstance, {QString::fromStdString(kBoardView), QString::fromStdString(kBoardBackend)}});
        if (asks) m_manager->loadUiModule(kBoard);
        m_manager->whatCameIsGone(kBoard);
        if (asks) QTRY_VERIFY_WITH_TIMEOUT(isOpen(kBoard), 20000);
        else QTest::qWait(700);
        QCOMPARE(isOpen(kBoard), asks);
        QVERIFY(m_manager->loadingModules().isEmpty());
        QCOMPARE(did(), Did{});
        QCOMPARE(notice.count(), 0);
    }

    // What the tabs would have ended, all of them together: that another app which ends too needs it holds nothing back.
    void aQuit() {
        QCOMPARE(quitEnds(), (Did{kIndex, kBackend}));
        open(kBoard);
        close(kNotes);   // a moment before, and it waits for the board
        QCOMPARE(quitEnds(), (Did{kBoardBackend, kIndex, kBackend}));
        m_logosd->starts(kHallBackend);   // by command: it goes on, with the board that it needs, and the notes that the board needs
        open(kClock);
        QCOMPARE(quitEnds(), Did{kClockBackend});
    }

    void aQuitWhileAnAppOpens() {
        m_logosd->holdEach("start_module");
        m_manager->loadUiModule(kClock);
        QTRY_COMPARE(m_logosd->asked("start_module"), 2);   // the notes' backend was the first
        QCOMPARE(quitEnds(), (Did{kClockBackend, kIndex, kBackend}));
        QVERIFY(m_manager->loadingModules().isEmpty());
        m_logosd->letAnswer();
        QTest::qWait(700);
        QVERIFY(!m_logosd->runs(kClockView));
    }

    // After the second crash in a short time the window shows no app again: each is closed, as by the person.
    void anAppThatIsLeftOut_data() {
        QTest::addColumn<bool>("isOpen");
        QTest::newRow("") << false;
        QTest::newRow("the person has opened it again") << true;
    }
    void anAppThatIsLeftOut() {
        QFETCH(const bool, isOpen);
        if (!isOpen) {
            m_manager->teardownUiPluginWidget(kNotes);   // no window has it
            QTest::qWait(300);
            QCOMPARE(did(), Did{});
        }
        m_logosd->ends(kView);
        m_manager->leftOut(QString::fromStdString(kView));
        if (!isOpen) QTRY_VERIFY(!m_logosd->runs(kIndex));
        QTest::qWait(700);
        QCOMPARE(did(), isOpen ? Did{} : (Did{"stop_module " + kBackend, "stop_module " + kIndex}));
    }
};

QTEST_MAIN(ClosedAppTest)
#include "closed_app_test.moc"

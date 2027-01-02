// Whose an app's open view is (PluginLoader -> UIPluginManager, as the shell module builds them).
//
// PluginLoader makes the view's surface and gives it away with surfaceLoaded. From then on
// UIPluginManager holds it, by a plain pointer, until the app is closed, uninstalled or the shell ends.
// It also keeps which app is in the workspace's front tab, as the workspace says it.
// A view can fail after that (a view host that breaks its protocol, a timer that comes too late), and
// the loader deleted the surface then: the next close, uninstall or shutdown used freed memory.
#include "PluginLoader.h"
#include "UIPluginManager.h"
#include "utils/Frontmost.h"
#include "views/IViewSurfaceHost.h"

#include <QDir>
#include <QFile>
#include <QIcon>
#include <QPixmap>
#include <QPointer>
#include <QRegularExpression>
#include <QSignalSpy>
#include <QTemporaryDir>
#include <QTest>
#include <QWidget>

#ifndef Q_OS_WIN
#include <sys/stat.h>
#endif

#include <memory>
#include <optional>

namespace {

// What happened to one surface; outlives it.
struct Record {
    int unloads = 0;
    int stops = 0;
    bool destroyed = false;
    bool destroyedOpen = false;  // destroyed by someone who had not unloaded it first
    bool deletedLate = false;    // deleteLater() waits, as it does while a nested event loop runs
};

class FakeSurface final : public logos::views::IViewSurfaceHost {
public:
    FakeSurface(std::shared_ptr<Record> record, QObject* parent)
        : IViewSurfaceHost(parent), m_record(std::move(record)), m_container(new QWidget) {}
    ~FakeSurface() override {
        m_record->destroyed = true;
        m_record->destroyedOpen = m_loaded;
        delete m_container;
    }

    QWidget* widget() const override { return m_container; }
    QQuickWidget* quickWidget() const override { return nullptr; }
    LogosQmlBridge* bridge() const override { return nullptr; }
    std::shared_ptr<logos::qt::IAppRouteSession> routeSession() const override { return {}; }
    QString appName() const override { return m_app; }
    QString backendModule() const override { return {}; }
    bool isLoaded() const override { return m_loaded; }

    void load(const logos::views::ViewSurfaceSpec& spec) override { m_app = spec.appName; }
    bool reload() override { return false; }
    void unload() override {
        ++m_record->unloads;
        m_loaded = false;
        delete m_container;
    }
    void stopView() override { ++m_record->stops; }
    void stopEndedView() override { ++m_record->stops; }

    void becomeReady() {
        m_loaded = true;
        emit surfaceReady(m_app, m_container);
    }
    void fail(const QString& why) { emit surfaceFailed(m_app, why); }
    void crash() { emit surfaceCrashed(m_app, 0); }

    bool event(QEvent* e) override {
        return (e->type() == QEvent::DeferredDelete && m_record->deletedLate) || IViewSurfaceHost::event(e);
    }

private:
    std::shared_ptr<Record> m_record;
    QPointer<QWidget> m_container;
    QString m_app;
    bool m_loaded = false;
};

const QString kApp = QStringLiteral("owned_app");

}  // namespace

class SurfaceOwnershipTest : public QObject {
    Q_OBJECT

    QTemporaryDir m_dir;
    std::unique_ptr<UIPluginManager> m_manager;
    std::shared_ptr<Record> m_record;  // of the surface made last
    QPointer<FakeSurface> m_surface;

    void startLoading() {
        m_surface = nullptr;
        m_manager->loadUiModule(kApp);
        QTRY_VERIFY(m_surface);
    }

    static void letTheLoopRun() {
        QTest::qWait(20);
        QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        QTest::qWait(20);
    }

private slots:
    void initTestCase() {
        QVERIFY(m_dir.isValid());
        qRegisterMetaType<QWidget*>("QWidget*");  // for the spies
        qputenv("LOGOS_USER_DIR", m_dir.path().toUtf8());
        PluginLoader::setFormASurfaceFactory([this](QObject* parent) -> logos::views::IViewSurfaceHost* {
            m_record = std::make_shared<Record>();
            m_surface = new FakeSurface(m_record, parent);
            return m_surface;
        });
    }

    void init() {
        m_manager = std::make_unique<UIPluginManager>(nullptr);
        const QVariantList installed{QVariantMap{
            {QStringLiteral("name"), kApp},
            {QStringLiteral("view"), QStringLiteral("Main.qml")},
            {QStringLiteral("installDir"), m_dir.filePath(kApp)},
            {QStringLiteral("installType"), QStringLiteral("user")}}};
        QVERIFY(QMetaObject::invokeMethod(m_manager.get(), "onUiPluginsFetched", Q_ARG(QVariantList, installed)));
        startLoading();
    }

    void cleanup() { m_manager.reset(); }

    void aViewThatNeverOpenedIsTheLoaders() {
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_surface->fail(QStringLiteral("no answer"));
        letTheLoopRun();
        QVERIFY(m_record->destroyed);
        QCOMPARE(notice.count(), 1);
        QCOMPARE(notice.first().at(1).toString(), QStringLiteral("no answer"));
        QVERIFY(!m_manager->surfaceFor(kApp));
        QVERIFY(m_manager->loadingModules().isEmpty());
    }

    void anAppThatIsUninstalledWhileItOpens_data() {
        QTest::addColumn<bool>("early");
        QTest::newRow("right after the click") << true;
        QTest::newRow("while its view is waited for") << false;
    }

    // The shell tries a view's start again for 12 s [G1515] and waits 30 s for its picture. None of it may meet the uninstall's stop.
    void anAppThatIsUninstalledWhileItOpens() {
        QFETCH(bool, early);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        if (early) {
            m_surface->fail(QStringLiteral("no answer"));
            letTheLoopRun();
            notice.clear();
            m_surface = nullptr;
            m_manager->loadUiModule(kApp);
            m_manager->teardownUiPluginWidget(kApp);
            QTest::qWait(300);   // the spinner's time is over by then
            QVERIFY2(!m_surface, "the uninstalled app was opened");
        } else {
            const auto record = m_record;
            const QPointer<FakeSurface> old = m_surface;
            record->deletedLate = true;
            m_manager->teardownUiPluginWidget(kApp);
            QCOMPARE(record->unloads, 1);   // its tries end with it, and its view is stopped
            letTheLoopRun();
            QVERIFY(old);
            old->becomeReady();   // too late
            old->fail(QStringLiteral("too late"));
            letTheLoopRun();
        }
        QVERIFY(m_manager->loadingModules().isEmpty());
        QVERIFY(!m_manager->surfaceFor(kApp));
        QCOMPARE(notice.count(), 0);

        startLoading();   // installed again
        m_surface->becomeReady();
        QCOMPARE(m_manager->surfaceFor(kApp), m_surface.data());
        QCOMPARE(m_record->unloads, 0);
    }

    void anOpenViewThatFailsEndsOnce_data() {
        QTest::addColumn<QString>("next");
        QTest::addColumn<bool>("atOnce");
        for (const char* next : {"unloaded", "uninstalled", "shut down"}) {
            QTest::addRow("%s at once", next) << QString::fromLatin1(next) << true;
            QTest::addRow("%s later", next) << QString::fromLatin1(next) << false;
        }
        QTest::addRow("nothing more") << QString() << false;
    }

    void anOpenViewThatFailsEndsOnce() {
        QFETCH(QString, next);
        QFETCH(bool, atOnce);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        QSignalSpy removed(m_manager.get(), &UIPluginManager::pluginWindowRemoveRequested);
        m_surface->becomeReady();
        QCOMPARE(m_manager->surfaceFor(kApp), m_surface.data());

        m_surface->fail(QStringLiteral("the view host broke off"));
        QVERIFY2(!m_record->destroyed && m_record->unloads == 0, "taken down inside its own signal");
        if (!atOnce) letTheLoopRun();
        const bool destroyedOpen = m_record->destroyedOpen;
        if (next == QLatin1String("unloaded")) m_manager->unloadUiModule(kApp);
        if (next == QLatin1String("uninstalled")) m_manager->teardownUiPluginWidget(kApp);
        if (next == QLatin1String("shut down")) m_manager->shutdown();
        letTheLoopRun();

        QVERIFY2(!destroyedOpen, "deleted while the manager still held it");
        QCOMPARE(m_record->unloads, 1);
        QVERIFY(m_record->destroyed);
        QCOMPARE(removed.count(), 1);
        QVERIFY(!m_manager->surfaceFor(kApp));
        // The person is told why, unless the app was already being taken away.
        const bool gone = atOnce && next != QLatin1String("unloaded");
        QCOMPARE(notice.count(), gone ? 0 : 1);
        if (!gone)
            QCOMPARE(notice.first().at(1).toString(),
                     QStringLiteral("owned_app's view failed: the view host broke off. It was closed; open it again."));
    }

    // The workspace makes the tab from the view's widget, so the app's picture is on it by then. Only a small PNG or JPEG file in the app's own
    // folder counts, and the sidebar and the sheets show the same one.
    void anAppsPictureIsOnItsViewAtOnce_data() {
        QTest::addColumn<QString>("icon");
        QTest::addColumn<bool>("counts");
        QTest::newRow("its own") << QStringLiteral("icons/app.png") << true;
        QTest::newRow("as the older packages write it") << QStringLiteral(":/icons/app.png") << true;
        QTest::newRow("none") << QString() << false;
        QTest::newRow("not there") << QStringLiteral("icons/other.png") << false;
        QTest::newRow("its folder") << QStringLiteral("icons") << false;
        QTest::newRow("no picture") << QStringLiteral("icons/app.txt") << false;
        QTest::newRow("a photo") << QStringLiteral("icons/app.jpg") << true;
        QTest::newRow("a drawing, which can name other files") << QStringLiteral("icons/app.svg") << false;
        QTest::newRow("a drawing under another name") << QStringLiteral("icons/drawing.png") << false;
        QTest::newRow("as large as can be") << QStringLiteral("icons/largest.png") << true;
        QTest::newRow("too wide") << QStringLiteral("icons/wide.png") << false;
        QTest::newRow("too high") << QStringLiteral("icons/high.png") << false;
        QTest::newRow("too many bytes") << QStringLiteral("icons/heavy.png") << false;
        QTest::newRow("one of Basecamp's own") << QStringLiteral(":/icons/logos.png") << false;
        QTest::newRow("beside its folder") << QStringLiteral("../owned_app-other/app.png") << false;
        QTest::newRow("a full path") << m_dir.filePath(QStringLiteral("owned_app-other/app.png")) << false;
#ifndef Q_OS_WIN
        QTest::newRow("a link out of its folder") << QStringLiteral("icons/link.png") << false;
        QTest::newRow("no file") << QStringLiteral("/dev/zero") << false;
        QTest::newRow("a pipe in which nothing comes") << QStringLiteral("icons/pipe.png") << false;
#endif
    }
    void anAppsPictureIsOnItsViewAtOnce() {
        QFETCH(QString, icon);
        QFETCH(bool, counts);
        QTest::failOnWarning(QRegularExpression(QStringLiteral("No file name")));   // an app without a picture is nothing to warn of
        QPixmap red(16, 16);
        red.fill(Qt::red);
        for (const char* folder : {"owned_app/icons", "owned_app-other"}) {
            QVERIFY(QDir(m_dir.path()).mkpath(QString::fromLatin1(folder)));
            QVERIFY(red.save(m_dir.filePath(QString::fromLatin1(folder) + QStringLiteral("/app.png"))));
        }
        const auto own = [this](const char* name) { return m_dir.filePath(QStringLiteral("owned_app/icons/") + QLatin1String(name)); };
        QVERIFY(red.save(own("app.jpg"), nullptr, 100));
        QVERIFY(red.scaled(1024, 1024).save(own("largest.png")));
        QVERIFY(red.scaled(1025, 16).save(own("wide.png")));
        QVERIFY(red.scaled(16, 1025).save(own("high.png")));
        const auto write = [&own](const char* name, const QByteArray& bytes) {
            QFile file(own(name));
            return file.open(QIODevice::WriteOnly) && file.write(bytes) == bytes.size();
        };
        const QByteArray drawing("<svg xmlns='http://www.w3.org/2000/svg' width='16' height='16'><path fill='red' d='M0 0h16v16H0z'/></svg>");
        QVERIFY(write("app.txt", "x") && write("app.svg", drawing) && write("drawing.png", drawing));
        QFile picture(own("app.png"));
        QVERIFY(picture.open(QIODevice::ReadOnly));
        QVERIFY(write("heavy.png", picture.readAll() + QByteArray(2 * 1024 * 1024, '\0')));   // a whole picture at its start
        QFile::link(m_dir.filePath(QStringLiteral("owned_app-other/app.png")), m_dir.filePath(QStringLiteral("owned_app/icons/link.png")));
#ifndef Q_OS_WIN
        ::mkfifo(QFile::encodeName(own("pipe.png")).constData(), 0600);
#endif

        const auto read = [this](const QString& named) {
            const QVariantList installed{QVariantMap{
                {QStringLiteral("name"), kApp},
                {QStringLiteral("view"), QStringLiteral("Main.qml")},
                {QStringLiteral("icon"), named},
                {QStringLiteral("installDir"), m_dir.filePath(kApp)}}};
            return QMetaObject::invokeMethod(m_manager.get(), "onUiPluginsFetched", Q_ARG(QVariantList, installed));
        };
        QVERIFY(read(icon));
        std::optional<bool> atOnce;
        connect(m_manager.get(), &UIPluginManager::pluginWindowRequested, this,
                [&](QWidget* view) { atOnce = view->testAttribute(Qt::WA_SetWindowIcon); });
        m_surface->becomeReady();
        QCOMPARE(atOnce, std::optional(counts));
        if (counts) {
            const QColor seen = m_surface->widget()->windowIcon().pixmap(16, 16).toImage().pixelColor(8, 8);
            QVERIFY2(seen.red() > 250 && seen.green() < 5 && seen.blue() < 5, qUtf8Printable(seen.name()));
        }
        const QString shown = m_manager->pluginIconUrl(kApp);
        QVERIFY2(counts ? shown.startsWith(QStringLiteral("file:")) : shown.isEmpty(), qUtf8Printable(shown));
        QVERIFY(read(QString()));   // the app has none any more
        QVERIFY(!m_surface->widget()->testAttribute(Qt::WA_SetWindowIcon));
    }

    void theWindowHearsWhichAppCameByItself_data() {
        QTest::addColumn<QString>("asks");   // the person, for the same app
        QTest::newRow("nobody asks") << QString();
        QTest::newRow("a click before its view is there") << QStringLiteral("click");
        QTest::newRow("another of its windows") << QStringLiteral("load");
    }

    // The window decides then whether it may come in front [G1517].
    void theWindowHearsWhichAppCameByItself() {
        QFETCH(QString, asks);
        m_surface->fail(QStringLiteral("no answer"));
        letTheLoopRun();
        QSignalSpy shown(m_manager.get(), &UIPluginManager::pluginWindowRequested);
        m_surface = nullptr;
        m_manager->openWhatCame(kApp, {});
        QTRY_VERIFY(m_surface);
        if (asks == QLatin1String("click")) m_manager->onAppLauncherClicked(kApp);
        if (asks == QLatin1String("load")) m_manager->loadUiModule(kApp);
        m_surface->becomeReady();
        QCOMPARE(shown.count(), 1);
        QCOMPARE(shown.first().at(1).toString(), kApp);
        QCOMPARE(shown.first().at(2).toBool(), asks.isEmpty());

        // Closed, and opened by the person: that is over.
        m_manager->unloadUiModule(kApp);
        letTheLoopRun();
        shown.clear();
        startLoading();
        m_surface->becomeReady();
        QCOMPARE(shown.count(), 1);
        QVERIFY(!shown.first().at(2).toBool());
    }

    // Stopped by command, or ended by itself: the person gets the stopped panel in its place.
    void aViewThatIsGoneLeavesTheStoppedPanel() {
        QSignalSpy stopped(m_manager.get(), &UIPluginManager::appBackendStopped);
        QSignalSpy removed(m_manager.get(), &UIPluginManager::pluginWindowRemoveRequested);
        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        m_surface->becomeReady();
        QWidget* tab = m_surface->widget();
        m_surface->crash();
        letTheLoopRun();
        QCOMPARE(stopped.count(), 1);
        QCOMPARE(stopped.first().at(1).value<QWidget*>(), tab);
        QCOMPARE(m_manager->stoppedApps(), QStringList{kApp});
        QCOMPARE(m_record->stops, 1);
        QCOMPARE(m_manager->surfaceFor(kApp), m_surface.data());  // the panel stands in its tab
        QCOMPARE(removed.count() + notice.count(), 0);

        const auto old = m_record;
        const QPointer<FakeSurface> before = m_surface;
        m_manager->restartUiModule(kApp);  // the panel's button
        QTRY_VERIFY(m_surface && m_surface != before);
        m_surface->becomeReady();
        QCOMPARE(old->unloads, 1);
        QVERIFY(m_manager->stoppedApps().isEmpty());
        QCOMPARE(m_manager->surfaceFor(kApp), m_surface.data());
    }

    // By command, not by the panel's button: the same surface shows its view again.
    void aViewThatIsStartedAgainIsNoStoppedApp() {
        m_surface->becomeReady();
        QWidget* tab = m_surface->widget();
        m_surface->crash();
        letTheLoopRun();
        QCOMPARE(m_manager->stoppedApps(), QStringList{kApp});
        QSignalSpy changed(m_manager.get(), &UIPluginManager::stoppedAppsChanged);
        QSignalSpy shown(m_manager.get(), &UIPluginManager::pluginWindowRequested);
        m_surface->becomeReady();
        QVERIFY(m_manager->stoppedApps().isEmpty());
        QCOMPARE(changed.count(), 1);
        QCOMPARE(shown.count(), 1);   // the window takes the panel away then
        QCOMPARE(shown.first().at(0).value<QWidget*>(), tab);
    }

    // The same before Basecamp has come to stop the view that ended: the new run is somebody's, and the stop would end it [G1501].
    void aViewThatIsStartedAgainAtOnceIsNotStopped() {
        m_surface->becomeReady();
        m_surface->crash();
        m_surface->becomeReady();
        letTheLoopRun();
        QCOMPARE(m_record->stops, 0);
        QVERIFY(m_manager->stoppedApps().isEmpty());
        QCOMPARE(m_manager->surfaceFor(kApp), m_surface.data());
    }

    void anOldViewTakesNothingFromTheOneAfterIt_data() {
        QTest::addColumn<bool>("uninstalled");
        QTest::addColumn<bool>("crashes");
        for (const bool uninstalled : {false, true})
            for (const bool crashes : {false, true})
                QTest::addRow("%s, then it %s", uninstalled ? "uninstalled" : "closed", crashes ? "ends" : "fails")
                    << uninstalled << crashes;
    }

    // The old view still says something once a new one of the same name is held.
    void anOldViewTakesNothingFromTheOneAfterIt() {
        QFETCH(bool, uninstalled);
        QFETCH(bool, crashes);
        m_surface->becomeReady();
        const auto oldRecord = m_record;
        const QPointer<FakeSurface> old = m_surface;
        oldRecord->deletedLate = true;
        if (uninstalled) m_manager->teardownUiPluginWidget(kApp);
        else m_manager->unloadUiModule(kApp);   // in the event loop
        letTheLoopRun();
        QCOMPARE(oldRecord->unloads, 1);
        startLoading();
        QVERIFY(m_surface != old);
        m_surface->becomeReady();

        QSignalSpy notice(m_manager.get(), &UIPluginManager::pluginLoadFailedNotice);
        QSignalSpy stopped(m_manager.get(), &UIPluginManager::appBackendStopped);
        QVERIFY(old);
        if (crashes) old->crash();
        else old->fail(QStringLiteral("too late"));
        letTheLoopRun();
        QCOMPARE(m_manager->surfaceFor(kApp), m_surface.data());
        QCOMPARE(m_record->unloads + m_record->stops, 0);
        QCOMPARE(notice.count() + stopped.count(), 0);
        QVERIFY(m_manager->stoppedApps().isEmpty());
    }

    // Who may ask for a file or a secret goes by the workspace's front tab. A click on an app names it before it has a tab, and it
    // may never get one: the app in the front tab was then refused, with nothing to be seen in its place.
    void anAppWithoutATabIsNotTheWorkspaces() {
        m_surface->becomeReady();
        m_manager->setWorkspaceApp(kApp);   // the workspace has it in its front tab
        QSignalSpy changed(m_manager.get(), &UIPluginManager::workspaceAppChanged);
        const auto inFront = [this] { return logos::appInFront(ShellSection::Workspace, m_manager->workspaceApp()); };

        m_surface = nullptr;
        m_manager->onAppLauncherClicked(QStringLiteral("absent_app"));
        QCOMPARE(m_manager->currentVisibleApp(), QStringLiteral("absent_app"));
        QCOMPARE(inFront(), kApp);
        QTRY_VERIFY(m_surface);
        m_surface->fail(QStringLiteral("no such app"));
        letTheLoopRun();
        QCOMPARE(inFront(), kApp);
        QCOMPARE(changed.count(), 0);
    }

    // A manager has a page of its own. An intent that opens it names it too, and a click on Workspace then changes the section only.
    void aManagerIsNotTheWorkspaces() {
        m_surface->becomeReady();
        m_manager->setWorkspaceApp(kApp);
        const QString managerApp = logos::defaultapps::apps().first();
        const QVariantList installed{QVariantMap{
            {QStringLiteral("name"), managerApp},
            {QStringLiteral("view"), QStringLiteral("Main.qml")},
            {QStringLiteral("installDir"), m_dir.filePath(managerApp)},
            {QStringLiteral("installType"), QStringLiteral("embedded")}}};
        QVERIFY(QMetaObject::invokeMethod(m_manager.get(), "onUiPluginsFetched", Q_ARG(QVariantList, installed)));
        m_surface = nullptr;
        m_manager->loadUiModule(managerApp);
        QTRY_VERIFY(m_surface);
        m_surface->becomeReady();
        m_manager->activateApp(managerApp);
        QCOMPARE(m_manager->currentVisibleApp(), managerApp);
        QCOMPARE(logos::appInFront(ShellSection::Workspace, m_manager->workspaceApp()), kApp);
        QCOMPARE(logos::appInFront(logos::defaultapps::sectionOf(managerApp), m_manager->workspaceApp()), managerApp);
    }

    void anAppOpensAgainAfterItsViewFailed() {
        m_surface->becomeReady();
        m_surface->fail(QStringLiteral("the view host broke off"));
        letTheLoopRun();
        startLoading();
        m_surface->becomeReady();
        QCOMPARE(m_manager->surfaceFor(kApp), m_surface.data());
        QCOMPARE(m_record->unloads, 0);
    }
};

QTEST_MAIN(SurfaceOwnershipTest)
#include "surface_ownership_test.moc"

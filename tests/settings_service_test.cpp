// srcdeps: SettingsService.cpp ModuleInstanceModel.cpp
//
// Settings' part of Basecamp's API: what it hands on to Basecamp, what it
// refuses, the two lists it keeps, and when it says it is loading.

#include "SettingsService.h"

#include <QCoreApplication>
#include <QSignalSpy>
#include <QTest>

namespace {

class FakeHost final : public SettingsHost {
public:
    ~FakeHost() override { if (gone) *gone = true; }

    QVariantList appRows;
    QVariantList moduleRows;
    QStringList backends;
    QString source = QStringLiteral("any");
    QStringList calls;
    bool opens = true;
    bool* gone = nullptr;

    QVariantList apps() const override { return appRows; }
    QVariantList coreModules() const override { return moduleRows; }
    bool isAppBackend(const QString& name) const override { return backends.contains(name); }
    void loadApp(const QString& name) override { calls << "loadApp " + name; }
    void unloadApp(const QString& name) override { calls << "unloadApp " + name; }
    void loadModule(const QString& name) override { calls << "loadModule " + name; }
    void unloadModule(const QString& name) override { calls << "unloadModule " + name; }
    void refreshApps() override { calls << QStringLiteral("refreshApps"); }
    void refreshModules() override { calls << QStringLiteral("refreshModules"); }
    QString downloadSource() const override { return source; }
    void refreshDownloadSource() override { calls << QStringLiteral("refreshDownloadSource"); }
    void setDownloadSource(const QString& s) override { calls << "setDownloadSource " + s; }
    bool openUserDirectory() override { calls << QStringLiteral("openUserDirectory"); return opens; }
};

QVariantMap row(const char* name)
{
    return {{QStringLiteral("name"), QString::fromLatin1(name)}, {QStringLiteral("isLoaded"), true}};
}

SettingsService::Facts facts()
{
    SettingsService::Facts f;
    f.buildVersion = QStringLiteral("0.5.0");
    f.portableBuild = true;
    f.devPortableBuild = true;
    f.reservesCatalogNames = false;
    f.buildCommits = {QVariantMap{{QStringLiteral("name"), QStringLiteral("logos-basecamp")}}};
    f.userDirectory = QStringLiteral("/home/me/Logos");
    f.repositoryManagement = false;
    return f;
}

// The service and, through `host`, the fake it owns.
struct Service {
    FakeHost* host = new FakeHost;
    SettingsService settings{facts(), std::unique_ptr<SettingsHost>(host)};
};

} // namespace

class SettingsServiceTest : public QObject {
    Q_OBJECT

private slots:
    void factsAreShownAsGiven()
    {
        Service s;
        QCOMPARE(s.settings.buildVersion(), QStringLiteral("0.5.0"));
        QVERIFY(s.settings.portableBuild());
        QVERIFY(s.settings.devPortableBuild());
        QVERIFY(!s.settings.reservesCatalogNames());
        QCOMPARE(s.settings.buildCommits().size(), 1);
        QCOMPARE(s.settings.userDirectory(), QStringLiteral("/home/me/Logos"));
        QVERIFY(!s.settings.repositoryManagement());
    }

    void actionsGoToBasecamp()
    {
        Service s;
        QVERIFY(s.settings.loadApp(QStringLiteral("chat_ui")));
        QVERIFY(s.settings.unloadApp(QStringLiteral("chat_ui")));
        QVERIFY(s.settings.loadModule(QStringLiteral("chat_module")));
        QVERIFY(s.settings.unloadModule(QStringLiteral("chat_module")));
        QVERIFY(s.settings.setDownloadSource(QStringLiteral("http")));
        QVERIFY(s.settings.refreshDownloadSource());
        QCOMPARE(s.host->calls, (QStringList{"loadApp chat_ui", "unloadApp chat_ui",
                                             "loadModule chat_module", "unloadModule chat_module",
                                             "setDownloadSource http", "refreshDownloadSource"}));
        s.host->opens = false;
        QVERIFY(!s.settings.openUserDirectory());
        QCOMPARE(s.settings.downloadSource(), QStringLiteral("any"));
    }

    // Basecamp's own plumbing and apps' backends stay as they are.
    void protectedModulesAndBackendsAreRefused()
    {
        Service s;
        QCOMPARE(s.settings.protectedModules(),
                 (QStringList{"package_manager", "package_downloader", "capability_module",
                              "intents_module"}));
        s.host->backends = {QStringLiteral("chat_ui_backend")};
        QStringList refused = s.settings.protectedModules();
        refused << QStringLiteral("chat_ui_backend");
        for (const QString& name : refused) {
            QVERIFY2(!s.settings.loadModule(name), qPrintable(name));
            QVERIFY2(!s.settings.unloadModule(name), qPrintable(name));
        }
        QCOMPARE(s.host->calls, QStringList());
    }

    // It owns its host, so nothing it is told can reach one that is gone.
    void theHostLivesAsLongAsTheService()
    {
        bool gone = false;
        auto host = std::make_unique<FakeHost>();
        host->gone = &gone;
        auto* settings = new SettingsService(facts(), std::move(host));
        settings->onAppsChanged();
        QVERIFY(!gone);
        delete settings;
        QVERIFY(gone);
    }

    // Empty until Basecamp says they changed, then a fresh read each time.
    void listsFollowBasecamp()
    {
        Service s;
        QSignalSpy appsChanged(&s.settings, &SettingsService::appsChanged);
        QSignalSpy modulesChanged(&s.settings, &SettingsService::modulesChanged);
        s.host->appRows = {row("chat_ui")};
        s.host->moduleRows = {row("chat_module"), row("storage_module")};
        QCOMPARE(s.settings.apps()->rowCount(), 0);
        QCOMPARE(s.settings.modules()->rowCount(), 0);

        s.settings.onAppsChanged();
        s.settings.onModulesChanged();
        QCOMPARE(s.settings.apps()->rowCount(), 1);
        QCOMPARE(s.settings.modules()->rowCount(), 2);
        QCOMPARE(appsChanged.count(), 1);
        QCOMPARE(modulesChanged.count(), 1);

        s.host->moduleRows = {row("chat_module")};
        s.settings.onModulesChanged();
        QCOMPARE(s.settings.modules()->rowCount(), 1);
        QCOMPARE(modulesChanged.count(), 2);
    }

    // The downloader's answer to setDownloadSource is read after an event
    // that carries nothing; an accepted one leaves no error behind.
    void downloadSourceAnswersAreRead()
    {
        Service s;
        QVERIFY(s.settings.downloadSourceAccepted());
        QCOMPARE(s.settings.downloadSourceError(), QString());
        QSignalSpy answered(&s.settings, &SettingsService::downloadSourceAnswered);

        s.settings.onDownloadSourceAnswered(false, QStringLiteral("no node"));
        QCOMPARE(answered.count(), 1);
        QVERIFY(answered.at(0).isEmpty());
        QVERIFY(!s.settings.downloadSourceAccepted());
        QCOMPARE(s.settings.downloadSourceError(), QStringLiteral("no node"));

        s.settings.onDownloadSourceAnswered(true, QStringLiteral("ignored"));
        QCOMPARE(answered.count(), 2);
        QVERIFY(s.settings.downloadSourceAccepted());
        QCOMPARE(s.settings.downloadSourceError(), QString());
    }

    // Loading from the refresh until the apps come back; a second refresh
    // meanwhile waits for the same answer.
    void appsLoadUntilTheyComeBack()
    {
        Service s;
        QSignalSpy changed(&s.settings, &SettingsService::loadingChanged);

        QVERIFY(s.settings.refreshApps());
        QVERIFY(s.settings.refreshApps());
        QVERIFY(s.settings.loading());
        QCOMPARE(s.host->calls, (QStringList{"refreshApps", "refreshApps"}));

        s.settings.onAppsChanged();
        QVERIFY(!s.settings.loading());
        QCOMPARE(changed.count(), 2);

        // A change nobody refreshed for leaves it alone.
        s.settings.onAppsChanged();
        QVERIFY(!s.settings.loading());
        QCOMPARE(changed.count(), 2);
    }

    // The modules are read again at once; loading ends a turn later, so a
    // view sees it.
    void modulesLoadForOneTurn()
    {
        Service s;
        QVERIFY(s.settings.refreshModules());
        QCOMPARE(s.host->calls, QStringList{"refreshModules"});
        QVERIFY(s.settings.loading());
        QTRY_VERIFY(!s.settings.loading());
    }

    // Both refreshes at once share one loading state.
    void bothRefreshesShareLoading()
    {
        Service s;
        QSignalSpy changed(&s.settings, &SettingsService::loadingChanged);
        s.settings.refreshApps();
        s.settings.refreshModules();
        QCoreApplication::processEvents();
        QCOMPARE(changed.count(), 1);
        QVERIFY(s.settings.loading());
        s.settings.onAppsChanged();
        QVERIFY(!s.settings.loading());
        QCOMPARE(changed.count(), 2);
    }
};

QTEST_GUILESS_MAIN(SettingsServiceTest)
#include "settings_service_test.moc"

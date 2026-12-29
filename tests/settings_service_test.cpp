// srcdeps: SettingsService.cpp ModuleInstanceModel.cpp
//
// Settings' part of Basecamp's API: what it hands on to Basecamp, what it
// refuses, the two lists it keeps, when it says it is loading, and the
// answers it is told.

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
    QVariantList repositoryRows;
    bool repositoriesAreLoading = false;
    QVariantList publisherRows;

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
    QVariantList repositories() const override { return repositoryRows; }
    bool repositoriesLoading() const override { return repositoriesAreLoading; }
    void refreshRepositories() override { calls << QStringLiteral("refreshRepositories"); }
    void refreshCatalogs() override { calls << QStringLiteral("refreshCatalogs"); }
    void addRepository(const QString& url) override { calls << "addRepository " + url; }
    void removeRepository(const QString& url) override { calls << "removeRepository " + url; }
    void setRepositoryEnabled(const QString& url, bool enabled) override
    {
        calls << QStringLiteral("setRepositoryEnabled %1 %2")
                     .arg(url, enabled ? QStringLiteral("true") : QStringLiteral("false"));
    }
    QVariantList trustedPublishers() const override { return publisherRows; }
    QStringList installedFromPublisher(const QString& did) const override { return {did + "'s app"}; }
    void refreshTrustedPublishers() override { calls << QStringLiteral("refreshTrustedPublishers"); }
    void removeTrustedPublisher(const QString& keyName) override
    { calls << "removeTrustedPublisher " + keyName; }
    QString moduleMethods(const QString& name) override
    { calls << "moduleMethods " + name; return QStringLiteral("[\"methods\"]"); }
    QString moduleEvents(const QString& name) override
    { calls << "moduleEvents " + name; return QStringLiteral("[\"events\"]"); }
    QString callModuleMethod(const QString& name, const QString& method,
                             const QString& parametersJson, const QString& argsJson) override
    {
        calls << QStringList{QStringLiteral("callModuleMethod"), name, method, parametersJson, argsJson}
                     .join(QLatin1Char(' '));
        return QStringLiteral("{\"result\":1}");
    }
    QString chosenShell() const override { return shell; }
    bool chooseShell(const QString& id) override
    {
        calls << "chooseShell " + id;
        if (!saves) return false;
        shell = id;
        return true;
    }

    QVariantList intentChoices() const override { return choiceRows; }
    int intentChoicesComingBack() const override { return comingBack; }
    bool revokeIntentChoice(const QString& intent, const QString& requester) override
    {
        calls << QStringLiteral("revokeIntentChoice %1 %2").arg(intent, requester);
        return revokes;
    }
    bool revokeAllIntentChoices() override
    {
        calls << QStringLiteral("revokeAllIntentChoices");
        return revokes;
    }

    QString shell = QStringLiteral("legacy");
    bool saves = true;
    QVariantList choiceRows;
    bool revokes = true;
    int comingBack = 0;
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
    f.shells = {QVariantMap{{QStringLiteral("id"), QStringLiteral("legacy")},
                            {QStringLiteral("name"), QStringLiteral("Basecamp Legacy")}},
                QVariantMap{{QStringLiteral("id"), QStringLiteral("tabs")},
                            {QStringLiteral("name"), QStringLiteral("Tabs")}}};
    f.runningShell = QStringLiteral("legacy");
    f.shellSetAside = {{QStringLiteral("id"), QStringLiteral("tabs")},
                       {QStringLiteral("reason"), QStringLiteral("unfinished")}};
    return f;
}

SettingsService::Facts managingRepositories()
{
    SettingsService::Facts f = facts();
    f.repositoryManagement = true;
    return f;
}

// The service and, through `host`, the fake it owns.
struct Service {
    explicit Service(SettingsService::Facts f = facts())
        : settings(std::move(f), std::unique_ptr<SettingsHost>(host)) {}
    FakeHost* host = new FakeHost;
    SettingsService settings;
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
        QCOMPARE(s.settings.shells().size(), 2);
        QCOMPARE(s.settings.runningShell(), QStringLiteral("legacy"));
        QCOMPARE(s.settings.shellSetAside().value(QStringLiteral("reason")).toString(),
                 QStringLiteral("unfinished"));
    }

    // A shell this Basecamp ships is saved for the next start.
    void aShippedShellIsChosenForTheNextStart()
    {
        Service s;
        QSignalSpy changed(&s.settings, &SettingsService::chosenShellChanged);
        QVERIFY(s.settings.chooseShell(QStringLiteral("tabs")));
        QCOMPARE(s.settings.chosenShell(), QStringLiteral("tabs"));
        QCOMPARE(s.settings.runningShell(), QStringLiteral("legacy"));
        QCOMPARE(s.host->calls, QStringList{"chooseShell tabs"});
        QCOMPARE(changed.count(), 1);
    }

    // Picking the shell the next start loads anyway, the default, saves it
    // too: a chosen shell falls back sooner, and it stays when the default
    // changes. Nothing changed, so nothing is announced.
    void choosingTheDefaultSavesIt()
    {
        Service s;
        QSignalSpy changed(&s.settings, &SettingsService::chosenShellChanged);
        QVERIFY(s.settings.chooseShell(QStringLiteral("legacy")));
        QCOMPARE(s.host->calls, QStringList{"chooseShell legacy"});
        QCOMPARE(changed.count(), 0);
    }

    // Not a shell it ships: refused, and Basecamp isn't asked. One it couldn't
    // save is refused too.
    void onlyAShippedShellCanBeChosen()
    {
        Service s;
        QSignalSpy changed(&s.settings, &SettingsService::chosenShellChanged);
        QVERIFY(!s.settings.chooseShell(QStringLiteral("/tmp/evil")));
        QVERIFY(!s.settings.chooseShell(QString()));
        QVERIFY(s.host->calls.isEmpty());
        s.host->saves = false;
        QVERIFY(!s.settings.chooseShell(QStringLiteral("tabs")));
        QCOMPARE(s.settings.chosenShell(), QStringLiteral("legacy"));
        QCOMPARE(changed.count(), 0);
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

    // Where Basecamp manages repositories, their actions and lists go to it.
    void repositoryActionsGoToBasecamp()
    {
        Service s(managingRepositories());
        s.host->repositoryRows = {QVariantMap{{QStringLiteral("url"), QStringLiteral("https://r/")}}};
        s.host->repositoriesAreLoading = true;
        s.host->publisherRows = {QVariantMap{{QStringLiteral("keyName"), QStringLiteral("k")}}};
        QCOMPARE(s.settings.repositories(), s.host->repositoryRows);
        QVERIFY(s.settings.repositoriesLoading());
        QCOMPARE(s.settings.trustedPublishers(), s.host->publisherRows);
        QCOMPARE(s.settings.installedFromPublisher(QStringLiteral("did:k")), QStringList{"did:k's app"});

        QVERIFY(s.settings.refreshRepositories());
        QVERIFY(s.settings.refreshCatalogs());
        QVERIFY(s.settings.addRepository(QStringLiteral("https://a/")));
        QVERIFY(s.settings.removeRepository(QStringLiteral("https://a/")));
        QVERIFY(s.settings.setRepositoryEnabled(QStringLiteral("https://r/"), false));
        QVERIFY(s.settings.refreshTrustedPublishers());
        QVERIFY(s.settings.removeTrustedPublisher(QStringLiteral("k")));
        QCOMPARE(s.host->calls, (QStringList{"refreshRepositories", "refreshCatalogs",
                                             "addRepository https://a/", "removeRepository https://a/",
                                             "setRepositoryEnabled https://r/ false",
                                             "refreshTrustedPublishers", "removeTrustedPublisher k"}));
    }

    // Where it manages none (standalone), there is nothing to show and
    // nothing reaches Basecamp.
    void repositoryActionsAreRefusedWhereNoneAreManaged()
    {
        Service s;
        s.host->repositoryRows = {QVariantMap{{QStringLiteral("url"), QStringLiteral("https://r/")}}};
        s.host->repositoriesAreLoading = true;
        s.host->publisherRows = {QVariantMap{{QStringLiteral("keyName"), QStringLiteral("k")}}};
        QCOMPARE(s.settings.repositories(), QVariantList());
        QVERIFY(!s.settings.repositoriesLoading());
        QCOMPARE(s.settings.trustedPublishers(), QVariantList());
        QCOMPARE(s.settings.installedFromPublisher(QStringLiteral("did:k")), QStringList());

        QVERIFY(!s.settings.refreshRepositories());
        QVERIFY(!s.settings.refreshCatalogs());
        QVERIFY(!s.settings.addRepository(QStringLiteral("https://a/")));
        QVERIFY(!s.settings.removeRepository(QStringLiteral("https://r/")));
        QVERIFY(!s.settings.setRepositoryEnabled(QStringLiteral("https://r/"), false));
        QVERIFY(!s.settings.refreshTrustedPublishers());
        QVERIFY(!s.settings.removeTrustedPublisher(QStringLiteral("k")));
        QCOMPARE(s.host->calls, QStringList());
    }

    // Remembered intent choices: Basecamp's rows as they are, told when they
    // change, and taken back by Basecamp, which says whether anything went.
    // Not tied to repositories: standalone mode has the chooser too.
    void intentChoicesGoToBasecamp()
    {
        Service s;
        s.host->choiceRows = {QVariantMap{{QStringLiteral("intent"), QStringLiteral("test.echo")},
                                          {QStringLiteral("requester"), QStringLiteral("*")}}};
        QCOMPARE(s.settings.intentChoices(), s.host->choiceRows);

        QSignalSpy changed(&s.settings, &SettingsService::intentChoicesChanged);
        s.settings.onIntentChoicesChanged();
        QCOMPARE(changed.count(), 1);
        // How many revoked ones a restart brings back, read after the event.
        QCOMPARE(s.settings.intentChoicesComingBack(), 0);
        s.host->comingBack = 2;
        QCOMPARE(s.settings.intentChoicesComingBack(), 2);

        QVERIFY(s.settings.revokeIntentChoice(QStringLiteral("test.echo"), QStringLiteral("*")));
        QVERIFY(s.settings.revokeAllIntentChoices());
        s.host->revokes = false;
        QVERIFY(!s.settings.revokeIntentChoice(QStringLiteral("test.echo"), QStringLiteral("chat_ui")));
        QVERIFY(!s.settings.revokeAllIntentChoices());
        QCOMPARE(s.host->calls, (QStringList{"revokeIntentChoice test.echo *", "revokeAllIntentChoices",
                                             "revokeIntentChoice test.echo chat_ui",
                                             "revokeAllIntentChoices"}));
    }

    // A revoke that names no intent or no requester would match nothing, or
    // read as "all": refused before Basecamp hears of it.
    void anIncompleteRevokeIsRefused()
    {
        Service s;
        QVERIFY(!s.settings.revokeIntentChoice(QString(), QStringLiteral("*")));
        QVERIFY(!s.settings.revokeIntentChoice(QStringLiteral("test.echo"), QString()));
        QCOMPARE(s.host->calls, QStringList());
    }

    // Each answer is read after an event that carries nothing; an accepted
    // one leaves no error behind.
    void repositoryAnswersAreRead()
    {
        Service s(managingRepositories());
        QVERIFY(s.settings.repositoryAccepted());
        QSignalSpy answered(&s.settings, &SettingsService::repositoryAnswered);

        s.settings.onRepositoryAnswered(QStringLiteral("add"), QStringLiteral("https://a/"), false,
                                        QStringLiteral("fetch failed"));
        QCOMPARE(answered.count(), 1);
        QVERIFY(answered.at(0).isEmpty());
        QCOMPARE(s.settings.repositoryOperation(), QStringLiteral("add"));
        QCOMPARE(s.settings.repositoryUrl(), QStringLiteral("https://a/"));
        QVERIFY(!s.settings.repositoryAccepted());
        QCOMPARE(s.settings.repositoryError(), QStringLiteral("fetch failed"));

        s.settings.onRepositoryAnswered(QStringLiteral("refresh"), QString(), true,
                                        QStringLiteral("ignored"));
        QCOMPARE(answered.count(), 2);
        QCOMPARE(s.settings.repositoryOperation(), QStringLiteral("refresh"));
        QCOMPARE(s.settings.repositoryUrl(), QString());
        QVERIFY(s.settings.repositoryAccepted());
        QCOMPARE(s.settings.repositoryError(), QString());

        QSignalSpy failed(&s.settings, &SettingsService::trustedPublisherChangeFailed);
        s.settings.onTrustedPublisherChangeFailed(QStringLiteral("key file is read-only"));
        QCOMPARE(failed.count(), 1);
        QVERIFY(failed.at(0).isEmpty());
        QCOMPARE(s.settings.trustedPublisherChangeError(), QStringLiteral("key file is read-only"));
    }

    // The Module Inspector's Interface screen asks Basecamp, and shows its
    // answer as it is.
    void moduleInterfaceGoesToBasecamp()
    {
        Service s;
        QCOMPARE(s.settings.moduleMethods(QStringLiteral("chat_module")), QStringLiteral("[\"methods\"]"));
        QCOMPARE(s.settings.moduleEvents(QStringLiteral("chat_module")), QStringLiteral("[\"events\"]"));
        QCOMPARE(s.settings.callModuleMethod(QStringLiteral("chat_module"), QStringLiteral("send"),
                                             QStringLiteral("[p]"), QStringLiteral("[a]")),
                 QStringLiteral("{\"result\":1}"));
        QCOMPARE(s.host->calls, (QStringList{"moduleMethods chat_module", "moduleEvents chat_module",
                                             "callModuleMethod chat_module send [p] [a]"}));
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

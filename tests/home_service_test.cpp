// srcdeps: HomeService.cpp AppsFilterProxy.cpp
//
// Home's part of Basecamp's API: what it reads from Basecamp, what it hands
// on, what it refuses, and its search: by kind and query, its own model for
// each call, following the catalog, and the caller's (QML's) to keep.

#include "HomeService.h"

#include "BasecampModelRoles.h"

#include <QJSValue>
#include <QQmlEngine>
#include <QSignalSpy>
#include <QStandardItemModel>
#include <QTest>

namespace {

class FakeHost final : public HomeHost {
public:
    QStandardItemModel* rows = nullptr;
    bool loading = false;
    QVariantList installed{QVariantMap{{"name", "wallet_ui"}}};
    QVariantList recent{QVariantMap{{"name", "chat_ui"}}};
    QVariantList closed{QVariantMap{{"name", "notes_ui"}}};
    QStringList calls;
    // Standalone mode can leave either out.
    bool hasAppManager = true;
    bool hasPackageManager = true;

    QAbstractItemModel* catalog() const override { return rows; }
    bool catalogLoading() const override { return loading; }
    QVariantList installedApps() const override { return installed; }
    QVariantList recentApps() const override { return recent; }
    QVariantList recentlyClosedApps() const override { return closed; }
    void refreshCatalog() override { calls << QStringLiteral("refreshCatalog"); }
    void openApp(const QString& name, const QString& repositoryUrl) override
    { calls << "openApp " + name + " " + repositoryUrl; }
    void reopenApp(const QString& name) override { calls << "reopenApp " + name; }
    void showPackage(const QString& name, const QString& repositoryUrl) override
    { calls << "showPackage " + name + " " + repositoryUrl; }
    void installPackage(const QString& name, const QString& repositoryUrl) override
    { calls << "installPackage " + name + " " + repositoryUrl; }
    bool showApps(const QString& query) override
    {
        if (!hasAppManager) return false;
        calls << "showApps " + query;
        return true;
    }
    bool showPackages() override
    {
        if (!hasPackageManager) return false;
        calls << QStringLiteral("showPackages");
        return true;
    }
};

QStandardItem* row(const QString& name, const QString& type, const QString& displayName = {},
                   const QString& description = {}, bool installable = true)
{
    auto* item = new QStandardItem;
    item->setData(name, AppsModelRoles::NameRole);
    item->setData(type, AppsModelRoles::TypeRole);
    item->setData(displayName.isEmpty() ? name : displayName, AppsModelRoles::DisplayNameRole);
    item->setData(description, AppsModelRoles::DescriptionRole);
    item->setData(installable, AppsModelRoles::HasInstallableVersionRole);
    item->setData(false, AppsModelRoles::IsInstalledRole);
    return item;
}

QStringList names(QAbstractItemModel* model)
{
    QStringList out;
    for (int i = 0; model && i < model->rowCount(); ++i)
        out << model->index(i, 0).data(AppsModelRoles::NameRole).toString();
    return out;
}

} // namespace

class HomeServiceTest : public QObject {
    Q_OBJECT

    QStandardItemModel m_catalog;
    FakeHost* m_host = nullptr;
    std::unique_ptr<HomeService> m_home;

    void make(bool catalogAvailable = true)
    {
        auto host = std::make_unique<FakeHost>();
        host->rows = &m_catalog;
        m_host = host.get();
        m_home = std::make_unique<HomeService>(catalogAvailable, std::move(host));
    }

private slots:
    void init()
    {
        m_catalog.clear();
        m_catalog.appendRow(row("main_ui", "ui_qml"));
        m_catalog.appendRow(row("wallet_ui", "ui_qml", "Wallet"));
        m_catalog.appendRow(row("chat_ui", "ui_qml", "Chat"));
        m_catalog.appendRow(row("wallet_module", "core", {}, "Keys for the wallet"));
        m_catalog.appendRow(row("waku_module", "core"));
        // Nothing this host can install, and not installed.
        m_catalog.appendRow(row("walrus_ui", "ui_qml", "Walrus", {}, false));
        make();
    }

    void cleanup() { m_home.reset(); }

    void readsWhatBasecampHolds()
    {
        QVERIFY(m_home->catalogAvailable());
        QCOMPARE(m_home->catalog(), &m_catalog);
        QCOMPARE(m_home->catalogLoading(), false);
        m_host->loading = true;
        QCOMPARE(m_home->catalogLoading(), true);
        QCOMPARE(m_home->installedApps(), m_host->installed);
        QCOMPARE(m_home->recentApps(), m_host->recent);
        QCOMPARE(m_home->recentlyClosedApps(), m_host->closed);
        make(false);
        QVERIFY(!m_home->catalogAvailable());
    }

    // What the Welcome page asks for, as it asked the sidebar shell before.
    void handsEachRequestToBasecamp()
    {
        QVERIFY(m_home->refreshCatalog());
        QVERIFY(m_home->openApp("wallet_ui", "https://repo/"));
        QVERIFY(m_home->reopenApp("notes_ui"));
        QVERIFY(m_home->showPackage("waku_module", "https://b/"));
        QVERIFY(m_home->installPackage("wallet_module", "https://a/"));
        QVERIFY(m_home->discoverApps());
        QVERIFY(m_home->managePackages());
        QVERIFY(m_home->showAllResults("app", " wal "));
        QVERIFY(m_home->showAllResults("package", "wal"));
        QCOMPARE(m_host->calls,
                 (QStringList{"refreshCatalog", "openApp wallet_ui https://repo/", "reopenApp notes_ui",
                              "showPackage waku_module https://b/",
                              "installPackage wallet_module https://a/", "showApps ",
                              "showPackages", "showApps wal", "showPackages"}));
    }

    void refusesWhatItCannotDo()
    {
        QVERIFY(!m_home->openApp({}, "https://repo/"));
        QVERIFY(!m_home->reopenApp({}));
        QVERIFY(!m_home->showPackage({}, "https://a/"));
        QVERIFY(!m_home->installPackage({}, "https://a/"));
        QVERIFY(!m_home->showAllResults("ui_qml", "wal"));
        QVERIFY(m_host->calls.isEmpty());
        // No catalogue to read.
        make(false);
        QVERIFY(!m_home->refreshCatalog());
        QVERIFY(m_host->calls.isEmpty());
    }

    // Standalone mode can leave App Manager and Package Manager out: asked
    // for them, the service says it couldn't, not that it did.
    void refusesASectionThisBasecampHasNot()
    {
        m_host->hasAppManager = false;
        m_host->hasPackageManager = false;
        QVERIFY(!m_home->discoverApps());
        QVERIFY(!m_home->managePackages());
        QVERIFY(!m_home->showAllResults("app", "wal"));
        QVERIFY(!m_home->showAllResults("package", "wal"));
        QVERIFY(m_host->calls.isEmpty());
        m_host->hasPackageManager = true;
        QVERIFY(m_home->managePackages());
        QVERIFY(!m_home->discoverApps());
        QCOMPARE(m_host->calls, QStringList{"showPackages"});
    }

    void searchFindsTheKindAndTheQuery()
    {
        std::unique_ptr<QAbstractItemModel> apps(m_home->search("wal", "app"));
        std::unique_ptr<QAbstractItemModel> packages(m_home->search("  wal ", "package"));
        // By display name; never Basecamp's own shell, nor what can't install.
        QCOMPARE(names(apps.get()), QStringList{"wallet_ui"});
        // By description too.
        QCOMPARE(names(packages.get()), QStringList{"wallet_module"});
        std::unique_ptr<QAbstractItemModel> every(m_home->search({}, "app"));
        QCOMPARE(names(every.get()), (QStringList{"wallet_ui", "chat_ui"}));
        QCOMPARE(m_home->search("wal", "ui_qml"), nullptr);
    }

    // The best match first: a running app, then an installed one, then the
    // catalog's, as they are when the search is made.
    void searchRanksRunningThenInstalled()
    {
        m_catalog.appendRow(row("wallet_two_ui", "ui_qml", "Wallet Two"));
        m_catalog.appendRow(row("wallet_three_ui", "ui_qml", "Wallet Three"));
        m_catalog.item(6)->setData(true, AppsModelRoles::IsInstalledRole);
        m_host->installed = {QVariantMap{{"name", "wallet_ui"}, {"isLoaded", false}},
                             QVariantMap{{"name", "wallet_three_ui"}, {"isLoaded", true}}};
        std::unique_ptr<QAbstractItemModel> apps(m_home->search("wallet", "app"));
        QCOMPARE(names(apps.get()), (QStringList{"wallet_three_ui", "wallet_two_ui", "wallet_ui"}));
    }

    // Each search is its own: two screens can search at once.
    void eachSearchIsItsOwn()
    {
        std::unique_ptr<QAbstractItemModel> first(m_home->search("wal", "app"));
        std::unique_ptr<QAbstractItemModel> second(m_home->search("chat", "app"));
        QVERIFY(first.get() != second.get());
        QCOMPARE(first->parent(), nullptr);
        QCOMPARE(names(first.get()), QStringList{"wallet_ui"});
        QCOMPARE(names(second.get()), QStringList{"chat_ui"});
    }

    // Shown results follow the catalog: a row that arrives, and an install.
    void resultsFollowTheCatalog()
    {
        std::unique_ptr<QAbstractItemModel> apps(m_home->search("wal", "app"));
        m_catalog.appendRow(row("wallpaper_ui", "ui_qml", "Wallpaper"));
        QCOMPARE(names(apps.get()), (QStringList{"wallet_ui", "wallpaper_ui"}));

        QSignalSpy changed(apps.get(), &QAbstractItemModel::dataChanged);
        m_catalog.item(1)->setData(true, AppsModelRoles::IsInstalledRole);
        QVERIFY(!changed.isEmpty());
        QCOMPARE(apps->index(0, 0).data(AppsModelRoles::IsInstalledRole).toBool(), true);
    }

    // From QML, what a search returns is the engine's: it is collected once
    // nothing refers to it, so a page searching as it's typed into leaks nothing.
    void qmlOwnsWhatItSearched()
    {
        QQmlEngine engine;
        QQmlEngine::setObjectOwnership(m_home.get(), QQmlEngine::CppOwnership);
        engine.globalObject().setProperty("home", engine.newQObject(m_home.get()));
        const QJSValue found = engine.evaluate(QStringLiteral("home.search('wal', 'app')"));
        QVERIFY2(!found.isError(), qPrintable(found.toString()));
        QObject* model = found.toQObject();
        QVERIFY(model);
        QCOMPARE(QQmlEngine::objectOwnership(model), QQmlEngine::JavaScriptOwnership);
        QCOMPARE(engine.evaluate(QStringLiteral("home.search('wal', 'app').rowCount()")).toInt(), 1);
        QVERIFY(engine.evaluate(QStringLiteral("home.search('wal', 'neither')")).isNull());
    }
};

QTEST_GUILESS_MAIN(HomeServiceTest)
#include "home_service_test.moc"

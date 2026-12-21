#pragma once

#include "FixtureModels.h"

#include <QJsonObject>
#include <QObject>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

// Settings' part, in place of SettingsService (`backend.settings`).
class FixtureSettings : public QObject {
    Q_OBJECT
    Q_PROPERTY(QString buildVersion READ buildVersion CONSTANT)
    Q_PROPERTY(bool portableBuild READ portableBuild CONSTANT)
    Q_PROPERTY(bool devPortableBuild READ devPortableBuild CONSTANT)
    Q_PROPERTY(bool reservesCatalogNames READ reservesCatalogNames CONSTANT)
    Q_PROPERTY(QVariantList buildCommits READ buildCommits CONSTANT)
    Q_PROPERTY(QString userDirectory READ userDirectory CONSTANT)
    Q_PROPERTY(bool repositoryManagement READ repositoryManagement CONSTANT)
    Q_PROPERTY(QStringList protectedModules READ protectedModules CONSTANT)
    Q_PROPERTY(QAbstractItemModel* apps READ apps CONSTANT)
    Q_PROPERTY(QAbstractItemModel* modules READ modules CONSTANT)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString downloadSource READ downloadSource NOTIFY downloadSourceChanged)
    Q_PROPERTY(bool downloadSourceAccepted READ downloadSourceAccepted NOTIFY downloadSourceAnswered)
    Q_PROPERTY(QString downloadSourceError READ downloadSourceError NOTIFY downloadSourceAnswered)
    Q_PROPERTY(QVariantList repositories READ repositories NOTIFY repositoriesChanged)
    Q_PROPERTY(bool repositoriesLoading READ repositoriesLoading NOTIFY repositoriesLoadingChanged)
    Q_PROPERTY(QString repositoryOperation READ repositoryOperation NOTIFY repositoryAnswered)
    Q_PROPERTY(QString repositoryUrl READ repositoryUrl NOTIFY repositoryAnswered)
    Q_PROPERTY(bool repositoryAccepted READ repositoryAccepted NOTIFY repositoryAnswered)
    Q_PROPERTY(QString repositoryError READ repositoryError NOTIFY repositoryAnswered)
    Q_PROPERTY(QVariantList trustedPublishers READ trustedPublishers NOTIFY trustedPublishersChanged)
    Q_PROPERTY(QString trustedPublisherChangeError READ trustedPublisherChangeError
                   NOTIFY trustedPublisherChangeFailed)

public:
    explicit FixtureSettings(const QJsonObject& fixture, QObject* parent = nullptr);

    QString buildVersion() const;
    bool portableBuild() const;
    bool devPortableBuild() const;
    bool reservesCatalogNames() const;
    QVariantList buildCommits() const;
    QString userDirectory() const;
    bool repositoryManagement() const { return true; }
    QStringList protectedModules() const;
    QAbstractItemModel* apps() const;
    QAbstractItemModel* modules() const;
    bool loading() const;
    QString downloadSource() const;
    bool downloadSourceAccepted() const { return true; }
    QString downloadSourceError() const { return {}; }
    QVariantList repositories() const;
    bool repositoriesLoading() const;
    QString repositoryOperation() const { return {}; }
    QString repositoryUrl() const { return {}; }
    bool repositoryAccepted() const { return true; }
    QString repositoryError() const { return {}; }
    QVariantList trustedPublishers() const;
    QString trustedPublisherChangeError() const { return {}; }

    Q_INVOKABLE bool openUserDirectory();
    Q_INVOKABLE bool loadApp(const QString& name);
    Q_INVOKABLE bool unloadApp(const QString& name);
    Q_INVOKABLE bool refreshApps();
    Q_INVOKABLE bool loadModule(const QString& name);
    Q_INVOKABLE bool unloadModule(const QString& name);
    Q_INVOKABLE bool refreshModules();
    Q_INVOKABLE bool refreshDownloadSource();
    Q_INVOKABLE bool setDownloadSource(const QString& source);
    Q_INVOKABLE bool refreshRepositories();
    Q_INVOKABLE bool refreshCatalogs();
    Q_INVOKABLE bool addRepository(const QString& url);
    Q_INVOKABLE bool removeRepository(const QString& url);
    Q_INVOKABLE bool setRepositoryEnabled(const QString& url, bool enabled);
    Q_INVOKABLE bool refreshTrustedPublishers();
    Q_INVOKABLE bool removeTrustedPublisher(const QString& keyName);
    Q_INVOKABLE QStringList installedFromPublisher(const QString& did) const;
    Q_INVOKABLE QString moduleMethods(const QString& name);
    Q_INVOKABLE QString moduleEvents(const QString& name);
    Q_INVOKABLE QString callModuleMethod(const QString& name, const QString& method,
                                         const QString& parametersJson, const QString& argsJson);

signals:
    void appsChanged();
    void modulesChanged();
    void loadingChanged();
    void downloadSourceChanged();
    void downloadSourceAnswered();
    void repositoriesChanged();
    void repositoriesLoadingChanged();
    void repositoryAnswered();
    void trustedPublishersChanged();
    void trustedPublisherChangeFailed();

private:
    static bool noEffect(const char* action, const QString& argument = {});

    QJsonObject      m_fixture;
    FixtureListModel m_apps;
    FixtureListModel m_modules;
};

class FixtureBackend;

// Home's part, in place of HomeService (`backend.home`). The catalogue is the
// backend's `apps`; searching filters it by name and description.
class FixtureHome : public QObject {
    Q_OBJECT
    Q_PROPERTY(bool catalogAvailable READ catalogAvailable CONSTANT)
    Q_PROPERTY(bool catalogLoading READ catalogLoading NOTIFY catalogLoadingChanged)
    Q_PROPERTY(QAbstractItemModel* catalog READ catalog CONSTANT)
    Q_PROPERTY(QVariantList installedApps READ installedApps NOTIFY installedAppsChanged)
    Q_PROPERTY(QVariantList recentApps READ recentApps NOTIFY recentAppsChanged)
    Q_PROPERTY(QVariantList recentlyClosedApps READ recentlyClosedApps NOTIFY recentlyClosedAppsChanged)

public:
    FixtureHome(const QJsonObject& fixture, QAbstractItemModel* catalog, FixtureBackend* backend);

    bool catalogAvailable() const;
    bool catalogLoading() const;
    QAbstractItemModel* catalog() const { return m_catalog; }
    QVariantList installedApps() const;
    QVariantList recentApps() const;
    QVariantList recentlyClosedApps() const;

    Q_INVOKABLE QAbstractItemModel* search(const QString& query, const QString& kind) const;
    Q_INVOKABLE bool refreshCatalog();
    Q_INVOKABLE bool openApp(const QString& name, const QString& repositoryUrl);
    Q_INVOKABLE bool reopenApp(const QString& name);
    Q_INVOKABLE bool showPackage(const QString& name, const QString& repositoryUrl);
    Q_INVOKABLE bool installPackage(const QString& name, const QString& repositoryUrl);
    Q_INVOKABLE bool discoverApps();
    Q_INVOKABLE bool managePackages();
    Q_INVOKABLE bool showAllResults(const QString& kind, const QString& query);

signals:
    void catalogLoadingChanged();
    void installedAppsChanged();
    void recentAppsChanged();
    void recentlyClosedAppsChanged();

private:
    static bool noEffect(const char* action, const QString& argument);

    QJsonObject         m_fixture;
    QAbstractItemModel* m_catalog;
    FixtureBackend*     m_backend;
};

// The QObject the shell binds to, in place of MainUIBackend.
//
// Surface derived by enumerating what src/Basecamp/**.qml reads. No Logos.
class FixtureBackend : public QObject {
    Q_OBJECT
    Q_PROPERTY(int currentActiveSectionIndex READ currentActiveSectionIndex WRITE setCurrentActiveSectionIndex NOTIFY currentActiveSectionIndexChanged)
    Q_PROPERTY(QAbstractItemModel* appsModel READ appsModel CONSTANT)
    Q_PROPERTY(QObject* settings READ settings CONSTANT)
    Q_PROPERTY(QObject* home READ home CONSTANT)
    Q_PROPERTY(QVariantList launcherApps READ launcherApps NOTIFY launcherAppsChanged)
    Q_PROPERTY(QString currentVisibleApp READ currentVisibleApp NOTIFY currentVisibleAppChanged)
    Q_PROPERTY(QStringList loadingModules READ loadingModules NOTIFY loadingModulesChanged)
    Q_PROPERTY(QString buildVersion READ buildVersion CONSTANT)
    Q_PROPERTY(bool isPortableBuild READ isPortableBuild CONSTANT)
    Q_PROPERTY(bool isDevPortableBuild READ isDevPortableBuild CONSTANT)
    Q_PROPERTY(bool isMockBackend READ isMockBackend CONSTANT)
    Q_PROPERTY(bool appsLoading READ appsLoading NOTIFY appsLoadingChanged)

public:
    explicit FixtureBackend(const QJsonObject& fixture, QObject* parent = nullptr);

    int currentActiveSectionIndex() const;
    QAbstractItemModel* appsModel() const;
    QObject* settings() const;
    QObject* home() const;
    QVariantList launcherApps() const;
    QString currentVisibleApp() const;
    QStringList loadingModules() const;
    QString buildVersion() const;
    bool isPortableBuild() const;
    bool isDevPortableBuild() const;
    bool isMockBackend() const;
    bool appsLoading() const;

    Q_INVOKABLE QString displayNameFor(const QString& moduleName) const;
    Q_INVOKABLE void confirmUnloadCascade(const QString& moduleName);
    Q_INVOKABLE void confirmUninstallCascade(const QString& moduleName);
    Q_INVOKABLE void confirmUninstallMultiCascade(const QStringList& moduleNames);
    Q_INVOKABLE void cancelMultiUninstall(const QStringList& moduleNames);
    Q_INVOKABLE void cancelPendingAction(const QString& moduleName);
    Q_INVOKABLE void confirmInstallGate(const QString& name);
    Q_INVOKABLE void cancelInstallGate(const QString& name);
    Q_INVOKABLE void openApp(const QString& name, const QString& repositoryUrl, bool allowFastLaunch = true);
    Q_INVOKABLE void requestCatalog();

    // Not QML-bound: the shell reaches this through IShellHost.
    void setCurrentVisibleApp(const QString& name);

public slots:
    void setCurrentActiveSectionIndex(int index);
    void onAppLauncherClicked(const QString& appName);

signals:
    void appsLoadingChanged();
    void currentActiveSectionIndexChanged();
    void currentVisibleAppChanged();
    void launcherAppsChanged();
    void loadingModulesChanged();

private:
    QJsonObject      m_fixture;
    FixtureListModel m_apps;
    FixtureSettings  m_settings;
    FixtureHome      m_home;
    int              m_sectionIndex = 0;
    QString          m_currentVisibleApp;
};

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
    Q_PROPERTY(QVariantList intentChoices READ intentChoices NOTIFY intentChoicesChanged)
    Q_PROPERTY(bool intentChoicesSaveFailed READ intentChoicesSaveFailed NOTIFY intentChoicesChanged)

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
    QVariantList intentChoices() const;
    bool intentChoicesSaveFailed() const { return false; }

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
    Q_INVOKABLE bool revokeIntentChoice(const QString& intent, const QString& requester);
    Q_INVOKABLE bool revokeAllIntentChoices();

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
    void intentChoicesChanged();

private:
    static bool noEffect(const char* action, const QString& argument = {});

    QJsonObject      m_fixture;
    FixtureListModel m_apps;
    FixtureListModel m_modules;
};

class FixtureFrame;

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
    FixtureHome(const QJsonObject& fixture, QAbstractItemModel* catalog, FixtureFrame* frame,
                QObject* parent = nullptr);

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
    FixtureFrame*       m_frame;
};

// The frame's part, in place of FrameService (`backend.frame`). No app opens
// in the preview: there are no rows, and opening one only says so. Every
// section is offered, and going to one shows it.
class FixtureFrame : public QObject {
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* apps READ apps CONSTANT)
    Q_PROPERTY(QString front READ front NOTIFY frontChanged)
    Q_PROPERTY(QString section READ section NOTIFY sectionChanged)
    Q_PROPERTY(QStringList sections READ sections CONSTANT)
    Q_PROPERTY(QVariantList launcherApps READ launcherApps NOTIFY launcherAppsChanged)
    Q_PROPERTY(QStringList loadingApps READ loadingApps NOTIFY loadingAppsChanged)
    Q_PROPERTY(QStringList stoppedApps READ stoppedApps NOTIFY stoppedAppsChanged)
    Q_PROPERTY(QVariantMap build READ build CONSTANT)

public:
    explicit FixtureFrame(const QJsonObject& fixture, QObject* parent = nullptr);

    QAbstractItemModel* apps() const { return const_cast<FixtureListModel*>(&m_apps); }
    QString front() const;
    QString section() const { return m_section; }
    QStringList sections() const;
    QVariantList launcherApps() const;
    QStringList loadingApps() const;
    QStringList stoppedApps() const { return {}; }
    QVariantMap build() const;
    Q_INVOKABLE QString sectionApp(const QString& section) const;

    Q_INVOKABLE bool open(const QString& name);
    Q_INVOKABLE bool close(const QString& name);
    Q_INVOKABLE bool reopen(const QString& name);
    Q_INVOKABLE bool bringToFront(const QString& name);
    Q_INVOKABLE bool go(const QString& section);
    // Nothing kept to reopen here.
    Q_INVOKABLE bool restoreApps() { return false; }

signals:
    void frontChanged();
    void sectionChanged();
    void launcherAppsChanged();
    void loadingAppsChanged();
    void stoppedAppsChanged();

private:
    QJsonObject      m_fixture;
    FixtureListModel m_apps;
    QString          m_section = QStringLiteral("workspace");
};

// The QObject the shell binds to, in place of MainUIBackend.
//
// Surface derived by enumerating what shell-common/Basecamp/**.qml and
// shells/*/Basecamp/**.qml read. No Logos.
class FixtureBackend : public QObject {
    Q_OBJECT
    Q_PROPERTY(QAbstractItemModel* appsModel READ appsModel CONSTANT)
    Q_PROPERTY(QObject* settings READ settings CONSTANT)
    Q_PROPERTY(QObject* home READ home CONSTANT)
    Q_PROPERTY(QObject* frame READ frame CONSTANT)
    Q_PROPERTY(bool appsLoading READ appsLoading NOTIFY appsLoadingChanged)

public:
    explicit FixtureBackend(const QJsonObject& fixture, QObject* parent = nullptr);

    QAbstractItemModel* appsModel() const;
    QObject* settings() const;
    QObject* home() const;
    QObject* frame() const;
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

signals:
    void appsLoadingChanged();

private:
    QJsonObject      m_fixture;
    FixtureListModel m_apps;
    FixtureSettings  m_settings;
    FixtureHome      m_home;
    FixtureFrame     m_frame;
};

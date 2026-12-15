#pragma once

#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>

#include <memory>

class ModuleInstanceModel;

// What Settings' service asks of the rest of Basecamp. MainUIBackend implements
// it over its managers; the unit test with a fake.
class SettingsHost {
public:
    virtual ~SettingsHost() = default;

    virtual QVariantList apps() const = 0;
    virtual QVariantList coreModules() const = 0;
    virtual bool isAppBackend(const QString& name) const = 0;
    virtual void loadApp(const QString& name) = 0;
    virtual void unloadApp(const QString& name) = 0;
    virtual void loadModule(const QString& name) = 0;
    virtual void unloadModule(const QString& name) = 0;
    // Asks for the apps again: they come back as SettingsService::onAppsChanged().
    virtual void refreshApps() = 0;
    // Reads the core modules again, before it returns.
    virtual void refreshModules() = 0;
    virtual QString downloadSource() const = 0;
    virtual void refreshDownloadSource() = 0;
    // The downloader's answer comes back as SettingsService::onDownloadSourceAnswered().
    virtual void setDownloadSource(const QString& source) = 0;
    virtual bool openUserDirectory() = 0;
};

// Settings' part of Basecamp's API: what only Basecamp holds for the Settings
// screens. Basecamp's own Settings page reads it as `backend.settings`.
class SettingsService : public QObject {
    Q_OBJECT

    Q_PROPERTY(QString buildVersion READ buildVersion CONSTANT)
    Q_PROPERTY(bool portableBuild READ portableBuild CONSTANT)
    // A portable build its developer made (never published).
    Q_PROPERTY(bool devPortableBuild READ devPortableBuild CONSTANT)
    // A package under a name Logos's catalogue holds installs only if Logos
    // signed it (every build Logos publishes).
    Q_PROPERTY(bool reservesCatalogNames READ reservesCatalogNames CONSTANT)
    Q_PROPERTY(QVariantList buildCommits READ buildCommits CONSTANT)
    Q_PROPERTY(QString userDirectory READ userDirectory CONSTANT)
    Q_PROPERTY(bool repositoryManagement READ repositoryManagement CONSTANT)
    // Basecamp's own plumbing: never loaded or unloaded from Settings.
    Q_PROPERTY(QStringList protectedModules READ protectedModules CONSTANT)
    // The Qt base, so the shell needn't name ModuleInstanceModel. The models
    // stay; their rows change, and appsChanged / modulesChanged say so.
    Q_PROPERTY(QAbstractItemModel* apps READ apps CONSTANT)
    Q_PROPERTY(QAbstractItemModel* modules READ modules CONSTANT)
    // A refresh of either list is under way.
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString downloadSource READ downloadSource NOTIFY downloadSourceChanged)
    // The downloader's answer to the last setDownloadSource; accepted until one comes.
    Q_PROPERTY(bool downloadSourceAccepted READ downloadSourceAccepted NOTIFY downloadSourceAnswered)
    Q_PROPERTY(QString downloadSourceError READ downloadSourceError NOTIFY downloadSourceAnswered)

public:
    struct Facts {
        QString buildVersion;
        bool portableBuild = false;
        bool devPortableBuild = false;
        bool reservesCatalogNames = true;
        QVariantList buildCommits;
        QString userDirectory;
        bool repositoryManagement = true;
    };

    SettingsService(Facts facts, std::unique_ptr<SettingsHost> host, QObject* parent = nullptr);
    ~SettingsService() override;

    QString buildVersion() const { return m_facts.buildVersion; }
    bool portableBuild() const { return m_facts.portableBuild; }
    bool devPortableBuild() const { return m_facts.devPortableBuild; }
    bool reservesCatalogNames() const { return m_facts.reservesCatalogNames; }
    QVariantList buildCommits() const { return m_facts.buildCommits; }
    QString userDirectory() const { return m_facts.userDirectory; }
    bool repositoryManagement() const { return m_facts.repositoryManagement; }
    QStringList protectedModules() const;
    QAbstractItemModel* apps() const;
    QAbstractItemModel* modules() const;
    bool loading() const { return m_loadingCount > 0; }
    QString downloadSource() const;
    bool downloadSourceAccepted() const { return m_downloadSourceAccepted; }
    QString downloadSourceError() const { return m_downloadSourceError; }

    // Each action answers whether Basecamp took it.
    // Shows the user directory in the system file manager.
    Q_INVOKABLE bool openUserDirectory();
    Q_INVOKABLE bool loadApp(const QString& name);
    Q_INVOKABLE bool unloadApp(const QString& name);
    Q_INVOKABLE bool refreshApps();
    // Refused for protectedModules and app backends.
    Q_INVOKABLE bool loadModule(const QString& name);
    Q_INVOKABLE bool unloadModule(const QString& name);
    Q_INVOKABLE bool refreshModules();
    Q_INVOKABLE bool refreshDownloadSource();
    Q_INVOKABLE bool setDownloadSource(const QString& source);

    // Basecamp tells it what changed. Not slots: nothing in QML may call them.
    void onAppsChanged();
    void onModulesChanged();
    void onDownloadSourceAnswered(bool accepted, const QString& error);

signals:
    void appsChanged();
    void modulesChanged();
    void loadingChanged();
    void downloadSourceChanged();
    // Carries nothing: events reach every module (docs/roles-and-contracts.md, rule 5).
    void downloadSourceAnswered();

private:
    bool mayLoadOrUnload(const QString& name) const;
    void beginLoading();
    void endLoading();

    const Facts m_facts;
    const std::unique_ptr<SettingsHost> m_host;
    ModuleInstanceModel* m_apps;
    ModuleInstanceModel* m_modules;
    int m_loadingCount = 0;
    bool m_appsRefreshPending = false;
    bool m_downloadSourceAccepted = true;
    QString m_downloadSourceError;
};

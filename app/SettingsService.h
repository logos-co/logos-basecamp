#pragma once

#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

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

    // Each answer comes back as SettingsService::onRepositoryAnswered().
    virtual QVariantList repositories() const = 0;
    virtual bool repositoriesLoading() const = 0;
    virtual void refreshRepositories() = 0;
    virtual void refreshCatalogs() = 0;
    virtual void addRepository(const QString& url) = 0;
    virtual void removeRepository(const QString& url) = 0;
    virtual void setRepositoryEnabled(const QString& url, bool enabled) = 0;
    // A failure comes back as SettingsService::onTrustedPublisherChangeFailed().
    virtual QVariantList trustedPublishers() const = 0;
    virtual QStringList installedFromPublisher(const QString& did) const = 0;
    virtual void refreshTrustedPublishers() = 0;
    virtual void removeTrustedPublisher(const QString& keyName) = 0;
    // JSON, as the core module answers.
    virtual QString moduleMethods(const QString& name) = 0;
    virtual QString moduleEvents(const QString& name) = 0;
    virtual QString callModuleMethod(const QString& name, const QString& method,
                                     const QString& parametersJson, const QString& argsJson) = 0;
    // The shell the next start loads (ShellStart), and saving another.
    virtual QString chosenShell() const = 0;
    virtual bool chooseShell(const QString& id) = 0;
    // The intent chooser's remembered choices (#612), and taking them back:
    // each answers whether a rule went. A change comes back as
    // SettingsService::onIntentChoicesChanged().
    virtual QVariantList intentChoices() const = 0;
    // How many a restart changes: revoked, replaced or new, and not in the file so.
    virtual int intentChoicesUnsaved() const = 0;
    virtual bool revokeIntentChoice(const QString& intent, const QString& requester) = 0;
    virtual bool revokeAllIntentChoices() = 0;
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
    // The package repositories and trusted publishers; empty, and every
    // action on them refused, where repositoryManagement is false.
    Q_PROPERTY(QVariantList repositories READ repositories NOTIFY repositoriesChanged)
    Q_PROPERTY(bool repositoriesLoading READ repositoriesLoading NOTIFY repositoriesLoadingChanged)
    // The downloader's answer to the last repository operation: "list",
    // "refresh", "add", "remove" or "setEnabled", and the repository's URL.
    Q_PROPERTY(QString repositoryOperation READ repositoryOperation NOTIFY repositoryAnswered)
    Q_PROPERTY(QString repositoryUrl READ repositoryUrl NOTIFY repositoryAnswered)
    Q_PROPERTY(bool repositoryAccepted READ repositoryAccepted NOTIFY repositoryAnswered)
    Q_PROPERTY(QString repositoryError READ repositoryError NOTIFY repositoryAnswered)
    Q_PROPERTY(QVariantList trustedPublishers READ trustedPublishers NOTIFY trustedPublishersChanged)
    // Why the last change to the trusted publishers failed.
    Q_PROPERTY(QString trustedPublisherChangeError READ trustedPublisherChangeError
                   NOTIFY trustedPublisherChangeFailed)
    // The shells this Basecamp ships ({id, name}), the one running, and the
    // one the next start loads. A choice applies at the next start.
    Q_PROPERTY(QVariantList shells READ shells CONSTANT)
    Q_PROPERTY(QString runningShell READ runningShell CONSTANT)
    Q_PROPERTY(QString chosenShell READ chosenShell NOTIFY chosenShellChanged)
    // { id, reason: "unfinished" | "failed", error } when this start
    // loaded Legacy instead of the chosen shell (ShellStart); empty otherwise.
    Q_PROPERTY(QVariantMap shellSetAside READ shellSetAside CONSTANT)
    // What the intent chooser was told to remember (#612), newest first:
    // { intent, requester ("*" for any app), requesterName, provider,
    // providerName, createdAt }, the names as the person knows the apps.
    Q_PROPERTY(QVariantList intentChoices READ intentChoices NOTIFY intentChoicesChanged)
    // How many choices a restart changes, because that couldn't be saved: one
    // revoked comes back, a new one is gone, a replaced one is the old one
    // again. 0 once a save works.
    Q_PROPERTY(int intentChoicesUnsaved READ intentChoicesUnsaved NOTIFY intentChoicesChanged)

public:
    struct Facts {
        QString buildVersion;
        bool portableBuild = false;
        bool devPortableBuild = false;
        bool reservesCatalogNames = true;
        QVariantList buildCommits;
        QString userDirectory;
        bool repositoryManagement = true;
        QVariantList shells;
        QString runningShell;
        QVariantMap shellSetAside;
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
    QVariantList repositories() const;
    bool repositoriesLoading() const;
    QString repositoryOperation() const { return m_repositoryOperation; }
    QString repositoryUrl() const { return m_repositoryUrl; }
    bool repositoryAccepted() const { return m_repositoryAccepted; }
    QString repositoryError() const { return m_repositoryError; }
    QVariantList trustedPublishers() const;
    QString trustedPublisherChangeError() const { return m_trustedPublisherChangeError; }
    QVariantList shells() const { return m_facts.shells; }
    QString runningShell() const { return m_facts.runningShell; }
    QString chosenShell() const;
    QVariantMap shellSetAside() const { return m_facts.shellSetAside; }
    QVariantList intentChoices() const;
    int intentChoicesUnsaved() const;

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
    Q_INVOKABLE bool refreshRepositories();
    // Fetches every enabled repository's catalogue again.
    Q_INVOKABLE bool refreshCatalogs();
    Q_INVOKABLE bool addRepository(const QString& url);
    Q_INVOKABLE bool removeRepository(const QString& url);
    Q_INVOKABLE bool setRepositoryEnabled(const QString& url, bool enabled);
    Q_INVOKABLE bool refreshTrustedPublishers();
    Q_INVOKABLE bool removeTrustedPublisher(const QString& keyName);
    // The installed packages the publisher `did` signed.
    Q_INVOKABLE QStringList installedFromPublisher(const QString& did) const;
    // The Module Inspector's Interface screen: a core module's methods and
    // events, and a call to one of its methods, each as JSON.
    Q_INVOKABLE QString moduleMethods(const QString& name);
    Q_INVOKABLE QString moduleEvents(const QString& name);
    Q_INVOKABLE QString callModuleMethod(const QString& name, const QString& method,
                                         const QString& parametersJson, const QString& argsJson);
    // Refused for a shell this Basecamp doesn't ship.
    Q_INVOKABLE bool chooseShell(const QString& id);
    // The chooser asks again for this intent and requester ("*": any app).
    // Refused when nothing was remembered for them.
    Q_INVOKABLE bool revokeIntentChoice(const QString& intent, const QString& requester);
    // The chooser asks again for everything. Refused when nothing was
    // remembered, and nothing is left in the profile to take out.
    Q_INVOKABLE bool revokeAllIntentChoices();

    // Basecamp tells it what changed. Not slots: nothing in QML may call them.
    void onAppsChanged();
    void onModulesChanged();
    void onDownloadSourceAnswered(bool accepted, const QString& error);
    void onRepositoryAnswered(const QString& operation, const QString& url, bool accepted,
                              const QString& error);
    void onTrustedPublisherChangeFailed(const QString& error);
    void onIntentChoicesChanged();

signals:
    void appsChanged();
    void modulesChanged();
    void loadingChanged();
    void downloadSourceChanged();
    // Carries nothing: events reach every module (docs/roles-and-contracts.md, rule 5).
    void downloadSourceAnswered();
    void repositoriesChanged();
    void repositoriesLoadingChanged();
    void repositoryAnswered();
    void trustedPublishersChanged();
    void trustedPublisherChangeFailed();
    void chosenShellChanged();
    void intentChoicesChanged();

private:
    bool mayLoadOrUnload(const QString& name) const;
    bool managesRepositories(const char* action) const;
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
    QString m_repositoryOperation;
    QString m_repositoryUrl;
    bool m_repositoryAccepted = true;
    QString m_repositoryError;
    QString m_trustedPublisherChangeError;
};

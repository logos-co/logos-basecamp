#include "SettingsService.h"

#include "ModuleInstanceModel.h"

#include <QDebug>
#include <QTimer>

#include <algorithm>

SettingsService::SettingsService(Facts facts, std::unique_ptr<SettingsHost> host, QObject* parent)
    : QObject(parent)
    , m_facts(std::move(facts))
    , m_host(std::move(host))
    , m_apps(new ModuleInstanceModel(this))
    , m_modules(new ModuleInstanceModel(this))
{
}

SettingsService::~SettingsService() = default;

QStringList SettingsService::protectedModules() const
{
    return {QStringLiteral("package_manager"), QStringLiteral("package_downloader"),
            QStringLiteral("capability_module"), QStringLiteral("intents_module")};
}

QAbstractItemModel* SettingsService::apps() const { return m_apps; }
QAbstractItemModel* SettingsService::modules() const { return m_modules; }
QString SettingsService::downloadSource() const { return m_host->downloadSource(); }
QString SettingsService::chosenShell() const { return m_host->chosenShell(); }

bool SettingsService::openUserDirectory() { return m_host->openUserDirectory(); }

bool SettingsService::loadApp(const QString& name)
{
    m_host->loadApp(name);
    return true;
}

bool SettingsService::unloadApp(const QString& name)
{
    m_host->unloadApp(name);
    return true;
}

bool SettingsService::loadModule(const QString& name)
{
    if (!mayLoadOrUnload(name)) return false;
    m_host->loadModule(name);
    return true;
}

bool SettingsService::unloadModule(const QString& name)
{
    if (!mayLoadOrUnload(name)) return false;
    m_host->unloadModule(name);
    return true;
}

bool SettingsService::refreshDownloadSource()
{
    m_host->refreshDownloadSource();
    return true;
}

bool SettingsService::setDownloadSource(const QString& source)
{
    m_host->setDownloadSource(source);
    return true;
}

QVariantList SettingsService::repositories() const
{ return m_facts.repositoryManagement ? m_host->repositories() : QVariantList(); }
bool SettingsService::repositoriesLoading() const
{ return m_facts.repositoryManagement && m_host->repositoriesLoading(); }
QVariantList SettingsService::trustedPublishers() const
{ return m_facts.repositoryManagement ? m_host->trustedPublishers() : QVariantList(); }

QStringList SettingsService::installedFromPublisher(const QString& did) const
{ return m_facts.repositoryManagement ? m_host->installedFromPublisher(did) : QStringList(); }

bool SettingsService::refreshRepositories()
{
    if (!managesRepositories("refreshRepositories")) return false;
    m_host->refreshRepositories();
    return true;
}

bool SettingsService::refreshCatalogs()
{
    if (!managesRepositories("refreshCatalogs")) return false;
    m_host->refreshCatalogs();
    return true;
}

bool SettingsService::addRepository(const QString& url)
{
    if (!managesRepositories("addRepository")) return false;
    m_host->addRepository(url);
    return true;
}

bool SettingsService::removeRepository(const QString& url)
{
    if (!managesRepositories("removeRepository")) return false;
    m_host->removeRepository(url);
    return true;
}

bool SettingsService::setRepositoryEnabled(const QString& url, bool enabled)
{
    if (!managesRepositories("setRepositoryEnabled")) return false;
    m_host->setRepositoryEnabled(url, enabled);
    return true;
}

bool SettingsService::refreshTrustedPublishers()
{
    if (!managesRepositories("refreshTrustedPublishers")) return false;
    m_host->refreshTrustedPublishers();
    return true;
}

bool SettingsService::removeTrustedPublisher(const QString& keyName)
{
    if (!managesRepositories("removeTrustedPublisher")) return false;
    m_host->removeTrustedPublisher(keyName);
    return true;
}

QString SettingsService::moduleMethods(const QString& name) { return m_host->moduleMethods(name); }
QString SettingsService::moduleEvents(const QString& name) { return m_host->moduleEvents(name); }
QString SettingsService::callModuleMethod(const QString& name, const QString& method,
                                          const QString& parametersJson, const QString& argsJson)
{ return m_host->callModuleMethod(name, method, parametersJson, argsJson); }

// Loading until the apps come back; a second refresh meanwhile shares the wait.
bool SettingsService::refreshApps()
{
    if (!m_appsRefreshPending) {
        beginLoading();
        m_appsRefreshPending = true;
    }
    m_host->refreshApps();
    return true;
}

bool SettingsService::refreshModules()
{
    beginLoading();
    m_host->refreshModules();
    QTimer::singleShot(0, this, [this]() { endLoading(); });
    return true;
}

void SettingsService::onAppsChanged()
{
    m_apps->replaceRows(m_host->apps());
    emit appsChanged();
    if (!m_appsRefreshPending) return;
    m_appsRefreshPending = false;
    endLoading();
}

void SettingsService::onModulesChanged()
{
    m_modules->replaceRows(m_host->coreModules());
    emit modulesChanged();
}

void SettingsService::onDownloadSourceAnswered(bool accepted, const QString& error)
{
    m_downloadSourceAccepted = accepted;
    m_downloadSourceError = accepted ? QString() : error;
    emit downloadSourceAnswered();
}

void SettingsService::onRepositoryAnswered(const QString& operation, const QString& url,
                                           bool accepted, const QString& error)
{
    m_repositoryOperation = operation;
    m_repositoryUrl = url;
    m_repositoryAccepted = accepted;
    m_repositoryError = accepted ? QString() : error;
    emit repositoryAnswered();
}

void SettingsService::onTrustedPublisherChangeFailed(const QString& error)
{
    m_trustedPublisherChangeError = error;
    emit trustedPublisherChangeFailed();
}

bool SettingsService::chooseShell(const QString& id)
{
    const bool shipped = std::any_of(m_facts.shells.cbegin(), m_facts.shells.cend(),
                                     [&id](const QVariant& shell) {
        return shell.toMap().value(QStringLiteral("id")).toString() == id;
    });
    if (!shipped) {
        qWarning() << "SettingsService: refused to choose shell" << id << "- this Basecamp doesn't ship it";
        return false;
    }
    // Saved even when it is the shell the next start loads already: the
    // default, which nobody chose, falls back sooner when picked (two strikes
    // become one) and stays when the default changes (S4.6).
    const QString before = chosenShell();
    if (!m_host->chooseShell(id)) return false;
    if (chosenShell() != before) emit chosenShellChanged();
    return true;
}

QVariantList SettingsService::intentChoices() const { return m_host->intentChoices(); }
bool SettingsService::intentChoicesSaveFailed() const { return m_host->intentChoicesSaveFailed(); }

bool SettingsService::revokeIntentChoice(const QString& intent, const QString& requester)
{
    if (intent.isEmpty() || requester.isEmpty()) return false;
    return m_host->revokeIntentChoice(intent, requester);
}

bool SettingsService::revokeAllIntentChoices() { return m_host->revokeAllIntentChoices(); }

void SettingsService::onIntentChoicesChanged() { emit intentChoicesChanged(); }

bool SettingsService::managesRepositories(const char* action) const
{
    if (m_facts.repositoryManagement) return true;
    qWarning() << "SettingsService: refused" << action << "- this Basecamp manages no repositories";
    return false;
}

// An app's backend comes and goes with its app.
bool SettingsService::mayLoadOrUnload(const QString& name) const
{
    if (!protectedModules().contains(name) && !m_host->isAppBackend(name)) return true;
    qWarning() << "SettingsService: refused to load or unload" << name;
    return false;
}

void SettingsService::beginLoading()
{
    if (++m_loadingCount == 1) emit loadingChanged();
}

void SettingsService::endLoading()
{
    if (m_loadingCount <= 0) return;
    if (--m_loadingCount == 0) emit loadingChanged();
}

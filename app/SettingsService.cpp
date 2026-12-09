#include "SettingsService.h"

#include "ModuleInstanceModel.h"

#include <QDebug>
#include <QTimer>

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

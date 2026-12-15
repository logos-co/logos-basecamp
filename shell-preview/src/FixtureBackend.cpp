#include "FixtureBackend.h"

#include <QDebug>
#include <QJsonArray>

FixtureSettings::FixtureSettings(const QJsonObject& fixture, QObject* parent)
    : QObject(parent)
    , m_fixture(fixture)
    , m_apps(moduleInstanceRoleNames(), this)
    , m_modules(moduleInstanceRoleNames(), this)
{
    m_apps.setRows(m_fixture.value("uiModules").toArray().toVariantList());
    m_modules.setRows(m_fixture.value("coreModules").toArray().toVariantList());
}

QString FixtureSettings::buildVersion() const { return m_fixture.value("buildVersion").toString(); }
bool FixtureSettings::portableBuild() const { return m_fixture.value("isPortableBuild").toBool(); }
bool FixtureSettings::devPortableBuild() const { return m_fixture.value("isDevPortableBuild").toBool(); }
bool FixtureSettings::reservesCatalogNames() const { return m_fixture.value("reservesCatalogNames").toBool(); }
QVariantList FixtureSettings::buildCommits() const { return m_fixture.value("buildCommits").toArray().toVariantList(); }
QString FixtureSettings::userDirectory() const { return m_fixture.value("userDirectory").toString(); }
QAbstractItemModel* FixtureSettings::apps() const { return const_cast<FixtureListModel*>(&m_apps); }
QAbstractItemModel* FixtureSettings::modules() const { return const_cast<FixtureListModel*>(&m_modules); }
bool FixtureSettings::loading() const { return m_fixture.value("modulesLoading").toBool(); }
QString FixtureSettings::downloadSource() const { return m_fixture.value("downloadSource").toString(QStringLiteral("any")); }
QVariantList FixtureSettings::repositories() const { return m_fixture.value("repositories").toArray().toVariantList(); }
bool FixtureSettings::repositoriesLoading() const { return m_fixture.value("repositoriesLoading").toBool(); }
QVariantList FixtureSettings::trustedPublishers() const { return m_fixture.value("trustedPublishers").toArray().toVariantList(); }

QStringList FixtureSettings::protectedModules() const
{
    return {QStringLiteral("package_manager"), QStringLiteral("package_downloader"),
            QStringLiteral("capability_module"), QStringLiteral("intents_module")};
}

bool FixtureSettings::openUserDirectory()
{
    qInfo() << "FixtureSettings: openUserDirectory — fixture build, no effect";
    return false;
}

// Actions: logged, not taken.
bool FixtureSettings::loadApp(const QString& name) { return noEffect("loadApp", name); }
bool FixtureSettings::unloadApp(const QString& name) { return noEffect("unloadApp", name); }
bool FixtureSettings::refreshApps() { return noEffect("refreshApps"); }
bool FixtureSettings::loadModule(const QString& name) { return noEffect("loadModule", name); }
bool FixtureSettings::unloadModule(const QString& name) { return noEffect("unloadModule", name); }
bool FixtureSettings::refreshModules() { return noEffect("refreshModules"); }
bool FixtureSettings::refreshDownloadSource() { return noEffect("refreshDownloadSource"); }
bool FixtureSettings::setDownloadSource(const QString& source) { return noEffect("setDownloadSource", source); }
bool FixtureSettings::refreshRepositories() { return noEffect("refreshRepositories"); }
bool FixtureSettings::refreshCatalogs() { return noEffect("refreshCatalogs"); }
bool FixtureSettings::addRepository(const QString& url) { return noEffect("addRepository", url); }
bool FixtureSettings::removeRepository(const QString& url) { return noEffect("removeRepository", url); }
bool FixtureSettings::setRepositoryEnabled(const QString& url, bool) { return noEffect("setRepositoryEnabled", url); }
bool FixtureSettings::refreshTrustedPublishers() { return noEffect("refreshTrustedPublishers"); }
bool FixtureSettings::removeTrustedPublisher(const QString& keyName) { return noEffect("removeTrustedPublisher", keyName); }
QStringList FixtureSettings::installedFromPublisher(const QString&) const { return {}; }
QString FixtureSettings::moduleMethods(const QString& name) { noEffect("moduleMethods", name); return {}; }
QString FixtureSettings::moduleEvents(const QString& name) { noEffect("moduleEvents", name); return {}; }
QString FixtureSettings::callModuleMethod(const QString& name, const QString& method,
                                          const QString&, const QString&)
{ noEffect("callModuleMethod", name + QLatin1Char('.') + method); return {}; }

bool FixtureSettings::noEffect(const char* action, const QString& argument)
{
    qInfo() << "FixtureSettings:" << action << argument << "— fixture build, no effect";
    return false;
}

FixtureBackend::FixtureBackend(const QJsonObject& fixture, QObject* parent)
    : QObject(parent)
    , m_fixture(fixture)
    , m_apps(appsRoleNames(), this)
    , m_settings(fixture, this)
{
    m_apps.setRows(m_fixture.value("apps").toArray().toVariantList());
}

int FixtureBackend::currentActiveSectionIndex() const { return m_sectionIndex; }
QAbstractItemModel* FixtureBackend::appsModel() const { return const_cast<FixtureListModel*>(&m_apps); }
QObject* FixtureBackend::settings() const { return const_cast<FixtureSettings*>(&m_settings); }
QVariantList FixtureBackend::launcherApps() const { return m_fixture.value("launcherApps").toArray().toVariantList(); }
QString FixtureBackend::currentVisibleApp() const { return m_currentVisibleApp; }
QStringList FixtureBackend::loadingModules() const { QStringList o; for (const auto& v : m_fixture.value("loadingModules").toArray()) o << v.toString(); return o; }
QString FixtureBackend::buildVersion() const { return m_fixture.value("buildVersion").toString(); }
bool FixtureBackend::isPortableBuild() const { return m_fixture.value("isPortableBuild").toBool(); }
bool FixtureBackend::isDevPortableBuild() const { return m_fixture.value("isDevPortableBuild").toBool(); }
bool FixtureBackend::isMockBackend() const { return m_fixture.value("isMockBackend").toBool(); }
bool FixtureBackend::appsLoading() const { return m_fixture.value("appsLoading").toBool(); }

QString FixtureBackend::displayNameFor(const QString& moduleName) const
{
    for (const auto& v : m_fixture.value("apps").toArray()) {
        const auto o = v.toObject();
        if (o.value("name").toString() == moduleName)
            return o.value("displayName").toString();
    }
    return moduleName;
}

void FixtureBackend::confirmUnloadCascade(const QString& moduleName)
{
    Q_UNUSED(moduleName);
    qInfo() << "FixtureBackend: confirmUnloadCascade — fixture build, no effect";
}

void FixtureBackend::confirmUninstallCascade(const QString& moduleName)
{
    Q_UNUSED(moduleName);
    qInfo() << "FixtureBackend: confirmUninstallCascade — fixture build, no effect";
}

void FixtureBackend::confirmUninstallMultiCascade(const QStringList& moduleNames)
{
    Q_UNUSED(moduleNames);
    qInfo() << "FixtureBackend: confirmUninstallMultiCascade — fixture build, no effect";
}

void FixtureBackend::cancelMultiUninstall(const QStringList& moduleNames)
{
    Q_UNUSED(moduleNames);
    qInfo() << "FixtureBackend: cancelMultiUninstall — fixture build, no effect";
}

void FixtureBackend::cancelPendingAction(const QString& moduleName)
{
    Q_UNUSED(moduleName);
    qInfo() << "FixtureBackend: cancelPendingAction — fixture build, no effect";
}

void FixtureBackend::confirmInstallGate(const QString& name)
{
    Q_UNUSED(name);
    qInfo() << "FixtureBackend: confirmInstallGate — fixture build, no effect";
}

void FixtureBackend::cancelInstallGate(const QString& name)
{
    Q_UNUSED(name);
    qInfo() << "FixtureBackend: cancelInstallGate — fixture build, no effect";
}

void FixtureBackend::openApp(const QString& name, const QString& repositoryUrl, bool allowFastLaunch)
{
    Q_UNUSED(name); Q_UNUSED(repositoryUrl); Q_UNUSED(allowFastLaunch);
    qInfo() << "FixtureBackend: openApp — fixture build, no effect";
}

// The fixture's catalog is loaded from the start.
void FixtureBackend::requestCatalog() {}

void FixtureBackend::setCurrentVisibleApp(const QString& name)
{
    if (m_currentVisibleApp == name) return;
    m_currentVisibleApp = name;
    emit currentVisibleAppChanged();
}

void FixtureBackend::setCurrentActiveSectionIndex(int index)
{
    if (m_sectionIndex == index) return;
    m_sectionIndex = index;
    emit currentActiveSectionIndexChanged();
}

void FixtureBackend::onAppLauncherClicked(const QString& appName)
{
    Q_UNUSED(appName);
    qInfo() << "FixtureBackend: onAppLauncherClicked — fixture build, no effect";
}


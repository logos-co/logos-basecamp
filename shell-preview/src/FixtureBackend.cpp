#include "FixtureBackend.h"

#include <QDebug>
#include <QJsonArray>
#include <QSortFilterProxyModel>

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
QVariantList FixtureSettings::intentChoices() const { return m_fixture.value("intentChoices").toArray().toVariantList(); }
bool FixtureSettings::revokeIntentChoice(const QString& intent, const QString&) { return noEffect("revokeIntentChoice", intent); }
bool FixtureSettings::revokeAllIntentChoices() { return noEffect("revokeAllIntentChoices"); }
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

namespace {

// The catalogue's rows of one type whose name, display name or description
// holds the query.
class FixtureSearch : public QSortFilterProxyModel {
public:
    FixtureSearch(QString query, QString type) : m_query(std::move(query)), m_type(std::move(type)) {}

protected:
    bool filterAcceptsRow(int row, const QModelIndex& parent) const override
    {
        const QModelIndex index = sourceModel()->index(row, 0, parent);
        auto text = [&](int role) { return sourceModel()->data(index, role).toString(); };
        if (text(AppsModelRoles::TypeRole) != m_type || text(AppsModelRoles::NameRole) == "main_ui")
            return false;
        for (int role : {AppsModelRoles::NameRole, AppsModelRoles::DisplayNameRole,
                         AppsModelRoles::DescriptionRole})
            if (text(role).contains(m_query, Qt::CaseInsensitive)) return true;
        return false;
    }

private:
    const QString m_query;
    const QString m_type;
};

} // namespace

FixtureHome::FixtureHome(const QJsonObject& fixture, QAbstractItemModel* catalog,
                         FixtureFrame* frame, QObject* parent)
    : QObject(parent)
    , m_fixture(fixture)
    , m_catalog(catalog)
    , m_frame(frame)
{
}

bool FixtureHome::catalogAvailable() const { return m_fixture.value("packageCatalog").toBool(true); }
bool FixtureHome::catalogLoading() const { return m_fixture.value("appsLoading").toBool(); }
QVariantList FixtureHome::installedApps() const { return m_fixture.value("launcherApps").toArray().toVariantList(); }
QVariantList FixtureHome::recentApps() const { return m_fixture.value("recentApps").toArray().toVariantList(); }
QVariantList FixtureHome::recentlyClosedApps() const
{ return m_fixture.value("recentlyClosedApps").toArray().toVariantList(); }

QAbstractItemModel* FixtureHome::search(const QString& query, const QString& kind) const
{
    const QString type = kind == "app" ? QStringLiteral("ui_qml")
                       : kind == "package" ? QStringLiteral("core") : QString();
    if (type.isEmpty()) return nullptr;
    auto* results = new FixtureSearch(query.trimmed(), type);
    results->setSourceModel(m_catalog);
    return results;
}

// The fixture's catalog is loaded from the start.
bool FixtureHome::refreshCatalog() { return true; }
bool FixtureHome::openApp(const QString& name, const QString&) { return noEffect("openApp", name); }
bool FixtureHome::reopenApp(const QString& name) { return noEffect("reopenApp", name); }
bool FixtureHome::showPackage(const QString& name, const QString&) { return noEffect("showPackage", name); }
bool FixtureHome::installPackage(const QString& name, const QString&) { return noEffect("installPackage", name); }

// The sections stand in for App Manager and Package Manager, as in Basecamp.
bool FixtureHome::discoverApps()
{
    return m_frame->go(QStringLiteral("app_manager"));
}

bool FixtureHome::managePackages()
{
    return m_frame->go(QStringLiteral("package_manager"));
}

bool FixtureHome::showAllResults(const QString& kind, const QString&)
{
    if (kind == "app") return discoverApps();
    if (kind == "package") return managePackages();
    return false;
}

bool FixtureHome::noEffect(const char* action, const QString& argument)
{
    qInfo() << "FixtureHome:" << action << argument << "— fixture build, no effect";
    return false;
}

FixtureFrame::FixtureFrame(const QJsonObject& fixture, QObject* parent)
    : QObject(parent)
    , m_fixture(fixture)
    , m_apps({{Qt::UserRole + 1, "name"}, {Qt::UserRole + 2, "title"},
              {Qt::UserRole + 3, "section"}, {Qt::UserRole + 4, "stopped"}}, this)
{
}

QString FixtureFrame::front() const { return m_fixture.value("currentVisibleApp").toString(); }
QVariantList FixtureFrame::launcherApps() const { return m_fixture.value("launcherApps").toArray().toVariantList(); }
QStringList FixtureFrame::loadingApps() const { QStringList o; for (const auto& v : m_fixture.value("loadingModules").toArray()) o << v.toString(); return o; }
QString FixtureFrame::sectionApp(const QString&) const { return {}; }

QStringList FixtureFrame::sections() const
{
    return {QStringLiteral("workspace"), QStringLiteral("app_manager"),
            QStringLiteral("package_manager"), QStringLiteral("settings")};
}

QVariantMap FixtureFrame::build() const
{
    const QString kind = m_fixture.value("isDevPortableBuild").toBool() ? QStringLiteral("devPortable")
                       : m_fixture.value("isPortableBuild").toBool()   ? QStringLiteral("portable")
                                                                       : QStringLiteral("dev");
    return {{QStringLiteral("version"), m_fixture.value("buildVersion").toString()},
            {QStringLiteral("kind"), kind},
            {QStringLiteral("standalone"), false},
            {QStringLiteral("mocked"), m_fixture.value("isMockBackend").toBool()}};
}

bool FixtureFrame::open(const QString& name)
{
    qInfo() << "FixtureFrame: open" << name << "— no plugin loading in the preview host";
    return false;
}

bool FixtureFrame::close(const QString&) { return false; }
bool FixtureFrame::reopen(const QString&) { return false; }

// Only the frame's home: no app is open.
bool FixtureFrame::bringToFront(const QString& name) { return name.isEmpty(); }

bool FixtureFrame::go(const QString& section)
{
    if (!sections().contains(section)) return false;
    if (section != m_section) {
        m_section = section;
        emit sectionChanged();
    }
    return true;
}

FixtureBackend::FixtureBackend(const QJsonObject& fixture, QObject* parent)
    : QObject(parent)
    , m_fixture(fixture)
    , m_apps(appsRoleNames(), this)
    , m_settings(fixture, this)
    , m_home(fixture, &m_apps, &m_frame, this)
    , m_frame(fixture, this)
{
    m_apps.setRows(m_fixture.value("apps").toArray().toVariantList());
}

QAbstractItemModel* FixtureBackend::appsModel() const { return const_cast<FixtureListModel*>(&m_apps); }
QObject* FixtureBackend::settings() const { return const_cast<FixtureSettings*>(&m_settings); }
QObject* FixtureBackend::home() const { return const_cast<FixtureHome*>(&m_home); }
QObject* FixtureBackend::frame() const { return const_cast<FixtureFrame*>(&m_frame); }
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


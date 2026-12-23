#include "HomeService.h"

#include "AppsFilterProxy.h"

#include <QVariantMap>

#include <QDebug>

namespace {

// The catalog's type for a kind of result; "" for none.
QString typeOf(const QString& kind)
{
    if (kind == QLatin1String("app")) return QStringLiteral("ui_qml");
    if (kind == QLatin1String("package")) return QStringLiteral("core");
    return {};
}

} // namespace

HomeService::HomeService(bool catalogAvailable, std::unique_ptr<HomeHost> host, QObject* parent)
    : QObject(parent)
    , m_catalogAvailable(catalogAvailable)
    , m_host(std::move(host))
{
}

HomeService::~HomeService() = default;

bool HomeService::catalogLoading() const { return m_host->catalogLoading(); }
QAbstractItemModel* HomeService::catalog() const { return m_host->catalog(); }
QVariantList HomeService::installedApps() const { return m_host->installedApps(); }
QVariantList HomeService::recentApps() const { return m_host->recentApps(); }
QVariantList HomeService::recentlyClosedApps() const { return m_host->recentlyClosedApps(); }

QAbstractItemModel* HomeService::search(const QString& query, const QString& kind) const
{
    const QString type = typeOf(kind);
    if (type.isEmpty()) {
        qWarning() << "HomeService: no search for kind" << kind;
        return nullptr;
    }
    auto* results = new AppsFilterProxy;
    results->setSourceModel(m_host->catalog());
    results->setTypeFilter(type);
    results->setExcludeMainUi(true);
    // Running apps rank first: as they are now, before the query is set.
    QStringList running;
    for (const QVariant& app : m_host->installedApps()) {
        const QVariantMap row = app.toMap();
        if (row.value(QStringLiteral("isLoaded")).toBool())
            running << row.value(QStringLiteral("name")).toString();
    }
    results->setRunningNames(running);
    results->setSearchText(query.trimmed());
    return results;
}

bool HomeService::refreshCatalog()
{
    if (!m_catalogAvailable) return false;
    m_host->refreshCatalog();
    return true;
}

bool HomeService::openApp(const QString& name, const QString& repositoryUrl)
{
    if (name.isEmpty()) return false;
    m_host->openApp(name, repositoryUrl);
    return true;
}

bool HomeService::reopenApp(const QString& name)
{
    if (name.isEmpty()) return false;
    m_host->reopenApp(name);
    return true;
}

bool HomeService::showPackage(const QString& name, const QString& repositoryUrl)
{
    if (name.isEmpty()) return false;
    m_host->showPackage(name, repositoryUrl);
    return true;
}

bool HomeService::installPackage(const QString& name, const QString& repositoryUrl)
{
    if (name.isEmpty()) return false;
    m_host->installPackage(name, repositoryUrl);
    return true;
}

bool HomeService::discoverApps()
{
    return m_host->showApps({});
}

bool HomeService::managePackages()
{
    return m_host->showPackages();
}

bool HomeService::showAllResults(const QString& kind, const QString& query)
{
    if (kind == QLatin1String("app")) return m_host->showApps(query.trimmed());
    if (kind == QLatin1String("package")) return m_host->showPackages();
    return false;
}

#pragma once

#include <QAbstractItemModel>
#include <QObject>
#include <QString>
#include <QVariantList>

#include <memory>

// What Home's service asks of the rest of Basecamp. MainUIBackend implements
// it over its managers; the unit test with a fake.
class HomeHost {
public:
    virtual ~HomeHost() = default;

    // Every app and package, installed and the catalogue's (AppsModel). It
    // outlives the service.
    virtual QAbstractItemModel* catalog() const = 0;
    virtual bool catalogLoading() const = 0;
    virtual QVariantList installedApps() const = 0;
    virtual QVariantList recentApps() const = 0;
    virtual QVariantList recentlyClosedApps() const = 0;
    virtual void refreshCatalog() = 0;
    // Launches it when installed; App Manager shows it when not.
    virtual void openApp(const QString& name, const QString& repositoryUrl) = 0;
    virtual void reopenApp(const QString& name) = 0;
    // From the repository its tile came from, when there is one.
    virtual void showPackage(const QString& name, const QString& repositoryUrl) = 0;
    virtual void installPackage(const QString& name, const QString& repositoryUrl) = 0;
    // App Manager, searching for `query` when there is one. Each answers
    // whether this Basecamp has the section (standalone mode may not).
    virtual bool showApps(const QString& query) = 0;
    virtual bool showPackages() = 0;
};

// Home's part of Basecamp's API: what a shell's home screen needs (Legacy's
// Welcome tab, a New tab page). The shell reads it as `backend.home`, and
// what the page asks for goes through it, so each shell's home works the same.
class HomeService : public QObject {
    Q_OBJECT

    Q_PROPERTY(bool catalogAvailable READ catalogAvailable CONSTANT)
    Q_PROPERTY(bool catalogLoading READ catalogLoading NOTIFY catalogLoadingChanged)
    // The Qt base, so the shell needn't name AppsModel. Read-only.
    Q_PROPERTY(QAbstractItemModel* catalog READ catalog CONSTANT)
    // The launcher's rows: name, displayName, iconPath, isLoaded, …
    Q_PROPERTY(QVariantList installedApps READ installedApps NOTIFY installedAppsChanged)
    Q_PROPERTY(QVariantList recentApps READ recentApps NOTIFY recentAppsChanged)
    Q_PROPERTY(QVariantList recentlyClosedApps READ recentlyClosedApps NOTIFY recentlyClosedAppsChanged)

public:
    HomeService(bool catalogAvailable, std::unique_ptr<HomeHost> host, QObject* parent = nullptr);
    ~HomeService() override;

    bool catalogAvailable() const { return m_catalogAvailable; }
    bool catalogLoading() const;
    QAbstractItemModel* catalog() const;
    QVariantList installedApps() const;
    QVariantList recentApps() const;
    QVariantList recentlyClosedApps() const;

    // A new model of the catalog's rows of `kind` ("app" or "package") that
    // match `query`, in AppsFilterProxy's order (running apps first, then
    // installed, as they are at this call); null for another kind. Its
    // rows follow the catalog, so an install shows on them. It has no parent:
    // the caller owns it, and QML collects it once nothing refers to it.
    Q_INVOKABLE QAbstractItemModel* search(const QString& query, const QString& kind) const;

    // Each action answers whether Basecamp took it.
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
    const bool m_catalogAvailable;
    const std::unique_ptr<HomeHost> m_host;
};

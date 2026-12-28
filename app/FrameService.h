#pragma once

#include "OpenAppsStore.h"
#include "ShellSections.h"

#include <QAbstractListModel>
#include <QList>
#include <QObject>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <functional>
#include <memory>

// What the frame's service asks of the rest of Basecamp. MainUIBackend
// implements it over UIPluginManager; the unit test with a fake.
class FrameHost {
public:
    virtual ~FrameHost() = default;

    virtual QVariantList launcherApps() const = 0;
    virtual QStringList loadingApps() const = 0;
    // Falls back to `name`.
    virtual QString displayNameFor(const QString& name) const = 0;
    // The ShellSection `name` is shown as here, or -1: it goes in the workspace.
    virtual int sectionOf(const QString& name) const = 0;
    // At once; the service waits a turn before it asks.
    virtual void load(const QString& name) = 0;
    // Basecamp asks first if other apps run on it.
    virtual void unload(const QString& name) = 0;
    virtual void restart(const QString& name) = 0;
    // Opened again while it runs: a recent app.
    virtual void reopened(const QString& name) = 0;
    // Once the installed apps are known, at once if they are: until then a
    // load waits, and a later one replaces it.
    virtual void whenAppsKnown(std::function<void()> then) = 0;
};

// The open apps, one row each, in the order they opened (one reopened at
// start in its old place): FrameService's `apps`. Rows are only added and
// removed, never moved or reset.
class FrameApps : public QAbstractListModel
{
    Q_OBJECT

public:
    enum Role {
        NameRole = Qt::UserRole + 1,
        TitleRole,
        // "workspace", or the section it is shown as (ShellSection::nameOf).
        SectionRole,
        // Its backend stopped; reopening it comes as a new row.
        StoppedRole,
    };

    struct App {
        QString name;
        QString title;
        int section = ShellSection::Workspace;
        bool stopped = false;
    };

    using QAbstractListModel::QAbstractListModel;

    int rowCount(const QModelIndex& parent = {}) const override;
    QVariant data(const QModelIndex& index, int role) const override;
    QHash<int, QByteArray> roleNames() const override;

    // Null if it isn't open.
    const App* find(const QString& name) const;
    QStringList stopped() const;
    // The workspace's, in their rows' order.
    QStringList inWorkspace() const;
    QStringList names() const;

    // At `row`, or last.
    void add(const App& app, int row = -1);
    // False if it wasn't open.
    bool remove(const QString& name);
    // False if it isn't open, or stopped already.
    bool setStopped(const QString& name);

private:
    int rowOf(const QString& name) const;

    QList<App> m_apps;
};

// The frame's part of Basecamp's API (basecamp.api.frame.v1): the open apps,
// the one in front and the section shown, and Basecamp's rules for changing
// them. The shell reads it as `backend.frame` and draws it; how it looks is
// the shell's, what happens is Basecamp's, so each shell's frame behaves the
// same. contracts/basecamp_api_frame.lidl.
class FrameService : public QObject {
    Q_OBJECT

    // The Qt base, so the shell needn't name FrameApps. Read-only.
    Q_PROPERTY(QAbstractItemModel* apps READ apps CONSTANT)
    Q_PROPERTY(QString front READ front NOTIFY frontChanged)
    Q_PROPERTY(QString section READ section NOTIFY sectionChanged)
    Q_PROPERTY(QStringList sections READ sections CONSTANT)
    Q_PROPERTY(QVariantList launcherApps READ launcherApps NOTIFY launcherAppsChanged)
    Q_PROPERTY(QStringList loadingApps READ loadingApps NOTIFY loadingAppsChanged)
    Q_PROPERTY(QStringList stoppedApps READ stoppedApps NOTIFY stoppedAppsChanged)
    Q_PROPERTY(QVariantMap build READ build CONSTANT)

public:
    // `sections`: the ShellSections offered, in order. `build`: version,
    // kind, standalone, mocked.
    FrameService(QList<int> sections, QVariantMap build, std::unique_ptr<FrameHost> host,
                 QObject* parent = nullptr);
    ~FrameService() override;

    QAbstractItemModel* apps() const;
    QString front() const { return m_front; }
    QString section() const { return ShellSection::nameOf(m_section); }
    QStringList sections() const;
    QVariantList launcherApps() const;
    QStringList loadingApps() const;
    QStringList stoppedApps() const;
    QVariantMap build() const { return m_build; }
    Q_INVOKABLE QString sectionApp(const QString& section) const;

    // Each answers whether Basecamp took it.
    Q_INVOKABLE bool open(const QString& name);
    Q_INVOKABLE bool close(const QString& name);
    Q_INVOKABLE bool reopen(const QString& name);
    Q_INVOKABLE bool bringToFront(const QString& name);
    Q_INVOKABLE bool go(const QString& section);
    // Reopens the workspace apps open when Basecamp last quit, in their order,
    // once the installed apps are known: a shell turns it on by asking, once a
    // start. They come without taking the front or the section; the one in
    // front at the quit is in front again unless another app is by then.
    // Refused where Basecamp keeps none (standalone mode, another instance),
    // asked again, or after a start that reopened them and ended within 15 s
    // of their coming, which Basecamp forgets whether asked or not.
    Q_INVOKABLE bool restoreApps();

    // ── Basecamp's own, not the API's ──────────────────────────────────────
    bool goTo(int section);
    bool isOpen(const QString& name) const;
    // Its view arrived; a new view of an open app replaces it.
    void appOpened(const QString& name);
    // Its row goes, its view once this returns; the app in front stays, as a
    // new view of it may follow.
    void appGoing(const QString& name);
    // appGoing, and it is no longer in front.
    void appClosed(const QString& name);
    void appStopped(const QString& name);
    // Its load failed, was refused or was replaced (utils/AppNotComing.h). If
    // it was on its way to the front, what was in front before comes back, if
    // still open; if it is the app of the section shown and not asked for
    // again, the workspace shows.
    void appFailed(const QString& name);
    // An open app shown wherever it is: its section, or the workspace with it
    // in front.
    void present(const QString& name);
    // The app this start opens first (standalone mode's): its section, or in
    // front once it arrives. Nothing if it neither opened nor is on its way.
    void startWith(const QString& name);
    // On screen now: a section app while its section is shown, a workspace
    // app while it is in front and the workspace shown.
    bool isOnScreen(const QString& name) const;
    // Keeps the open apps in `store` from now on, for restoreApps; what it
    // held, the last start left.
    void keepOpenApps(std::unique_ptr<OpenAppsStore> store);
    // Quitting: the apps closing now stay what was open.
    void stopKeepingOpenApps();
    // How long after the apps reopened a start counts as good; tests shorten it.
    void setReopenSettleMs(int ms) { m_reopenSettleMs = ms; }

signals:
    void frontChanged();
    void sectionChanged();
    void launcherAppsChanged();
    void loadingAppsChanged();
    void stoppedAppsChanged();

private:
    QString sectionAppOf(int section) const;
    // After the call that asked has returned: a click's view may go with it.
    // Loading from then on; asked again meanwhile, once.
    void load(const QString& name);
    bool isLoading(const QString& name) const;
    bool isOnItsWay(const QString& name) const;
    void setFront(const QString& name);
    // In front on its way, remembering what it is in front of.
    void waitFor(const QString& name);
    // Announced even if it is in front already: the frame's own word of what
    // it shows may come a turn late.
    void announceFront(const QString& name);
    void reopenLastQuit();
    // Came or didn't: once all have, the one in front last comes back.
    void reopenEnded(const QString& name);
    void keepOpenAppsNow();
    bool lastQuitFrontIsOpen() const;
    // Where `name` goes among `names` to keep the last quit's order.
    int keptPlace(const QStringList& names, const QString& name) const;

    const QList<int> m_sections;
    const QVariantMap m_build;
    const std::unique_ptr<FrameHost> m_host;
    FrameApps* const m_apps;
    QString m_front;
    // In front before the app on its way, for if it doesn't come.
    QString m_behind;
    // Asked to load, not asked of the host yet.
    QStringList m_asked;
    int m_section = ShellSection::Workspace;

    // The apps open at the last quit (OpenAppsStore), as this start found them.
    std::unique_ptr<OpenAppsStore> m_kept;
    OpenAppsStore::Apps m_lastQuit;
    bool m_lastStartUnfinished = false;
    bool m_restoreAsked = false;
    bool m_quitting = false;
    // Asked back and not come yet, kept in their places meanwhile; loaded
    // once the installed apps are known (m_reopenStarted).
    QStringList m_reopening;
    bool m_reopenStarted = false;
    // In front, on its way, when they came, with none open behind it: if it
    // doesn't come before the front moves, the one in front at the last
    // quit takes the front.
    QString m_fallsBackToLastQuit;
    int m_reopenSettleMs = 15000;
};

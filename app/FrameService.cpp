#include "FrameService.h"

#include "DefaultApps.h"

#include <QDebug>
#include <QMetaObject>
#include <QPointer>
#include <QSet>
#include <QTimer>

// ── FrameApps ───────────────────────────────────────────────────────────────

int FrameApps::rowCount(const QModelIndex& parent) const
{
    return parent.isValid() ? 0 : int(m_apps.size());
}

QVariant FrameApps::data(const QModelIndex& index, int role) const
{
    if (!checkIndex(index, CheckIndexOption::IndexIsValid | CheckIndexOption::ParentIsInvalid))
        return {};
    const App& app = m_apps.at(index.row());
    switch (role) {
    case Qt::DisplayRole:
    case TitleRole: return app.title;
    case NameRole: return app.name;
    case SectionRole: return ShellSection::nameOf(app.section);
    case StoppedRole: return app.stopped;
    }
    return {};
}

QHash<int, QByteArray> FrameApps::roleNames() const
{
    return {{NameRole, "name"}, {TitleRole, "title"},
            {SectionRole, "section"}, {StoppedRole, "stopped"}};
}

int FrameApps::rowOf(const QString& name) const
{
    for (int row = 0; row < m_apps.size(); ++row) {
        if (m_apps.at(row).name == name) return row;
    }
    return -1;
}

const FrameApps::App* FrameApps::find(const QString& name) const
{
    const int row = rowOf(name);
    return row < 0 ? nullptr : &m_apps.at(row);
}

QStringList FrameApps::stopped() const
{
    QStringList names;
    for (const App& app : m_apps) {
        if (app.stopped) names << app.name;
    }
    return names;
}

QStringList FrameApps::inWorkspace() const
{
    QStringList names;
    for (const App& app : m_apps)
        if (app.section == ShellSection::Workspace) names << app.name;
    return names;
}

QStringList FrameApps::names() const
{
    QStringList names;
    for (const App& app : m_apps) names << app.name;
    return names;
}

void FrameApps::add(const App& app, int row)
{
    if (row < 0 || row > m_apps.size()) row = int(m_apps.size());
    beginInsertRows({}, row, row);
    m_apps.insert(row, app);
    endInsertRows();
}

bool FrameApps::remove(const QString& name)
{
    const int row = rowOf(name);
    if (row < 0) return false;
    beginRemoveRows({}, row, row);
    m_apps.removeAt(row);
    endRemoveRows();
    return true;
}

bool FrameApps::setStopped(const QString& name)
{
    const int row = rowOf(name);
    if (row < 0 || m_apps.at(row).stopped) return false;
    m_apps[row].stopped = true;
    emit dataChanged(index(row), index(row), {StoppedRole});
    return true;
}

// ── FrameService ────────────────────────────────────────────────────────────

FrameService::FrameService(QList<int> sections, QVariantMap build,
                           std::unique_ptr<FrameHost> host, QObject* parent)
    : QObject(parent)
    , m_sections(std::move(sections))
    , m_build(std::move(build))
    , m_host(std::move(host))
    , m_apps(new FrameApps(this))
{
    // Kept as they change, for a shell that reopens them at the next start.
    connect(m_apps, &QAbstractItemModel::rowsInserted, this, &FrameService::keepOpenAppsNow);
    connect(m_apps, &QAbstractItemModel::rowsRemoved, this, &FrameService::keepOpenAppsNow);
    connect(this, &FrameService::frontChanged, this, &FrameService::keepOpenAppsNow);
}

FrameService::~FrameService() = default;

QAbstractItemModel* FrameService::apps() const { return m_apps; }
QVariantList FrameService::launcherApps() const { return m_host->launcherApps(); }
QStringList FrameService::loadingApps() const
{
    QStringList names = m_host->loadingApps();
    for (const QString& name : m_asked) {
        if (!names.contains(name)) names << name;
    }
    return names;
}
QStringList FrameService::stoppedApps() const { return m_apps->stopped(); }

QStringList FrameService::sections() const
{
    QStringList names;
    for (const int section : m_sections) names << ShellSection::nameOf(section);
    return names;
}

QString FrameService::sectionAppOf(int section) const
{
    const auto* app = logos::defaultapps::appInSection(section);
    return app && m_sections.contains(section) && m_host->sectionOf(app->app) == section
        ? app->app : QString();
}

QString FrameService::sectionApp(const QString& section) const
{
    return sectionAppOf(ShellSection::fromName(section));
}

bool FrameService::isOpen(const QString& name) const
{
    return m_apps->find(name) != nullptr;
}

bool FrameService::open(const QString& name)
{
    if (name.isEmpty()) return false;
    if (const int section = m_host->sectionOf(name); section >= 0) return goTo(section);
    if (isOpen(name)) {
        present(name);
        m_host->reopened(name);
        return true;
    }
    // On its way: in front once it arrives.
    waitFor(name);
    load(name);
    return true;
}

bool FrameService::close(const QString& name)
{
    const FrameApps::App* app = m_apps->find(name);
    // A section's app is part of Basecamp: reopened, never closed.
    if (!app || app->section != ShellSection::Workspace) return false;
    m_host->unload(name);
    return true;
}

bool FrameService::reopen(const QString& name)
{
    if (!isOpen(name)) return false;
    m_host->restart(name);
    return true;
}

bool FrameService::bringToFront(const QString& name)
{
    if (name.isEmpty()) {
        // The person's home over an app shown (the one in front, or the one
        // behind an app on its way): the one in front at the last quit
        // doesn't come back over it. Otherwise the frame only follows.
        const bool fromAnApp = isOpen(m_front) || (isOnItsWay(m_front) && isOpen(m_behind));
        if (!m_reopening.isEmpty() && fromAnApp) m_lastQuit.front.clear();
        // The frame shows its home as another app goes, maybe a turn later;
        // an app on its way comes to the front once it arrives all the same,
        // and the home again if it doesn't.
        if (isOnItsWay(m_front)) {
            m_behind.clear();
            return false;
        }
    } else {
        const FrameApps::App* app = m_apps->find(name);
        if (!app || app->section != ShellSection::Workspace) return false;
    }
    setFront(name);
    return true;
}

bool FrameService::go(const QString& section)
{
    return goTo(ShellSection::fromName(section));
}

bool FrameService::goTo(int section)
{
    if (!m_sections.contains(section)) return false;
    // A section's app starts the first time it is shown, and again once it
    // closed or failed to.
    const QString app = sectionAppOf(section);
    if (!app.isEmpty() && !isOpen(app) && !isLoading(app)) load(app);
    if (section != m_section) {
        m_section = section;
        emit sectionChanged();
    }
    return true;
}

void FrameService::load(const QString& name)
{
    if (m_asked.contains(name)) return;
    m_asked << name;
    emit loadingAppsChanged();
    QMetaObject::invokeMethod(this, [this, name]() {
        m_asked.removeOne(name);
        m_host->load(name);
        emit loadingAppsChanged();
    }, Qt::QueuedConnection);
}

bool FrameService::isLoading(const QString& name) const
{
    return m_asked.contains(name) || m_host->loadingApps().contains(name);
}

void FrameService::waitFor(const QString& name)
{
    if (!isOnItsWay(m_front)) m_behind = m_front;
    setFront(name);
}

void FrameService::setFront(const QString& name)
{
    if (name != m_fallsBackToLastQuit) m_fallsBackToLastQuit.clear();
    if (name == m_front) return;
    m_front = name;
    emit frontChanged();
}

void FrameService::announceFront(const QString& name)
{
    if (name != m_fallsBackToLastQuit) m_fallsBackToLastQuit.clear();
    m_front = name;
    emit frontChanged();
}

void FrameService::appOpened(const QString& name)
{
    if (name.isEmpty()) return;
    if (name == m_fallsBackToLastQuit) m_fallsBackToLastQuit.clear();
    appGoing(name);
    const int section = m_host->sectionOf(name);
    const QString title = m_host->displayNameFor(name);
    // One back from the last quit takes its place among the others.
    const bool back = m_reopening.contains(name);
    m_apps->add({name, title.isEmpty() ? name : title,
                 section >= 0 ? section : int(ShellSection::Workspace), false},
                back ? keptPlace(m_apps->names(), name) : -1);
    if (section >= 0) return;
    // A new app shows, in the workspace, in front; one back from the last
    // quit only if asked for meanwhile.
    if (!back || name == m_front) {
        goTo(ShellSection::Workspace);
        announceFront(name);
    }
    reopenEnded(name);
}

void FrameService::appGoing(const QString& name)
{
    const FrameApps::App* app = m_apps->find(name);
    if (!app) return;
    const bool wasStopped = app->stopped;
    m_apps->remove(name);
    if (wasStopped) emit stoppedAppsChanged();
}

void FrameService::appClosed(const QString& name)
{
    appGoing(name);
    if (m_front == name) setFront({});
}

void FrameService::appStopped(const QString& name)
{
    if (!isOpen(name)) {
        qWarning() << "FrameService: no open app" << name << "to show stopped";
        return;
    }
    if (m_apps->setStopped(name)) emit stoppedAppsChanged();
}

void FrameService::appFailed(const QString& name)
{
    // It came after all.
    if (name.isEmpty() || isOpen(name)) return;
    // The section shown waits for its app: the workspace instead, or its page
    // waits for nothing. Shown again, the section starts its app again.
    if (name == sectionAppOf(m_section) && !isLoading(name)) goTo(ShellSection::Workspace);
    // Unless the person moved on, what was in front before comes back.
    if (name == m_front) {
        QString back = isOpen(m_behind) ? m_behind : QString();
        if (back.isEmpty() && name == m_fallsBackToLastQuit && lastQuitFrontIsOpen())
            back = m_lastQuit.front;
        setFront(back);
    }
    // Before the reopen starts, one replaced at start is still to reopen.
    if (m_reopenStarted) reopenEnded(name);
}

void FrameService::present(const QString& name)
{
    const FrameApps::App* app = m_apps->find(name);
    if (!app) return;
    if (app->section != ShellSection::Workspace) {
        goTo(app->section);
        return;
    }
    // The workspace first, or the app comes to the front behind whatever the
    // person is looking at.
    goTo(ShellSection::Workspace);
    announceFront(name);
}

void FrameService::startWith(const QString& name)
{
    // A load refused at once (missing dependencies) said so already.
    if (name.isEmpty() || (!isOpen(name) && !isLoading(name))) return;
    if (const int section = m_host->sectionOf(name); section >= 0)
        goTo(section);
    else
        waitFor(name);
}

bool FrameService::isOnItsWay(const QString& name) const
{
    return !name.isEmpty() && !isOpen(name) && isLoading(name);
}

bool FrameService::isOnScreen(const QString& name) const
{
    if (name.isEmpty()) return false;
    // A section's app is on screen with its section, whichever app is in front.
    if (const int section = m_host->sectionOf(name); section >= 0) return m_section == section;
    return m_front == name && m_section == ShellSection::Workspace;
}

// ── The apps open at the last quit ──────────────────────────────────────────

void FrameService::keepOpenApps(std::unique_ptr<OpenAppsStore> store)
{
    m_kept = std::move(store);
    if (!m_kept) return;
    m_lastQuit = m_kept->apps();
    // The last start reopened them and didn't get far, a crash most likely:
    // forgotten now, or a start whose shell doesn't ask clears the mark and
    // the next one reopens them again.
    if (m_kept->reopening()) {
        qWarning().noquote() << "FrameService: not reopening" << m_lastQuit.names.join(", ")
                             << "- the start that last reopened them didn't get"
                             << m_reopenSettleMs / 1000 << "s in";
        m_lastStartUnfinished = true;
        m_lastQuit = {};
        keepOpenAppsNow();
        m_kept->setReopening(false);
    }
}

void FrameService::stopKeepingOpenApps()
{
    // What is open now, even if nothing changed this session.
    keepOpenAppsNow();
    m_quitting = true;
    // A quit isn't a crash, however soon.
    if (m_kept) m_kept->setReopening(false);
}

bool FrameService::restoreApps()
{
    if (!m_kept || m_restoreAsked || m_lastStartUnfinished) return false;
    m_restoreAsked = true;
    // Kept as they were until they come: a quit meanwhile leaves them to reopen.
    for (const QString& name : std::as_const(m_lastQuit.names))
        if (!isOpen(name)) m_reopening << name;
    keepOpenAppsNow();
    m_host->whenAppsKnown([self = QPointer<FrameService>(this)]() {
        if (self) QMetaObject::invokeMethod(self, &FrameService::reopenLastQuit, Qt::QueuedConnection);
    });
    return true;
}

void FrameService::reopenLastQuit()
{
    if (m_quitting) return;
    QSet<QString> startable;
    for (const QVariant& row : m_host->launcherApps()) {
        const QVariantMap app = row.toMap();
        if (!app.value(QStringLiteral("hasMissingDeps")).toBool())
            startable << app.value(QStringLiteral("name")).toString();
    }
    // Uninstalled or unable to start meanwhile, or a section's app now.
    m_reopening.removeIf([&](const QString& name) {
        return !startable.contains(name) || m_host->sectionOf(name) >= 0;
    });
    m_reopenStarted = true;
    keepOpenAppsNow();
    if (m_reopening.isEmpty()) return;
    // Without the mark, one that brings Basecamp down would come back at
    // every start.
    if (!m_kept->setReopening(true)) {
        qWarning().noquote() << "FrameService: not reopening" << m_reopening.join(", ")
                             << "- couldn't mark the start reopening them";
        m_reopening.clear();
        return;
    }
    // Not through open(): they come without taking the front.
    const QStringList names = m_reopening;
    for (const QString& name : names)
        if (!isLoading(name)) load(name);
}

void FrameService::reopenEnded(const QString& name)
{
    if (!m_reopening.removeOne(name) || !m_reopenStarted || !m_reopening.isEmpty() || m_quitting)
        return;
    // Unless the person or a link put another app in front meanwhile; shown
    // once the workspace is.
    if (m_front.isEmpty() && lastQuitFrontIsOpen()) setFront(m_lastQuit.front);
    else if (isOnItsWay(m_front) && !isOpen(m_behind)) m_fallsBackToLastQuit = m_front;
    keepOpenAppsNow();
    QTimer::singleShot(m_reopenSettleMs, this, [this]() {
        if (!m_quitting) m_kept->setReopening(false);
    });
}

void FrameService::keepOpenAppsNow()
{
    if (!m_kept || m_quitting) return;
    QStringList names = m_apps->inWorkspace();
    for (const QString& name : std::as_const(m_reopening))
        if (!names.contains(name)) names.insert(keptPlace(names, name), name);
    // While they come, the one in front at the quit, unless another is now.
    QString front = names.contains(m_front) ? m_front : QString();
    if (front.isEmpty() && !m_reopening.isEmpty() && names.contains(m_lastQuit.front))
        front = m_lastQuit.front;
    m_kept->setApps({names, front});
}

bool FrameService::lastQuitFrontIsOpen() const
{
    // In the workspace: a section's app now is never in front.
    return m_apps->inWorkspace().contains(m_lastQuit.front);
}

int FrameService::keptPlace(const QStringList& names, const QString& name) const
{
    // Before the first one kept after it.
    const qsizetype at = m_lastQuit.names.indexOf(name);
    for (int i = 0; i < names.size(); ++i)
        if (m_lastQuit.names.indexOf(names.at(i)) > at) return i;
    return int(names.size());
}

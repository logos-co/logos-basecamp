#include "FrameService.h"

#include "DefaultApps.h"

#include <QDebug>
#include <QMetaObject>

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

void FrameApps::add(const App& app)
{
    const int row = int(m_apps.size());
    beginInsertRows({}, row, row);
    m_apps.append(app);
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
    if (name == m_front) return;
    m_front = name;
    emit frontChanged();
}

void FrameService::announceFront(const QString& name)
{
    m_front = name;
    emit frontChanged();
}

void FrameService::appOpened(const QString& name)
{
    if (name.isEmpty()) return;
    appGoing(name);
    const int section = m_host->sectionOf(name);
    const QString title = m_host->displayNameFor(name);
    m_apps->add({name, title.isEmpty() ? name : title,
                 section >= 0 ? section : int(ShellSection::Workspace), false});
    if (section >= 0) return;
    // A new app shows, in the workspace, in front.
    goTo(ShellSection::Workspace);
    announceFront(name);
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
    if (name == m_front) setFront(isOpen(m_behind) ? m_behind : QString());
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

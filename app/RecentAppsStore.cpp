#include "RecentAppsStore.h"

#include <QDir>
#include <QFileInfo>
#include <QDebug>
#include <QSettings>

namespace {
constexpr auto kNameKey = "name";

bool hasName(const QList<RecentAppsStore::Entry>& entries, const QString& name)
{
    for (const auto& e : entries) {
        if (e.name == name) return true;
    }
    return false;
}
}

const RecentAppsStore::Format RecentAppsStore::kRecentlyClosed{QStringLiteral("recentlyClosed"),
                                                                QStringLiteral("closedAt")};
const RecentAppsStore::Format RecentAppsStore::kRecentApps{QStringLiteral("recentApps"),
                                                           QStringLiteral("at")};

RecentAppsStore::RecentAppsStore(QString filePath, Format format)
    : m_path(std::move(filePath))
    , m_format(std::move(format))
{
    load();
}

QStringList RecentAppsStore::names() const
{
    QStringList out;
    out.reserve(m_entries.size());
    for (const auto& e : m_entries) {
        out.append(e.name);
    }
    return out;
}

void RecentAppsStore::load()
{
    QSettings settings(m_path, QSettings::IniFormat);
    const int count = settings.beginReadArray(m_format.list);
    for (int i = 0; i < count; ++i) {
        settings.setArrayIndex(i);
        const QString name = settings.value(kNameKey).toString();
        // Skip blanks and duplicates rather than letting a hand-edited file
        // produce a nameless tile or the same app twice.
        if (name.isEmpty() || hasName(m_entries, name)) {
            continue;
        }
        m_entries.append({name,
                          QDateTime::fromString(settings.value(m_format.time).toString(),
                                                Qt::ISODate)});
    }
    settings.endArray();

    while (m_entries.size() > kMaxEntries) {
        m_entries.removeLast();
    }
}

void RecentAppsStore::save() const
{
    // QSettings will not create missing parent directories, and fails silently
    // if they are absent — on a first run nothing else may have made the dir yet.
    QDir().mkpath(QFileInfo(m_path).absolutePath());

    QSettings settings(m_path, QSettings::IniFormat);
    // remove() first: beginWriteArray leaves stale higher indices behind when
    // the list shrinks, which would resurrect forgotten apps on the next load.
    settings.remove(m_format.list);
    settings.beginWriteArray(m_format.list, m_entries.size());
    for (int i = 0; i < m_entries.size(); ++i) {
        settings.setArrayIndex(i);
        settings.setValue(kNameKey, m_entries.at(i).name);
        settings.setValue(m_format.time, m_entries.at(i).at.toString(Qt::ISODate));
    }
    settings.endArray();

    // QSettings reports write failures only through status() — otherwise a
    // read-only or full data dir looks identical to an empty list,
    // which is expensive to diagnose from the UI end.
    settings.sync();
    if (settings.status() != QSettings::NoError) {
        qWarning() << "RecentAppsStore: failed to write" << m_path
                   << "status:" << settings.status();
    }
}

void RecentAppsStore::record(const QStringList& names)
{
    const QDateTime now = QDateTime::currentDateTimeUtc();
    bool changed = false;
    // Last first, so the first ends up frontmost.
    for (auto it = names.crbegin(); it != names.crend(); ++it) {
        const QString& name = *it;
        if (name.isEmpty()) continue;
        m_entries.removeIf([&name](const Entry& e) { return e.name == name; });
        m_entries.prepend({name, now});
        changed = true;
    }
    if (!changed) return;
    while (m_entries.size() > kMaxEntries) {
        m_entries.removeLast();
    }
    save();
}

bool RecentAppsStore::forget(const QStringList& names)
{
    if (m_entries.removeIf([&names](const Entry& e) { return names.contains(e.name); }) == 0)
        return false;
    save();
    return true;
}

InstalledAppsWatch::Change InstalledAppsWatch::read(const QStringList& installed)
{
    const QSet<QString> now(installed.cbegin(), installed.cend());
    Change change;
    if (m_last) {
        for (const QString& name : installed)
            if (!m_last->contains(name) && !change.installed.contains(name))
                change.installed << name;
        for (const QString& name : *m_last)
            if (!now.contains(name)) change.uninstalled << name;
        change.uninstalled.sort();
    }
    m_last = now;
    return change;
}

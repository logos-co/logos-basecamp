#pragma once

#include <QDateTime>
#include <QList>
#include <QSet>
#include <QString>
#include <QStringList>

#include <optional>

// A list of UI apps, most recent first, persisted across restarts: the apps
// closed (Recently Closed), and the apps opened or installed (Home's recent
// apps). Each list is its own file, in its own format.
//
// Only the app's name and when it moved to the front are stored. Display name
// and icon are deliberately NOT persisted: they are re-resolved from live
// plugin metadata at read time, so a renamed or upgraded app never renders
// from a stale cached label or a dead icon URL.
//
// The time is carried so a future age-based cap or "closed 2 days ago" label
// needs no format migration.
//
// The files live under LogosBasecampPaths::baseDirectory(), which already
// applies the portable/dev split and honours --user-dir — so dev and portable
// builds on one machine never share a list, and tests get an isolated one.
class RecentAppsStore {
public:
    // Entries beyond this are dropped on write. The welcome page shows fewer.
    static constexpr int kMaxEntries = 10;

    // The keys of a list's file.
    struct Format {
        QString list;
        QString time;
    };
    // recently-closed.ini, as it has always been written.
    static const Format kRecentlyClosed;
    static const Format kRecentApps;

    struct Entry {
        QString   name;
        QDateTime at;
    };

    RecentAppsStore(QString filePath, Format format);

    // Moves name to the front, de-duplicating an earlier entry for the app.
    void record(const QString& name);

    // Drops name entirely — used on uninstall, so a later reinstall does not
    // resurrect it as recent.
    void forget(const QString& name);

    // Most recent first. Callers must still filter against what is installed.
    QStringList names() const;

    const QList<Entry>& entries() const { return m_entries; }

private:
    void load();
    void save() const;

    QString      m_path;
    Format       m_format;
    QList<Entry> m_entries;
};

// Which apps each full read of the installed apps adds since the last read,
// for the recent apps' "installed". The first read only sets where it starts:
// what was there at launch wasn't just installed.
class InstalledAppsWatch {
public:
    QStringList newlyInstalled(const QStringList& installed);

private:
    std::optional<QSet<QString>> m_last;
};

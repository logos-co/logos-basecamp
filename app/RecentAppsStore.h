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

    // Moves each of names to the front, the first frontmost, de-duplicating
    // earlier entries. One write for them all.
    void record(const QStringList& names);
    void record(const QString& name) { record(QStringList{name}); }

    // Drops each of names entirely: an uninstalled app, so a later reinstall
    // does not resurrect it as recent. One write, and only if one was there;
    // answers whether one was.
    bool forget(const QStringList& names);
    bool forget(const QString& name) { return forget(QStringList{name}); }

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

// What each full read of the installed apps changed since the last: the apps
// installed (recent, as installed) and those uninstalled (their history goes).
// The first read only sets where it starts: what was there at launch wasn't
// just installed. Hand it whole reads only: a partial one reads as removals.
class InstalledAppsWatch {
public:
    struct Change {
        QStringList installed;
        QStringList uninstalled;
    };
    Change read(const QStringList& installed);

private:
    std::optional<QSet<QString>> m_last;
};

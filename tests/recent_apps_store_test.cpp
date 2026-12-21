// srcdeps: RecentAppsStore.cpp
//
// Unit tests for the persisted lists of apps, most recent first (app/
// RecentAppsStore.{h,cpp}): the welcome page's Recently Closed, and Home's
// recent apps (opened or installed). Most use Recently Closed's.
//
// Persistence is the whole point, so most of these construct a SECOND store
// over the same file rather than reading back from the first: that is what an
// app restart actually does, and an in-memory-only regression would pass any
// test that trusted the original instance.
//
// Two behaviours here are load-bearing and easy to regress:
//   * a shrinking list must not leave stale entries behind — QSettings'
//     beginWriteArray keeps higher indices unless the array is removed first,
//     which would resurrect a forgotten app on the next load;
//   * re-closing an app must move it, not duplicate it.
//
// Run: nix build .#unit-tests -L

#include "../app/RecentAppsStore.h"

#include <QtTest/QtTest>
#include <QTemporaryDir>

class RecentAppsStoreTest : public QObject {
    Q_OBJECT

private:
    QTemporaryDir m_dir;

    QString path() const { return m_dir.filePath("recently-closed.ini"); }

    // What a fresh process would see: a new store over the same file.
    QStringList afterRestart() const
    {
        return RecentAppsStore(path(), RecentAppsStore::kRecentlyClosed).names();
    }

private slots:
    void init()
    {
        QVERIFY(m_dir.isValid());
        QFile::remove(path());
    }

    void emptyWhenNothingClosed()
    {
        QVERIFY(RecentAppsStore(path(), RecentAppsStore::kRecentlyClosed).names().isEmpty());
    }

    void recordsAndPersists()
    {
        { RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed); s.record("blockchain"); }
        QCOMPARE(afterRestart(), QStringList{"blockchain"});
    }

    void mostRecentFirst()
    {
        RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
        s.record("storage_ui");
        s.record("blockchain");
        QCOMPARE(s.names(), (QStringList{"blockchain", "storage_ui"}));
    }

    // Re-closing moves the entry rather than adding a second copy.
    void reclosingDeduplicates()
    {
        RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
        s.record("blockchain");
        s.record("storage_ui");
        s.record("blockchain");
        QCOMPARE(s.names(), (QStringList{"blockchain", "storage_ui"}));
    }

    void orderSurvivesRestart()
    {
        {
            RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
            s.record("storage_ui");
            s.record("blockchain");
        }
        QCOMPARE(afterRestart(), (QStringList{"blockchain", "storage_ui"}));
    }

    // Uninstall drops the entry so a later reinstall does not resurrect it.
    void forgetRemovesAndPersists()
    {
        {
            RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
            s.record("storage_ui");
            s.record("blockchain");
            s.forget("storage_ui");
            QCOMPARE(s.names(), QStringList{"blockchain"});
        }
        QCOMPARE(afterRestart(), QStringList{"blockchain"});
    }

    // The shrink case: without remove() before beginWriteArray, the dropped
    // entry survives at its old index and reappears on load.
    void forgettingEveryEntryLeavesNothingBehind()
    {
        {
            RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
            s.record("a");
            s.record("b");
            s.forget("a");
            s.forget("b");
        }
        QVERIFY(afterRestart().isEmpty());
    }

    void forgetIsQuietWhenAbsent()
    {
        RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
        s.record("blockchain");
        s.forget("never_closed");
        QCOMPARE(s.names(), QStringList{"blockchain"});
    }

    void emptyNameIsIgnored()
    {
        RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
        s.record(QString());
        QVERIFY(s.names().isEmpty());
    }

    void capsAtMaxEntriesEvictingOldest()
    {
        RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
        for (int i = 0; i < RecentAppsStore::kMaxEntries + 5; ++i)
            s.record(QStringLiteral("app%1").arg(i));

        const QStringList names = s.names();
        QCOMPARE(names.size(), RecentAppsStore::kMaxEntries);
        // Newest kept, oldest evicted.
        QCOMPARE(names.first(),
                 QStringLiteral("app%1").arg(RecentAppsStore::kMaxEntries + 4));
        QVERIFY(!names.contains("app0"));
    }

    void timeIsRecordedPerEntry()
    {
        RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
        s.record("blockchain");
        QCOMPARE(s.entries().size(), 1);
        QVERIFY(s.entries().first().at.isValid());
    }

    // Recently Closed's file reads as it was written before there were two
    // lists: its keys, and the time each was closed.
    void recentlyClosedKeepsItsFormat()
    {
        const QDateTime closed = QDateTime::fromString("2026-12-01T10:00:00Z", Qt::ISODate);
        {
            QSettings out(path(), QSettings::IniFormat);
            out.beginWriteArray("recentlyClosed", 1);
            out.setArrayIndex(0);
            out.setValue("name", "blockchain");
            out.setValue("closedAt", closed.toString(Qt::ISODate));
            out.endArray();
        }
        {
            RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
            QCOMPARE(s.names(), QStringList{"blockchain"});
            QCOMPARE(s.entries().first().at, closed);
            s.record("storage_ui");
        }
        QSettings in(path(), QSettings::IniFormat);
        QCOMPARE(in.beginReadArray("recentlyClosed"), 2);
        in.setArrayIndex(1);
        QCOMPARE(in.value("name").toString(), QStringLiteral("blockchain"));
        QCOMPARE(in.value("closedAt").toString(), closed.toString(Qt::ISODate));
        in.endArray();
    }

    // Two lists in one file stay apart: each reads and writes only its keys.
    void twoListsDontMix()
    {
        {
            RecentAppsStore closedApps(path(), RecentAppsStore::kRecentlyClosed);
            closedApps.record("blockchain");
            RecentAppsStore recent(path(), RecentAppsStore::kRecentApps);
            recent.record("storage_ui");
        }
        QCOMPARE(afterRestart(), QStringList{"blockchain"});
        QCOMPARE(RecentAppsStore(path(), RecentAppsStore::kRecentApps).names(),
                 QStringList{"storage_ui"});
    }

    // A hand-edited file must not produce a nameless tile or the same app twice.
    void ignoresBlankAndDuplicateRowsOnDisk()
    {
        {
            QSettings out(path(), QSettings::IniFormat);
            out.beginWriteArray("recentlyClosed", 3);
            out.setArrayIndex(0); out.setValue("name", "blockchain");
            out.setArrayIndex(1); out.setValue("name", "");
            out.setArrayIndex(2); out.setValue("name", "blockchain");
            out.endArray();
        }
        QCOMPARE(afterRestart(), QStringList{"blockchain"});
    }

    // The store is handed a path under a directory that may not exist yet on a
    // first run; QSettings will not create it and fails silently if absent.
    void createsItsParentDirectory()
    {
        const QString nested = m_dir.filePath("does/not/exist/recently-closed.ini");
        { RecentAppsStore s(nested, RecentAppsStore::kRecentlyClosed); s.record("blockchain"); }
        QVERIFY(QFile::exists(nested));
        QCOMPARE(RecentAppsStore(nested, RecentAppsStore::kRecentlyClosed).names(), QStringList{"blockchain"});
    }

    // Home's recent apps take an app once it is installed: a read of the
    // installed apps that has it, after one that didn't. The first read is
    // what was there at launch.
    void installedAppsWatchTellsWhatWasInstalled()
    {
        InstalledAppsWatch watch;
        QVERIFY(watch.read({"wallet_ui", "chat_ui"}).installed.isEmpty());
        QVERIFY(watch.read({"chat_ui", "wallet_ui"}).installed.isEmpty());
        QCOMPARE(watch.read({"chat_ui", "wallet_ui", "notes_ui"}).installed, QStringList{"notes_ui"});
        // Uninstalled, then installed again: installed again.
        QVERIFY(watch.read({"chat_ui", "wallet_ui"}).installed.isEmpty());
        QCOMPARE(watch.read({"notes_ui", "chat_ui", "wallet_ui", "notes_ui"}).installed,
                 QStringList{"notes_ui"});
    }

    // An app a read no longer has was uninstalled, closed or open: its
    // history goes on that, and on nothing else (#681 review: an app's
    // widget also goes when a module it runs on is unloaded).
    void installedAppsWatchTellsWhatWasUninstalled()
    {
        InstalledAppsWatch watch;
        QVERIFY(watch.read({"wallet_ui", "chat_ui", "notes_ui"}).uninstalled.isEmpty());
        QVERIFY(watch.read({"wallet_ui", "chat_ui", "notes_ui"}).uninstalled.isEmpty());
        const InstalledAppsWatch::Change change = watch.read({"chat_ui", "mail_ui"});
        QCOMPARE(change.uninstalled, (QStringList{"notes_ui", "wallet_ui"}));
        QCOMPARE(change.installed, QStringList{"mail_ui"});
    }

    // An empty read at launch is a start like any other.
    void installedAppsWatchStartsFromAnEmptyRead()
    {
        InstalledAppsWatch watch;
        const InstalledAppsWatch::Change first = watch.read({});
        QVERIFY(first.installed.isEmpty() && first.uninstalled.isEmpty());
        QCOMPARE(watch.read({"wallet_ui"}).installed, QStringList{"wallet_ui"});
    }

    // Apps installed in one read go in together, the first frontmost, in one
    // write.
    void recordsSeveralAtOnce()
    {
        {
            RecentAppsStore s(path(), RecentAppsStore::kRecentApps);
            s.record("blockchain");
            s.record(QStringList{"wallet_ui", "", "chat_ui", "blockchain"});
            QCOMPARE(s.names(), (QStringList{"wallet_ui", "chat_ui", "blockchain"}));
        }
        QCOMPARE(RecentAppsStore(path(), RecentAppsStore::kRecentApps).names(),
                 (QStringList{"wallet_ui", "chat_ui", "blockchain"}));
    }

    // Uninstalled apps go together, and the store says whether one was there,
    // so the list's change is told only when there was one.
    void forgetsSeveralAtOnce()
    {
        {
            RecentAppsStore s(path(), RecentAppsStore::kRecentlyClosed);
            s.record(QStringList{"a", "b", "c"});
            QVERIFY(s.forget(QStringList{"a", "c", "never_closed"}));
            QVERIFY(!s.forget(QStringList{"never_closed"}));
            QCOMPARE(s.names(), QStringList{"b"});
        }
        QCOMPARE(afterRestart(), QStringList{"b"});
    }
};

QTEST_MAIN(RecentAppsStoreTest)
#include "recent_apps_store_test.moc"

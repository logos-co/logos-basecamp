// srcdeps: OpenAppsStore.cpp
//
// The workspace apps kept for the next start, and the crash guard beside them
// (<user dir>/open-apps.ini).

#include "OpenAppsStore.h"

#include <QDir>
#include <QFile>
#include <QRegularExpression>
#include <QSettings>
#include <QTemporaryDir>
#include <QtTest/QtTest>

namespace {

// The file itself: QSettings keeps what a failed write left in a cache, so
// another QSettings in this process may not read the disk.
bool markOnDisk(const QString& path)
{
    QFile file(path);
    return file.open(QIODevice::ReadOnly) && file.readAll().contains("reopening=true");
}

} // namespace

class OpenAppsStoreTest : public QObject {
    Q_OBJECT

private slots:
    void keepsTheAppsAndTheFront()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("sub/open-apps.ini");
        {
            OpenAppsStore store(path);
            QCOMPARE(store.apps(), OpenAppsStore::Apps{});
            QVERIFY(!store.reopening());
            store.setApps({{"chat_ui", "notes_ui"}, "notes_ui"});
        }
        const OpenAppsStore again(path);
        QCOMPARE(again.apps().names, (QStringList{"chat_ui", "notes_ui"}));
        QCOMPARE(again.apps().front, QString("notes_ui"));
    }

    void theGuardIsKeptUntilCleared()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore store(path);
        store.setApps({{"chat_ui"}, "chat_ui"});
        store.setReopening(true);
        QVERIFY(OpenAppsStore(path).reopening());
        store.setReopening(false);
        QVERIFY(!OpenAppsStore(path).reopening());
        QCOMPARE(OpenAppsStore(path).apps().names, QStringList{"chat_ui"});
    }

    // A mark that can't be written (a folder where the file goes) says so,
    // and isn't set.
    void aMarkThatCantBeWrittenIsntSet()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        OpenAppsStore store(path);
        QVERIFY(QDir().mkdir(path));
        QTest::ignoreMessage(QtWarningMsg, QRegularExpression("failed to write"));
        QVERIFY(!store.setReopening(true));
        QVERIFY(!store.reopening());
    }

    // A clear that couldn't be written is made at the next call, changed or
    // not: left on disk, a quit would read as a crash at the next start.
    void aWriteThatFailedIsMadeAgain()
    {
        for (const bool byApps : {true, false}) {
            QTemporaryDir dir;
            const QString path = dir.filePath("open-apps.ini");
            const OpenAppsStore::Apps apps{{"chat_ui"}, "chat_ui"};
            OpenAppsStore store(path);
            store.setApps(apps);
            QVERIFY(store.setReopening(true));
            QVERIFY(QFile::rename(path, path + ".kept"));
            QVERIFY(QDir().mkdir(path));
            QTest::ignoreMessage(QtWarningMsg, QRegularExpression("failed to write"));
            QVERIFY(!store.setReopening(false));
            QVERIFY(!store.reopening());
            QVERIFY(QDir().rmdir(path));
            QVERIFY(QFile::rename(path + ".kept", path));
            QVERIFY(markOnDisk(path));

            if (byApps) store.setApps(apps);
            else QVERIFY(store.setReopening(false));
            QVERIFY(!markOnDisk(path));
            QCOMPARE(OpenAppsStore(path).apps(), apps);
        }
    }

    // Edited by hand: no blank, no app twice, a front that isn't kept goes.
    void aFileEditedByHandReadsClean()
    {
        QTemporaryDir dir;
        const QString path = dir.filePath("open-apps.ini");
        {
            QSettings settings(path, QSettings::IniFormat);
            settings.setValue("apps", QStringList{"chat_ui", "", "chat_ui", "notes_ui"});
            settings.setValue("front", "wallet_ui");
        }
        const OpenAppsStore store(path);
        QCOMPARE(store.apps().names, (QStringList{"chat_ui", "notes_ui"}));
        QCOMPARE(store.apps().front, QString());
    }
};

QTEST_GUILESS_MAIN(OpenAppsStoreTest)
#include "open_apps_store_test.moc"

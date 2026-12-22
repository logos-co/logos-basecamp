// srcdeps: OpenAppsStore.cpp
//
// The workspace apps kept for the next start, and the crash guard beside them
// (<user dir>/open-apps.ini).

#include "OpenAppsStore.h"

#include <QSettings>
#include <QTemporaryDir>
#include <QtTest/QtTest>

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

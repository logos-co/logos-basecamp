// The one app load waiting for the installed packages to be read at start
// (UIPluginManager::loadUiModule): the last one asked for waits, and the one
// it replaces is named, so Basecamp's frame gives the front back from an app
// that won't come (FrameService::appFailed). It used to be dropped without a
// word, and stayed the frame's front.

#include "utils/ParkedLoad.h"

#include <QTest>

class TestParkedLoad : public QObject {
    Q_OBJECT

private slots:
    void theLoadItReplacesIsNamed()
    {
        ParkedLoad parked;
        QCOMPARE(parked.park("notes_ui"), QString());
        QVERIFY(parked.holds("notes_ui"));
        QCOMPARE(parked.park("app_manager_ui"), QString("notes_ui"));
        QVERIFY(!parked.holds("notes_ui"));
        QVERIFY(parked.holds("app_manager_ui"));
    }

    // Asked for again, it is still on its way.
    void theSameAppAskedAgainReplacesNothing()
    {
        ParkedLoad parked;
        parked.park("notes_ui");
        QCOMPARE(parked.park("notes_ui"), QString());
        QVERIFY(parked.holds("notes_ui"));
    }

    // Once it went ahead, the next one replaces nothing.
    void aLoadThatWentAheadIsNotReplaced()
    {
        ParkedLoad parked;
        parked.park("notes_ui");
        parked.clear();
        QVERIFY(!parked.holds("notes_ui"));
        QVERIFY(!parked.holds({}));
        QCOMPARE(parked.park("chat_ui"), QString());
    }
};

QTEST_GUILESS_MAIN(TestParkedLoad)
#include "parked_load_test.moc"

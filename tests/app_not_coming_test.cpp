// srcdeps: FrameService.cpp OpenAppsStore.cpp
//
// Each way an app's load says it won't come reaches whoever waits for it:
// onAppNotComing (utils/AppNotComing.h) over a manager with UIPluginManager's
// signals, and MainUIBackend wiring the frame's service and both intents
// brokers through it. A load replaced while it waited for the installed
// packages reached only the frame, so a pick of that app waited 45 s; and a
// replaced load of an app asked for again reached the brokers, which answered
// "unavailable" although it came.

#include "boundary_check.h"
#include "fake_frame_host.h"
#include "utils/AppNotComing.h"

#include <QFile>
#include <QRegularExpression>
#include <QtTest/QtTest>

#include <memory>

namespace {

// UIPluginManager's three signals, as it declares them.
class FakeManager : public QObject {
    Q_OBJECT
signals:
    void pluginLoadFailedNotice(const QString& name, const QString& error);
    void missingDepsPopupRequested(const QString& name, const QVariantList& blockers,
                                   const QString& summary);
    void parkedLoadDropped(const QString& name);
};

// No app asked for again.
bool noneLoading(const QString&) { return false; }

// The file's code, its comments blanked.
QString source(const QString& file)
{
    QFile f(QStringLiteral(BASECAMP_SRC_DIR "/") + file);
    if (!f.open(QIODevice::ReadOnly | QIODevice::Text)) return {};
    return boundary_check::scan(QString::fromUtf8(f.readAll())).code;
}

} // namespace

class AppNotComingTest : public QObject {
    Q_OBJECT

private slots:
    void eachWayReachesTheWaiter()
    {
        FakeManager manager;
        QObject waiter;
        QStringList heard;
        onAppNotComing(&manager, &waiter, noneLoading,
                       [&heard](const QString& name) { heard << name; });

        emit manager.pluginLoadFailedNotice("chat_ui", "broken");
        emit manager.missingDepsPopupRequested("wallet_ui", {}, "absent");
        emit manager.parkedLoadDropped("notes_ui");
        QCOMPARE(heard, (QStringList{"chat_ui", "wallet_ui", "notes_ui"}));
    }

    void aWaiterGoneHearsNothing()
    {
        FakeManager manager;
        QStringList heard;
        auto waiter = std::make_unique<QObject>();
        onAppNotComing(&manager, waiter.get(), noneLoading,
                       [&heard](const QString& name) { heard << name; });
        waiter.reset();

        emit manager.parkedLoadDropped("notes_ui");
        QVERIFY(heard.isEmpty());
    }

    // A link asks for an app whose parked load another app's click replaces
    // in the same turn: the frame counts it asked for until it asks the host,
    // so its replaced load isn't told; a failure or refusal still is. Once
    // asked of the host, a replaced load is told again.
    void aReplacedLoadOfAnAppAskedForAgainIsntTold()
    {
        FakeManager manager;
        TestFrame frame;
        QObject waiter;
        QStringList heard;
        onAppNotComing(&manager, &waiter, frameStillLoading(frame.service.get()),
                       [&heard](const QString& name) { heard << name; });

        QVERIFY(frame.service->open("notes_ui"));
        emit manager.parkedLoadDropped("notes_ui");
        emit manager.parkedLoadDropped("chat_ui");
        emit manager.pluginLoadFailedNotice("notes_ui", "broken");
        emit manager.missingDepsPopupRequested("notes_ui", {}, "absent");
        QCOMPARE(heard, (QStringList{"chat_ui", "notes_ui", "notes_ui"}));

        heard.clear();
        QTRY_COMPARE(frame.host->calls, QStringList{"load notes_ui"});
        emit manager.parkedLoadDropped("notes_ui");
        QCOMPARE(heard, QStringList{"notes_ui"});
    }

    void aFrameGoneCountsNone()
    {
        auto frame = std::make_unique<TestFrame>();
        QVERIFY(frame->service->open("notes_ui"));
        const auto stillLoading = frameStillLoading(frame->service.get());
        QVERIFY(stillLoading("notes_ui"));
        frame.reset();
        QVERIFY(!stillLoading("notes_ui"));
    }

    // The frame's service and both brokers hear every way, through the one
    // helper, by the frame's count: none of the three signals reaches them on
    // its own.
    void basecampsWaitersHearEveryWay()
    {
        const QString backend = source("MainUIBackend.cpp");
        QVERIFY2(!backend.isEmpty(), "MainUIBackend.cpp not found");

        const QStringList waiters{"frame->appFailed", "m_intentBroker->onAppUnavailable",
                                  "m_intentsHost->appLoadFailed"};
        for (const QString& waiter : waiters) {
            const QRegularExpression wired(
                "onAppNotComing\\(\\s*m_uiPluginManager,\\s*[^,;]+,\\s*frameStillLoading\\(m_frame\\),"
                "[^;]*" + QRegularExpression::escape(waiter));
            QVERIFY2(wired.match(backend).hasMatch(), qPrintable(waiter));
        }

        // Elsewhere, the signals only go on to QML (the notice, the dialog).
        const QRegularExpression direct(
            "connect\\(\\s*m_uiPluginManager,\\s*&UIPluginManager::"
            "(pluginLoadFailedNotice|missingDepsPopupRequested|parkedLoadDropped)");
        const auto matches = direct.globalMatch(backend);
        QVERIFY2(!matches.hasNext(), qPrintable(matches.hasNext() ? matches.peekNext().captured(0)
                                                                   : QString()));
    }
};

QTEST_GUILESS_MAIN(AppNotComingTest)
#include "app_not_coming_test.moc"

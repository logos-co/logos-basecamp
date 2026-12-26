// srcdeps: intents/IntentsEventFeed.cpp intents/IntentsModuleHost.cpp utils/ManifestFile.cpp
//
// When the shell looks at intents_module's pending list: once after the claim, on its events (which
// arrive on the connection's thread), after the connection is made again, and on a slow fallback.

#include "intents/IntentsEventFeed.h"
#include "intents/IntentsModuleHost.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QTest>

#include <functional>
#include <map>
#include <memory>
#include <thread>

namespace {

// A module that is claimed, holds the shell, and has nothing pending; it counts the pulls.
struct Module {
    int pulls = 0;
    IntentsModuleHost::Call call() {
        return [this](const QString& method, const QVariantList&, IntentsModuleHost::Reply done) {
            QJsonObject r{{QStringLiteral("ok"), true}};
            if (method == QStringLiteral("claim")) {
                r[QStringLiteral("secret")] = QStringLiteral("s1");
                r[QStringLiteral("presenter_id")] = QStringLiteral("basecamp_shell");
            } else if (method == QStringLiteral("next_work")) {
                ++pulls;
                r[QStringLiteral("items")] = QJsonArray();
            }
            done(QString::fromUtf8(QJsonDocument(r).toJson(QJsonDocument::Compact)));
        };
    }
};

// basecamp_shell's connection: subscriptions by id, which connection is current, and whether it
// refuses.
struct Connection {
    std::uint64_t next = 0;
    std::uint64_t generation = 1;
    bool refuse = false;
    std::map<std::uint64_t, std::pair<QString, std::function<void()>>> subs;
    QList<std::uint64_t> dropped;

    IntentsEventFeed::Subscribe subscribe() {
        return [this](const QString& event, std::function<void()> on) -> std::uint64_t {
            // As logosd: an event goes by its whole name.
            if (refuse || !event.startsWith(QStringLiteral("intents."))) return 0;
            subs[++next] = {event, std::move(on)};
            return next;
        };
    }
    IntentsEventFeed::Unsubscribe unsubscribe() {
        return [this](std::uint64_t id) {
            dropped << id;
            subs.erase(id);
        };
    }
    IntentsEventFeed::Generation current() {
        return [this]() { return generation; };
    }
    // The event, from the connection's own thread.
    void fire(const QString& event) {
        std::function<void()> on;
        for (const auto& [id, sub] : subs)
            if (sub.first == event) on = sub.second;
        QVERIFY(on);
        std::thread t(on);
        t.join();
    }
    QStringList events() const {
        QStringList out;
        for (const auto& [id, sub] : subs) out << sub.first;
        out.sort();
        return out;
    }
};

void makeReady(IntentsModuleHost& host) {
    host.claim();
    host.declareShell(QJsonObject{{QStringLiteral("name"), QStringLiteral("main_ui")}});
    host.setInstalled(QJsonArray());
}

}  // namespace

class TestIntentsEventFeed : public QObject {
    Q_OBJECT
private slots:
    void looksOnceAtStartAndOnEveryEvent();
    void aBurstOfEventsIsOneLook();
    void aNewConnectionIsSubscribedAgain();
    void aRefusedSubscriptionIsTriedAgainOnTheFallback();
    void anEventAfterTheFeedIsGoneReachesNothing();
};

void TestIntentsEventFeed::looksOnceAtStartAndOnEveryEvent() {
    Module m;
    Connection c;
    IntentsModuleHost host(m.call());
    makeReady(host);
    auto* feed = new IntentsEventFeed(&host, c.subscribe(), c.unsubscribe(), c.current(), 60000);
    const int before = m.pulls;
    feed->start();
    QCOMPARE(m.pulls, before + 1);
    QCOMPARE(c.events(), (QStringList{QStringLiteral("intents.intent_requested_event"), QStringLiteral("intents.intent_resolved_event")}));
    c.fire(QStringLiteral("intents.intent_requested_event"));
    QTRY_COMPARE(m.pulls, before + 2);
    c.fire(QStringLiteral("intents.intent_resolved_event"));
    QTRY_COMPARE(m.pulls, before + 3);
}

void TestIntentsEventFeed::aBurstOfEventsIsOneLook() {
    Module m;
    Connection c;
    IntentsModuleHost host(m.call());
    makeReady(host);
    auto* feed = new IntentsEventFeed(&host, c.subscribe(), c.unsubscribe(), c.current(), 60000);
    feed->start();
    const int before = m.pulls;
    for (int i = 0; i < 5; ++i) c.fire(QStringLiteral("intents.intent_requested_event"));
    QTRY_COMPARE(m.pulls, before + 1);
    QTest::qWait(30);
    QCOMPARE(m.pulls, before + 1);
}

void TestIntentsEventFeed::aNewConnectionIsSubscribedAgain() {
    Module m;
    Connection c;
    IntentsModuleHost host(m.call());
    makeReady(host);
    auto* feed = new IntentsEventFeed(&host, c.subscribe(), c.unsubscribe(), c.current(), 60000);
    feed->start();
    // The same connection: the fallback only looks.
    feed->tick();
    QVERIFY(c.dropped.isEmpty());
    QCOMPARE(c.next, std::uint64_t(2));
    // Made again: the old subscriptions are gone with it, new ones are made, and it looks.
    c.generation = 2;
    const int before = m.pulls;
    feed->tick();
    QCOMPARE(c.dropped, (QList<std::uint64_t>{1, 2}));
    QCOMPARE(c.next, std::uint64_t(4));
    QCOMPARE(feed->subscriptions(), 2);
    QCOMPARE(m.pulls, before + 1);
}

void TestIntentsEventFeed::aRefusedSubscriptionIsTriedAgainOnTheFallback() {
    Module m;
    Connection c;
    c.refuse = true;
    IntentsModuleHost host(m.call());
    makeReady(host);
    auto* feed = new IntentsEventFeed(&host, c.subscribe(), c.unsubscribe(), c.current(), 60000);
    const int before = m.pulls;
    feed->start();
    // Still looks: the fallback carries it.
    QCOMPARE(feed->subscriptions(), 0);
    QCOMPARE(m.pulls, before + 1);
    c.refuse = false;
    feed->tick();
    QCOMPARE(feed->subscriptions(), 2);
    QCOMPARE(m.pulls, before + 2);
}

void TestIntentsEventFeed::anEventAfterTheFeedIsGoneReachesNothing() {
    Module m;
    Connection c;
    IntentsModuleHost host(m.call());
    makeReady(host);
    auto* feed = new IntentsEventFeed(&host, c.subscribe(), c.unsubscribe(), c.current(), 60000);
    feed->start();
    // Its callbacks outlive it in the connection: they reach nothing.
    std::function<void()> late = c.subs.begin()->second.second;
    delete feed;
    QCOMPARE(c.dropped.size(), 2);
    const int before = m.pulls;
    std::thread t(late);
    t.join();
    QTest::qWait(30);
    QCOMPARE(m.pulls, before);
}

QTEST_MAIN(TestIntentsEventFeed)
#include "intents_event_feed_test.moc"

// srcdeps: IntentBridgeAdapter.cpp IntentBroker.cpp IntentRegistry.cpp utils/ManifestFile.cpp
// incdeps: fakes
//
// The adapter and the broker are both children of MainUIBackend, and the broker
// is made first, so it is freed first. A bridge whose view is still alive at
// that moment keeps an endpoint in the adapter, and dropping that endpoint used
// to call into the freed broker.

#include "IntentBridgeAdapter.h"
#include "IntentRegistry.h"
#include "LogosQmlBridge.h"

#include <QTest>

class TestIntentBridgeAdapter : public QObject {
    Q_OBJECT
private slots:
    void testTheAdapterOutlivesTheBroker();
    void testABridgeGoesBetweenTheBrokerAndTheAdapter();
    void testARequestWithoutABrokerIsAnswered();
};

void TestIntentBridgeAdapter::testTheAdapterOutlivesTheBroker()
{
    IntentRegistry registry;
    auto* broker = new IntentBroker(&registry, nullptr);
    auto* adapter = new IntentBridgeAdapter(broker);
    LogosQmlBridge bridge;
    adapter->attach(QStringLiteral("chat_ui"), &bridge);

    delete broker;
    delete adapter;   // must not touch the freed broker

    QVERIFY(!bridge.router);   // so the bridge won't call the freed adapter
}

void TestIntentBridgeAdapter::testABridgeGoesBetweenTheBrokerAndTheAdapter()
{
    IntentRegistry registry;
    auto* broker = new IntentBroker(&registry, nullptr);
    IntentBridgeAdapter adapter(broker);
    auto* bridge = new LogosQmlBridge;
    adapter.attach(QStringLiteral("chat_ui"), bridge);

    delete broker;
    delete bridge;   // bridgeDestroyed() must not touch the freed broker
}

void TestIntentBridgeAdapter::testARequestWithoutABrokerIsAnswered()
{
    IntentRegistry registry;
    auto* broker = new IntentBroker(&registry, nullptr);
    IntentBridgeAdapter adapter(broker);
    LogosQmlBridge bridge;
    adapter.attach(QStringLiteral("chat_ui"), &bridge);

    delete broker;
    adapter.routeIntent(&bridge, QStringLiteral("req-1"), QStringLiteral("wallet.send"), {});

    QCOMPARE(bridge.results.size(), 1);
    QCOMPARE(bridge.results.first().second.value(QStringLiteral("error")).toString(),
             QStringLiteral("unavailable"));
}

QTEST_MAIN(TestIntentBridgeAdapter)
#include "intent_bridge_adapter_test.moc"

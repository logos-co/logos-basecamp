#pragma once

// When the shell looks at intents_module's pending list (basecamp-fixes' route): once right after the
// claim, on every `intent_requested_event` and `intent_resolved_event` it is subscribed to, and after
// any reconnect of basecamp_shell's connection (a subscription ends with the connection it was made
// on). A slow timer is only the fallback. Each look pulls the pending list and asks after the
// shell's own requests (IntentsModuleHost::pullWork, checkShellRequests).
//
// The events arrive on the connection's thread; the host is told on its own.

#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class IntentsModuleHost;
class QTimer;

class IntentsEventFeed : public QObject {
public:
    // Subscribes to one of the intents target's events; `onEvent` may run on any thread. 0 when
    // refused.
    using Subscribe = std::function<std::uint64_t(const QString& event, std::function<void()> onEvent)>;
    using Unsubscribe = std::function<void(std::uint64_t id)>;
    // Which connection is current (ShellClient::connectionGeneration).
    using Generation = std::function<std::uint64_t()>;

    static constexpr int kFallbackMs = 15000;
    static const char* const kEvents[2];   // whole names, as a subscription takes them

    IntentsEventFeed(IntentsModuleHost* host, Subscribe subscribe, Unsubscribe unsubscribe, Generation generation,
                     int fallbackMs = kFallbackMs);
    ~IntentsEventFeed() override;

    // Subscribes and looks once.
    void start();
    // The fallback's turn: subscribes again when the connection changed or a subscription is
    // missing, then looks. Public for tests.
    void tick();

    int subscriptions() const;

private:
    struct Relay;
    void look();
    void subscribeAll();
    void unsubscribeAll();

    IntentsModuleHost* m_host;
    Subscribe m_subscribe;
    Unsubscribe m_unsubscribe;
    Generation m_generation;
    std::shared_ptr<Relay> m_relay;
    std::vector<std::uint64_t> m_ids;
    std::uint64_t m_subscribedOn = 0;
    QTimer* m_timer;
};

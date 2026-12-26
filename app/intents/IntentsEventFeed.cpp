#include "IntentsEventFeed.h"

#include "IntentsModuleHost.h"

#include <QDebug>
#include <QMetaObject>
#include <QTimer>

#include <atomic>
#include <utility>
#include <mutex>

const char* const IntentsEventFeed::kEvents[2] = {"intents.intent_requested_event",
                                                  "intents.intent_resolved_event"};

// What an event's callback reaches, from any thread: the feed until it is gone. A burst of events
// is one look.
struct IntentsEventFeed::Relay {
    std::mutex mu;
    IntentsEventFeed* feed = nullptr;
    std::atomic<bool> queued{false};

    void post() {
        std::lock_guard<std::mutex> lock(mu);
        if (!feed || queued.exchange(true)) return;
        IntentsEventFeed* f = feed;
        QMetaObject::invokeMethod(f, [f]() { f->look(); }, Qt::QueuedConnection);
    }
};

IntentsEventFeed::IntentsEventFeed(IntentsModuleHost* host, Subscribe subscribe, Unsubscribe unsubscribe,
                                   Generation generation, int fallbackMs)
    : QObject(host)
    , m_host(host)
    , m_subscribe(std::move(subscribe))
    , m_unsubscribe(std::move(unsubscribe))
    , m_generation(std::move(generation))
    , m_relay(std::make_shared<Relay>())
    , m_timer(new QTimer(this))
{
    m_relay->feed = this;
    m_timer->setInterval(fallbackMs);
    connect(m_timer, &QTimer::timeout, this, &IntentsEventFeed::tick);
}

IntentsEventFeed::~IntentsEventFeed()
{
    {
        std::lock_guard<std::mutex> lock(m_relay->mu);
        m_relay->feed = nullptr;
    }
    unsubscribeAll();
}

void IntentsEventFeed::start()
{
    subscribeAll();
    m_timer->start();
    look();
}

void IntentsEventFeed::tick()
{
    const std::uint64_t now = m_generation ? m_generation() : 0;
    if (now != m_subscribedOn || static_cast<int>(m_ids.size()) < 2) {
        // A new connection carries none of the old one's subscriptions.
        unsubscribeAll();
        subscribeAll();
    }
    look();
}

int IntentsEventFeed::subscriptions() const { return static_cast<int>(m_ids.size()); }

void IntentsEventFeed::look()
{
    m_relay->queued = false;
    if (!m_host) return;
    m_host->pullWork();
    m_host->checkShellRequests();
}

void IntentsEventFeed::subscribeAll()
{
    if (!m_subscribe) return;
    const std::weak_ptr<Relay> relay = m_relay;
    for (const char* event : kEvents) {
        const std::uint64_t id = m_subscribe(QString::fromLatin1(event), [relay]() {
            if (const auto r = relay.lock()) r->post();
        });
        if (id != 0) m_ids.push_back(id);
        else qWarning().noquote() << "intents_module:" << event << "not subscribed; looking every"
                                  << m_timer->interval() / 1000 << "s instead";
    }
    m_subscribedOn = m_generation ? m_generation() : 0;
}

void IntentsEventFeed::unsubscribeAll()
{
    for (const std::uint64_t id : std::exchange(m_ids, {}))
        if (m_unsubscribe) m_unsubscribe(id);
}

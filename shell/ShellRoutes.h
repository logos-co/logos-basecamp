#pragma once
// What basecamp_shell keeps open at its Runtime for as long as it runs: its route to intents_module, and its
// subscriptions to Runtime Control's own events. Both are used on the thread that made them, and close before the route
// set that they are given.
#include <lcn/route_keeper/RouteKeeper.hpp>
#include <logos/sdk/consumer.hpp>

#include <QMetaObject>
#include <QObject>
#include <QString>

#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

namespace logos::shell {

// Work for an object's own thread, from any thread, until the object closes it.
template <class T>
class Mailbox {
public:
    explicit Mailbox(T* to) : m_to(to) {}
    void post(std::function<void(T&)> work)
    {
        const std::lock_guard<std::mutex> lock(m_mu);
        if (!m_to) return;
        QMetaObject::invokeMethod(m_to, [to = m_to, work = std::move(work)]() { work(*to); }, Qt::QueuedConnection);
    }
    void close()
    {
        const std::lock_guard<std::mutex> lock(m_mu);
        m_to = nullptr;
    }

private:
    std::mutex m_mu;
    T* m_to;
};

// One route, over qt-host's RouteKeeper: renewed before its end, and opened again when its module comes back.
//
// It counts as open only with all of its events: a subscription that is refused, or that ends while the route lives, is
// a route that did not open, and is tried again after the keeper's pauses.
class KeptRoute final : public QObject {
    Q_OBJECT

public:
    using Options = ::lcn::route_keeper::RouteKeeper::Options;

    // Tried from now on.
    KeptRoute(const logos::sdk::RouteSet& set, logos::sdk::RouteRequest request, std::vector<std::string> events,
              Options options, QObject* parent = nullptr);
    ~KeptRoute() override { close(); }

    // Empty while the module cannot be reached.
    const logos::sdk::Route& route() const { return m_route; }
    // The module was started again: a route that is gone is tried now, not after the pause.
    void askAgain() { if (m_keeper) m_keeper->ask_again(); }
    // Waits for no answer of the Runtime's. No signal comes after it.
    void close();

signals:
    // There is a new handle with all of its events. What was asked over the one before it may be lost.
    void opened();
    void received(const QString& event);
    // It stays away; once for each outage.
    void down(const QString& why);

private:
    using Opening = ::lcn::route_keeper::RouteKeeper::Opening;
    void listen(const Opening& opening);

    std::vector<std::string> m_events;
    std::uint64_t m_opening = 0;  // the keeper's number of the handle that lives; 0: none
    logos::sdk::Route m_route;
    std::vector<logos::sdk::Subscription> m_subs;
    std::shared_ptr<Mailbox<KeptRoute>> m_here;
    std::shared_ptr<::lcn::route_keeper::RouteKeeper> m_keeper;  // empty once closed
};

// Runtime Control's own events. They have no validity, but the Runtime or the SDK may end one alone, and then whoever
// reads the list of modules by them would stand still without a word. One that is refused or ends is subscribed again.
class RuntimeEvents final : public QObject {
    Q_OBJECT

public:
    using Pause = std::function<std::uint64_t(std::uint64_t ms)>;  // a test's shorter ones

    explicit RuntimeEvents(const logos::sdk::RouteSet& set, QObject* parent = nullptr, Pause pause = {});
    ~RuntimeEvents() override { close(); }

    // Once. How many of them were taken at once.
    std::size_t subscribe(const std::vector<std::string>& events);
    void close();

signals:
    void received(const std::vector<std::uint8_t>& payload);
    // One is subscribed again: what happened in between was not heard.
    void missed();

private:
    struct One {
        std::string event;
        logos::sdk::Subscription sub;
        unsigned tries = 0;        // since it was last heard of
        std::uint64_t number = 0;  // of the subscription, so that a late end changes nothing
    };
    bool take(std::size_t i);
    void again(std::size_t i, const logos::sdk::Failure& why, ::lcn::route_keeper::Pauses::After after);

    const logos::sdk::RouteSet& m_set;
    Pause m_pause;
    std::vector<One> m_all;
    std::shared_ptr<Mailbox<RuntimeEvents>> m_here;
};

}  // namespace logos::shell

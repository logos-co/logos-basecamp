#pragma once
// The shell's calls and subscriptions at Runtime Control, away from the window's thread [G1512].
//
// In the binding a call's prepare and its release, a subscribe and an unsubscribe each wait for logosd's answer, without a limit, and so do
// the destructors of the SDK's objects. One thread makes all of them, in the order in which they were asked for, and the SDK's objects never
// leave it: whoever asked holds a number. While logosd stands still that thread waits, and what else is asked for waits as plain data.
//
// Calls over a route are made on the window's thread: their prepare and release ask nobody. The end of a route is the lane's.
#include "Mailbox.h"

#include <logos/sdk/consumer.hpp>

#include <QObject>

#include <chrono>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

namespace logos::shell {

struct LaneLimits {
    std::chrono::milliseconds answer{30'000};  // logosd's, from when the call was asked for
    std::chrono::milliseconds grace{2'000};    // after that, for logosd's own word that it took too long; more than a twentieth of
                                               // both together, for the timer may be that much early
    std::chrono::milliseconds least{2'000};    // with less than this left a call is not sent any more
};

// Used on the thread that made it, and all that it tells comes there, never inside one of its functions. `set` lives longer.
class RuntimeLane final : public QObject {
public:
    using Bytes = std::vector<std::uint8_t>;
    using Number = std::uint64_t;  // of a call or a subscription; 0: none
    using Answer = std::function<void(const logos::sdk::Result<Bytes>&)>;
    struct Listener {
        std::function<void(const logos::sdk::Result<void>&)> taken;  // once
        std::function<void(const Bytes&)> heard;
        std::function<void(logos::sdk::ErrorCode)> ended;  // by the Runtime or the SDK; nothing comes after it
    };

    explicit RuntimeLane(const logos::sdk::RouteSet& set, LaneLimits limits = {});
    ~RuntimeLane() override { close(); }

    // `then` is told once. That logosd did not answer does not say that the call was not carried out: what was sent is cancelled, and logosd
    // may have begun with it.
    Number call(std::string method, Bytes params, Answer then);
    // Whether nothing of it was sent. Then nothing of it ever is, and `then` is not told.
    bool takeBack(Number call);
    // It is taken back, or else cancelled. `then` is not told.
    void giveUp(Number call);

    Number subscribe(std::string event, Listener told);
    void unsubscribe(Number subscription);

    // Other work that waits for the Runtime. What was put here before `close` is done in any case, what comes after it is not.
    void later(std::function<void()> work);

    // Nothing is told any more and nothing is sent; what was sent is cancelled. Waits for the one operation that runs, for the ends of what
    // is open and for `later`: as long as logosd takes to answer, and when it is gone the binding answers for it.
    void close();

private:
    struct Lane;
    void answer(Number call, const logos::sdk::Result<Bytes>& said);

    const LaneLimits m_limits;
    Number m_last = 0;
    std::map<Number, Answer> m_calls;
    std::map<Number, std::shared_ptr<const Listener>> m_listeners;
    std::shared_ptr<Mailbox<RuntimeLane>> m_here;
    std::shared_ptr<Lane> m_lane;
    std::thread m_thread;
};

}  // namespace logos::shell

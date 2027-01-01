#include "ShellRoutes.h"

#include "../app/lcn/WorkerThreads.h"

#include <QDebug>
#include <QTimer>

namespace logos::shell {

using ::lcn::route_keeper::Pauses;
using ::lcn::route_keeper::RouteKeeper;
using logos::sdk::ErrorCode;
using logos::sdk::Failure;

namespace {

QString text(const Failure& why)
{
    return QString::fromStdString(why.message.value_or("no reason given"));
}

// The end of a subscription waits for the word of the route's module, and that one may stand still. So they never end on the window's thread,
// whoever lets go of them last [G1512].
std::shared_ptr<std::vector<logos::sdk::Subscription>> subsThatEndElsewhere()
{
    namespace workers = logos::lcn::workers;
    return {new std::vector<logos::sdk::Subscription>, [](std::vector<logos::sdk::Subscription>* all) {
        if (all->empty() || !workers::onGuiThread()) delete all;
        else workers::start([all]() { delete all; });
    }};
}

}  // namespace

KeptRoute::KeptRoute(RuntimeLane& lane, const logos::sdk::RouteSet& set, logos::sdk::RouteRequest request,
                     std::vector<std::string> events, Options options, QObject* parent)
    : QObject(parent)
    , m_lane(lane)
    , m_events(std::move(events))
    , m_here(std::make_shared<Mailbox<KeptRoute>>(this))
{
    RouteKeeper::Events told;
    told.opened = [here = m_here](const Opening& opening) {
        here->post([opening](KeptRoute& r) { r.listen(opening); });
    };
    told.lost = [here = m_here](const Failure&) {
        here->post([](KeptRoute& r) {
            const logos::sdk::NonBlockingThreadGuard neverWaits;
            r.m_opening = 0;
            r.m_route = {};
            r.m_subs.reset();
        });
    };
    told.down = [here = m_here](const Failure& why) {
        here->post([why = text(why)](KeptRoute& r) { if (r.m_keeper) emit r.down(why); });
    };
    m_keeper = std::make_shared<RouteKeeper>(set, std::move(request), std::move(told), std::move(options));
}

// Off this thread: the Runtime's answer to a subscription may take its time.
void KeptRoute::listen(const Opening& opening)
{
    if (!m_keeper) return;
    m_opening = opening.number;
    logos::lcn::workers::start([here = m_here, weak = std::weak_ptr<RouteKeeper>(m_keeper), opening,
                                events = m_events]() {
        const auto failed = [weak, number = opening.number](Failure why) {
            if (const auto keeper = weak.lock()) keeper->failed(number, std::move(why));
        };
        const auto subs = subsThatEndElsewhere();
        for (const std::string& event : events) {
            auto sub = opening.route.subscribe_raw(
                event,
                [here, name = QString::fromStdString(event)](std::vector<std::uint8_t>) {
                    here->post([name](KeptRoute& r) { if (r.m_route) emit r.received(name); });
                },
                [failed, event](ErrorCode code) { failed(Failure(code, "the subscription to " + event + " ended")); });
            if (!sub) {
                failed(std::move(sub).error());
                return;
            }
            subs->push_back(std::move(*sub));
        }
        here->post([opening, subs](KeptRoute& r) {
            if (r.m_opening != opening.number) return;  // over already
            r.m_subs = subs;
            r.m_route = opening.route;
            r.m_keeper->serves(opening.number);
            emit r.opened();
        });
    });
}

// On the lane: a route is given back, and its `close_route` prepared, on the thread that closes it, and both wait.
void KeptRoute::close()
{
    m_here->close();
    if (!m_keeper) return;
    m_opening = 0;
    m_route = {};
    m_lane.later([keeper = std::exchange(m_keeper, nullptr), subs = std::exchange(m_subs, nullptr)]() { keeper->close(); });
}

RuntimeEvents::RuntimeEvents(RuntimeLane& lane, QObject* parent, Pause pause)
    : QObject(parent)
    , m_lane(lane)
    , m_pause(std::move(pause))
{
}

void RuntimeEvents::subscribe(const std::vector<std::string>& events)
{
    for (const std::string& event : events) m_all.push_back(One{event});
    for (std::size_t i = 0; i < m_all.size(); ++i) take(i, true);
}

void RuntimeEvents::take(std::size_t i, bool isFirst)
{
    RuntimeLane::Listener told;
    told.taken = [this, i, isFirst](const logos::sdk::Result<void>& is) {
        if (is) ++m_taken;
        else again(i, is.error(), Pauses::open_refused(is.error().code));
        if (!isFirst) {
            if (is) emit missed();
        } else if (++m_answers == m_all.size()) {
            emit subscribed(m_taken, m_all.size());
        }
    };
    told.heard = [this, i](const RuntimeLane::Bytes& payload) {
        m_all[i].tries = 0;
        emit received(payload);
    };
    told.ended = [this, i](ErrorCode code) { again(i, Failure(code, "it ended"), Pauses::use_failed(code)); };
    m_all[i].sub = m_lane.subscribe(m_all[i].event, std::move(told));
}

// An end is another word than a refusal: the Runtime and the SDK end a subscription with MODULE_ERROR when more events
// wait than they keep, and expect that it is made again and the state read.
void RuntimeEvents::again(std::size_t i, const Failure& why, Pauses::After after)
{
    One& one = m_all[i];
    one.sub = 0;
    const std::uint64_t ms = after == Pauses::After::Later ? Pauses::later(one.tries) : Pauses::denied(one.tries);
    qWarning().noquote() << "basecamp_shell: subscribe_rc" << QString::fromStdString(one.event)
                         << "failed:" << text(why)
                         << (after == Pauses::After::Never ? QStringLiteral("; not tried again")
                                                           : QStringLiteral("; tried again in %1 ms").arg(ms));
    if (after == Pauses::After::Never) return;
    ++one.tries;
    QTimer::singleShot(static_cast<int>(m_pause ? m_pause(ms) : ms), this, [this, i]() {
        if (!m_all.empty()) take(i, false);
    });
}

void RuntimeEvents::close()
{
    for (const One& one : m_all) m_lane.unsubscribe(one.sub);
    m_all.clear();
}

}  // namespace logos::shell

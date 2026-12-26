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

}  // namespace

KeptRoute::KeptRoute(const logos::sdk::RouteSet& set, logos::sdk::RouteRequest request,
                     std::vector<std::string> events, Options options, QObject* parent)
    : QObject(parent)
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
            r.m_subs.clear();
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
        const auto subs = std::make_shared<std::vector<logos::sdk::Subscription>>();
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
            r.m_subs = std::move(*subs);
            r.m_route = opening.route;
            r.m_keeper->serves(opening.number);
            emit r.opened();
        });
    });
}

void KeptRoute::close()
{
    m_here->close();
    const std::shared_ptr<RouteKeeper> keeper = std::exchange(m_keeper, nullptr);
    if (!keeper) return;
    const logos::sdk::NonBlockingThreadGuard neverWaits;
    keeper->close();
    m_opening = 0;
    m_subs.clear();
    m_route = {};
}

RuntimeEvents::RuntimeEvents(const logos::sdk::RouteSet& set, QObject* parent, Pause pause)
    : QObject(parent)
    , m_set(set)
    , m_pause(std::move(pause))
    , m_here(std::make_shared<Mailbox<RuntimeEvents>>(this))
{
}

std::size_t RuntimeEvents::subscribe(const std::vector<std::string>& events)
{
    for (const std::string& event : events) m_all.push_back(One{event, {}, 0, 0});
    std::size_t taken = 0;
    for (std::size_t i = 0; i < m_all.size(); ++i) taken += take(i) ? 1 : 0;
    return taken;
}

bool RuntimeEvents::take(std::size_t i)
{
    One& one = m_all[i];
    const std::uint64_t number = ++one.number;
    auto sub = m_set.subscribe_rc_raw(
        one.event,
        [here = m_here, i, number](std::vector<std::uint8_t> payload) {
            here->post([i, number, payload = std::move(payload)](RuntimeEvents& all) {
                if (all.m_all.empty() || all.m_all[i].number != number) return;
                all.m_all[i].tries = 0;
                emit all.received(payload);
            });
        },
        [here = m_here, i, number](ErrorCode code) {
            here->post([i, number, code](RuntimeEvents& all) {
                if (!all.m_all.empty() && all.m_all[i].number == number) {
                    all.again(i, Failure(code, "it ended"), Pauses::use_failed(code));
                }
            });
        });
    if (!sub) {
        again(i, sub.error(), Pauses::open_refused(sub.error().code));
        return false;
    }
    one.sub = std::move(*sub);
    return true;
}

// An end is another word than a refusal: the Runtime and the SDK end a subscription with MODULE_ERROR when more events
// wait than they keep, and expect that it is made again and the state read.
void RuntimeEvents::again(std::size_t i, const Failure& why, Pauses::After after)
{
    One& one = m_all[i];
    one.sub = {};
    const std::uint64_t ms = after == Pauses::After::Later ? Pauses::later(one.tries) : Pauses::denied(one.tries);
    qWarning().noquote() << "basecamp_shell: subscribe_rc" << QString::fromStdString(one.event)
                         << "failed:" << text(why)
                         << (after == Pauses::After::Never ? QStringLiteral("; not tried again")
                                                           : QStringLiteral("; tried again in %1 ms").arg(ms));
    if (after == Pauses::After::Never) return;
    ++one.tries;
    QTimer::singleShot(static_cast<int>(m_pause ? m_pause(ms) : ms), this, [this, i, number = one.number]() {
        if (!m_all.empty() && m_all[i].number == number && take(i)) emit missed();
    });
}

void RuntimeEvents::close()
{
    m_here->close();
    m_all.clear();
}

}  // namespace logos::shell

// What the shell keeps open at its Runtime (shell/ShellRoutes.h), over a Runtime that is played, on a clock that the
// test moves: the route to intents_module past its validity and past the module, and Runtime Control's own events.
#include "ShellRoutes.h"
#include "lcn/WorkerThreads.h"

#include <mock_runtime.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QEventLoop>
#include <QThread>
#include <QTimer>

#include <atomic>
#include <cassert>
#include <iostream>
#include <map>

using namespace logos::shell;
using logos::sdk::RouteSet;

namespace {

const std::string kAsked = "intents.intent_requested_event";
const std::string kDone = "intents.intent_resolved_event";

template <class F>
bool comes(F&& is, int ms = 5000)
{
    QElapsedTimer t;
    t.start();
    while (!is()) {
        if (t.elapsed() > ms) return false;
        QCoreApplication::processEvents(QEventLoop::AllEvents, 5);
        QThread::msleep(1);
    }
    return true;
}
void runFor(int ms)
{
    QEventLoop loop;
    QTimer::singleShot(ms, &loop, &QEventLoop::quit);
    loop.exec();
}

// The mock takes no subscription at the binding itself: these are.
struct ControlEvents {
    struct Sub { std::string event; logos_event_handler_t handler; void* ud; };
    std::mutex mu;
    std::map<logos_subscription_id_t, Sub> subs;
    logos_subscription_end_handler_t end = nullptr;
    void* endUd = nullptr;
    logos_subscription_id_t last = 0;
    int refuse = 0;  // so many subscriptions from now
    logos_error_code_t code = LOGOS_ERR_NOT_READY;

    static inline ControlEvents* now = nullptr;

    void put(logos_runtime_control_vtable_t& vt)
    {
        now = this;
        vt.subscribe = [](const logos_runtime_control_binding_t*, const char* event, logos_event_handler_t h, void* ud,
                          logos_subscription_id_t* out) {
            const std::lock_guard<std::mutex> lock(now->mu);
            if (now->refuse > 0) {
                --now->refuse;
                return mock::status(now->code);
            }
            *out = ++now->last;
            now->subs[*out] = Sub{event, h, ud};
            return mock::status(LOGOS_OK);
        };
        vt.unsubscribe = [](const logos_runtime_control_binding_t*, logos_subscription_id_t id) {
            const std::lock_guard<std::mutex> lock(now->mu);
            now->subs.erase(id);
            return mock::status(LOGOS_OK);
        };
        vt.observe_subscription_end = [](const logos_runtime_control_binding_t*, logos_subscription_end_handler_t cb,
                                         void* ud) {
            const std::lock_guard<std::mutex> lock(now->mu);
            now->end = cb;
            now->endUd = ud;
            return mock::status(LOGOS_OK);
        };
    }
    int count(const std::string& event)
    {
        const std::lock_guard<std::mutex> lock(mu);
        int n = 0;
        for (const auto& [_, s] : subs) n += s.event == event;
        return n;
    }
    void send(const std::string& event, std::vector<std::uint8_t> payload)
    {
        std::vector<Sub> to;
        {
            const std::lock_guard<std::mutex> lock(mu);
            for (const auto& [_, s] : subs) if (s.event == event) to.push_back(s);
        }
        for (const Sub& s : to) s.handler(event.c_str(), payload.data(), payload.size(), s.ud);
    }
    void ends(const std::string& event, logos_error_code_t why = LOGOS_ERR_TRANSPORT)
    {
        std::vector<logos_subscription_id_t> ids;
        {
            const std::lock_guard<std::mutex> lock(mu);
            for (const auto& [id, s] : subs) if (s.event == event) ids.push_back(id);
            for (const auto id : ids) subs.erase(id);
        }
        for (const auto id : ids) end(id, why, endUd);
    }
};

struct Shell {
    mock::Runtime runtime;
    ControlEvents control;
    logos_runtime_control_vtable_t vt = *runtime.binding.vtable;
    logos_runtime_control_binding_t binding{&vt, runtime.binding.state};
    logos::sdk::LazyServiceThread service;
    std::shared_ptr<logos::sdk::ReleaseSet> releases = std::make_shared<logos::sdk::ReleaseSet>();
    RouteSet routes;

    Shell()
    {
        control.put(vt);
        routes = RouteSet::from_raw(&binding, releases, &service, nullptr);
    }
    ~Shell()
    {
        assert(logos::lcn::workers::waitAll(5000));
        const logos::sdk::NonBlockingThreadGuard neverWaits;
        routes.close();
        releases->sweep_all();
        service.close();
    }
};

struct Kept {
    Shell shell;
    std::unique_ptr<KeptRoute> route;
    int opened = 0;
    int down = 0;
    std::map<QString, int> heard;

    void start()
    {
        logos::sdk::RouteRequest req;
        req.cardinality = logos::sdk::RouteCardinality::Single;
        req.schema_cbor = {0xa0};
        KeptRoute::Options options;
        options.always = true;
        options.clock = [this]() -> std::uint64_t { return shell.runtime.now; };
        options.tick = std::chrono::milliseconds(2);
        route = std::make_unique<KeptRoute>(shell.routes, std::move(req), std::vector<std::string>{kAsked, kDone},
                                            std::move(options));
        QObject::connect(route.get(), &KeptRoute::opened, route.get(), [this]() { ++opened; });
        QObject::connect(route.get(), &KeptRoute::down, route.get(), [this](const QString&) { ++down; });
        QObject::connect(route.get(), &KeptRoute::received, route.get(), [this](const QString& e) { ++heard[e]; });
    }
    // The clock goes on in small steps, so that the keeper's thread looks in between.
    void pass(std::uint64_t ms)
    {
        for (std::uint64_t t = 0; t < ms; t += 500) {
            shell.runtime.now += 500;
            runFor(6);
        }
    }
};

// A request that an app makes after the route's validity still reaches the shell.
void testARequestReachesTheShellAfterTheValidity()
{
    Kept k;
    k.shell.runtime.validity = 10'000;
    k.start();
    assert(comes([&] { return k.opened == 1; }));
    k.pass(35'000);
    assert(k.shell.runtime.renews >= 3);
    assert(k.opened == 1 && k.down == 0);
    assert(k.route->route());
    k.shell.runtime.send(k.shell.runtime.newest(), kAsked, {0xa0});
    assert(comes([&] { return k.heard[QString::fromStdString(kAsked)] == 1; }));
}

// The module started again: the shell hears of a new handle, with both events on it, and may ask over it at once.
void testANewRouteAfterTheModule()
{
    Kept k;
    std::atomic<int> asked{0};
    k.shell.runtime.on_call = [&](mock::Runtime::Handle& h, const std::string& method, const mock::Bytes&) {
        if (h.number == 2 && method == "list_pending_intents") ++asked;
        return mock::Runtime::Answer{LOGOS_OK, {0xa0}};
    };
    k.start();
    assert(comes([&] { return k.opened == 1; }));
    k.shell.runtime.establish_code = LOGOS_ERR_NOT_READY;
    k.shell.runtime.end(1);
    assert(comes([&] { return !k.route->route(); }));
    k.pass(4'000);
    assert(k.opened == 1 && k.down == 1);

    k.shell.runtime.establish_code = LOGOS_OK;
    k.route->askAgain();
    assert(comes([&] { return k.opened == 2; }));
    assert(k.shell.runtime.subscriptions(2, kAsked) == 1 && k.shell.runtime.subscriptions(2, kDone) == 1);
    std::atomic<bool> answered{false};
    auto call = k.route->route().prepare_raw("list_pending_intents", std::vector<std::uint8_t>{0xa0}, std::uint64_t{5000},
        logos::sdk::CompletionCallback([&](logos::sdk::Result<std::vector<std::uint8_t>> r) { answered = r.has_value(); }),
        false);
    assert(call && call->submit());
    assert(comes([&] { return answered.load(); }));
    assert(asked == 1);
    k.shell.runtime.send(2, kDone, {0xa0});
    assert(comes([&] { return k.heard[QString::fromStdString(kDone)] == 1; }));
}

// With an event missing the shell would see requests late, and say nothing: so there is no route yet.
void testARefusedSubscriptionIsNoRoute()
{
    Kept k;
    k.shell.runtime.subscribe_code = LOGOS_ERR_NOT_READY;
    k.start();
    k.pass(4'000);
    assert(k.shell.runtime.newest() >= 1);
    assert(k.opened == 0 && k.down == 1 && !k.route->route());

    k.shell.runtime.subscribe_code = LOGOS_OK;
    k.pass(10'000);
    assert(k.opened == 1 && k.route->route());

    // One alone ends later, although the handle lives.
    k.shell.runtime.end_subscription(k.shell.runtime.newest(), kDone, LOGOS_ERR_TRANSPORT);
    k.pass(3'000);
    assert(k.opened == 2);
    const int now = k.shell.runtime.newest();
    assert(k.shell.runtime.subscriptions(now, kAsked) == 1 && k.shell.runtime.subscriptions(now, kDone) == 1);
}

// Quitting waits for no answer.
void testItClosesWhileNobodyAnswers()
{
    for (const bool renewing : {true, false}) {
        Kept k;
        k.shell.runtime.validity = 10'000;
        k.shell.runtime.hold_establish = !renewing;
        k.shell.runtime.hold_renew = true;
        k.start();
        if (renewing) {
            assert(comes([&] { return k.opened == 1; }));
            for (int i = 0; i < 40 && k.shell.runtime.renews == 0; ++i) k.pass(500);
        }
        assert(comes([&] { return k.shell.runtime.held == 1; }));
        QElapsedTimer t;
        t.start();
        k.route.reset();
        assert(t.elapsed() < 2000);
        const int opened = k.opened;
        runFor(20);
        assert(k.opened == opened);
    }
}

// The list of modules is read by these events: one that is refused, or ends alone, is subscribed again.
void testRuntimeEventsAreSubscribedAgain()
{
    Shell s;
    std::vector<std::uint64_t> pauses;
    RuntimeEvents events(s.routes, nullptr, [&](std::uint64_t ms) {
        pauses.push_back(ms);
        return std::uint64_t{1};
    });
    int missed = 0;
    int heard = 0;
    QObject::connect(&events, &RuntimeEvents::missed, &events, [&]() { ++missed; });
    QObject::connect(&events, &RuntimeEvents::received, &events, [&](const std::vector<std::uint8_t>& p) {
        assert(p == std::vector<std::uint8_t>{0xa0});
        ++heard;
    });
    s.control.refuse = 3;
    assert(events.subscribe({"one", "two"}) == 0);
    assert(comes([&] { return missed == 2; }));
    assert(s.control.count("one") == 1 && s.control.count("two") == 1);
    assert((pauses == std::vector<std::uint64_t>{1000, 1000, 2000}));

    s.control.send("one", {0xa0});
    s.control.send("two", {0xa0});
    assert(comes([&] { return heard == 2; }));
    pauses.clear();
    s.control.ends("two");
    assert(comes([&] { return missed == 3; }));
    assert(s.control.count("one") == 1 && s.control.count("two") == 1);
    assert((pauses == std::vector<std::uint64_t>{1000}));   // it had been heard of: the pauses began again
    s.control.send("two", {0xa0});
    assert(comes([&] { return heard == 3; }));

    // The Runtime ends one so when more events wait than it keeps, and expects the state to be read again.
    pauses.clear();
    s.control.ends("one", LOGOS_ERR_MODULE);
    assert(comes([&] { return missed == 4; }));
    assert(s.control.count("one") == 1 && s.control.count("two") == 1);
    assert((pauses == std::vector<std::uint64_t>{1000}));

    // A contract that has no such event does not get one by asking again.
    pauses.clear();
    s.control.refuse = 1;
    s.control.code = LOGOS_ERR_INVALID_PARAMS;
    s.control.ends("one");
    assert(comes([&] { return pauses.size() == 1; }));
    runFor(20);
    assert(pauses.size() == 1 && missed == 4 && s.control.count("one") == 0);
}

}  // namespace

int main(int argc, char** argv)
{
    QCoreApplication app(argc, argv);
    testARequestReachesTheShellAfterTheValidity();
    testANewRouteAfterTheModule();
    testARefusedSubscriptionIsNoRoute();
    testItClosesWhileNobodyAnswers();
    testRuntimeEventsAreSubscribedAgain();
    std::cout << "tst_shell_routes: ALL PASSED\n";
    return 0;
}

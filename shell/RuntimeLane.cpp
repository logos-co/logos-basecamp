#include "RuntimeLane.h"

#include <QTimer>

#include <algorithm>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <utility>

namespace logos::shell {

using logos::sdk::ErrorCode;
using logos::sdk::Failure;
using logos::sdk::Result;
using std::chrono::milliseconds;
using Clock = std::chrono::steady_clock;

namespace {

Failure noAnswer()
{
    return Failure(ErrorCode::Timeout, "logosd did not answer");
}

}  // namespace

struct RuntimeLane::Lane : std::enable_shared_from_this<Lane> {
    enum class Do { Call, Subscribe, End, Cancel, Work };
    struct Job {
        Do what = Do::End;
        Number number = 0;
        std::string name = {};
        Bytes params = {};
        Clock::time_point since = {};
        std::function<void()> work = {};
    };

    Lane(const logos::sdk::RouteSet& s, LaneLimits l, std::shared_ptr<Mailbox<RuntimeLane>> w)
        : set(s), limits(l), window(std::move(w)) {}

    const logos::sdk::RouteSet& set;
    const LaneLimits limits;
    const std::shared_ptr<Mailbox<RuntimeLane>> window;

    std::mutex mu;
    std::condition_variable cv;
    std::deque<Job> jobs;
    Number making = 0;  // the call that is being prepared, or the subscription that is being made
    bool unwanted = false;  // it was taken back meanwhile
    bool closing = false;

    // The thread's alone.
    std::map<Number, logos::sdk::PreparedCall> calls;
    std::map<Number, logos::sdk::Subscription> subs;

    void put(Job job)
    {
        {
            const std::lock_guard<std::mutex> lock(mu);
            if (closing) return;
            jobs.push_back(std::move(job));
        }
        cv.notify_all();
    }
    bool takeBack(Number number)
    {
        const std::lock_guard<std::mutex> lock(mu);
        if (making == number) {
            unwanted = true;
            return true;
        }
        const auto it = std::find_if(jobs.begin(), jobs.end(), [number](const Job& j) {
            return j.number == number && (j.what == Do::Call || j.what == Do::Subscribe);
        });
        if (it == jobs.end()) return false;
        jobs.erase(it);
        return true;
    }
    void close()
    {
        {
            const std::lock_guard<std::mutex> lock(mu);
            closing = true;
            std::erase_if(jobs, [](const Job& j) { return j.what != Do::Work; });
        }
        cv.notify_all();
    }

    void run()
    {
        for (;;) {
            Job job;
            {
                std::unique_lock<std::mutex> lock(mu);
                cv.wait(lock, [this] { return closing || !jobs.empty(); });
                if (jobs.empty()) break;
                job = std::move(jobs.front());
                jobs.pop_front();
                if (job.what == Do::Call || job.what == Do::Subscribe) {
                    making = job.number;
                    unwanted = false;
                }
            }
            switch (job.what) {
            case Do::Call: call(job); break;
            case Do::Subscribe: subscribe(job); break;
            case Do::Work: job.work(); break;
            case Do::Cancel:
                if (const auto it = calls.find(job.number); it != calls.end()) it->second.cancel();
                [[fallthrough]];
            case Do::End:
                calls.erase(job.number);
                subs.erase(job.number);
                break;
            }
        }
        for (auto& [_, call] : calls) call.cancel();
        calls.clear();
        subs.clear();
    }

private:
    // From here on it can not be taken back.
    bool isWanted()
    {
        const std::lock_guard<std::mutex> lock(mu);
        making = 0;
        return !unwanted && !closing;
    }
    void answer(Number number, Result<Bytes> said)
    {
        window->post([number, said = std::move(said)](RuntimeLane& w) { w.answer(number, said); });
    }

    void call(const Job& job)
    {
        const auto left = limits.answer - std::chrono::duration_cast<milliseconds>(Clock::now() - job.since);
        if (left < limits.least) {
            if (isWanted()) answer(job.number, logos::sdk::unexpected(noAnswer()));
            return;
        }
        auto call = set.prepare_rc_raw(job.name, job.params, static_cast<std::uint64_t>(left.count()),
            logos::sdk::CompletionCallback([weak = weak_from_this(), number = job.number](Result<Bytes> said) {
                const auto lane = weak.lock();
                if (!lane) return;
                lane->put({Do::End, number});
                lane->answer(number, std::move(said));
            }), false);
        if (!isWanted()) return;  // and released here
        if (!call) return answer(job.number, logos::sdk::unexpected(std::move(call).error()));
        if (auto sent = call->submit(); !sent) return answer(job.number, logos::sdk::unexpected(std::move(sent).error()));
        calls.emplace(job.number, std::move(*call));
    }

    void subscribe(const Job& job)
    {
        auto sub = set.subscribe_rc_raw(
            job.name,
            [here = window, number = job.number](Bytes payload) {
                here->post([number, payload = std::move(payload)](RuntimeLane& w) {
                    if (const auto it = w.m_listeners.find(number); it != w.m_listeners.end()) {
                        const auto told = it->second;
                        told->heard(payload);
                    }
                });
            },
            [here = window, number = job.number](ErrorCode why) {
                here->post([number, why](RuntimeLane& w) {
                    const auto it = w.m_listeners.find(number);
                    if (it == w.m_listeners.end()) return;
                    const auto told = it->second;
                    w.unsubscribe(number);
                    told->ended(why);
                });
            });
        if (!isWanted()) return;  // and ended here
        Result<void> is;
        if (sub) subs.emplace(job.number, std::move(*sub));
        else is = logos::sdk::unexpected(std::move(sub).error());
        window->post([number = job.number, is = std::move(is)](RuntimeLane& w) {
            const auto it = w.m_listeners.find(number);
            if (it == w.m_listeners.end()) return;
            const auto told = it->second;
            if (!is) w.m_listeners.erase(it);
            told->taken(is);
        });
    }
};

RuntimeLane::RuntimeLane(const logos::sdk::RouteSet& set, LaneLimits limits)
    : m_limits(limits)
    , m_here(std::make_shared<Mailbox<RuntimeLane>>(this))
    , m_lane(std::make_shared<Lane>(set, limits, m_here))
    , m_thread([lane = m_lane] { lane->run(); })
{
}

RuntimeLane::Number RuntimeLane::call(std::string method, Bytes params, Answer then)
{
    const Number number = ++m_last;
    m_calls.emplace(number, std::move(then));
    m_lane->put({Lane::Do::Call, number, std::move(method), std::move(params), Clock::now()});
    // Whatever logosd does, and also when the lane never came to it. The timer runs on after the answer, and Windows gives a process 16
    // precise ones in all: with those a few calls would take them from everybody else in the window, the sheets' wait before a yes too.
    QTimer::singleShot(m_limits.answer + m_limits.grace, Qt::CoarseTimer, this, [this, number] {
        if (!m_calls.contains(number)) return;
        if (!m_lane->takeBack(number)) m_lane->put({Lane::Do::Cancel, number});
        answer(number, logos::sdk::unexpected(noAnswer()));
    });
    return number;
}

void RuntimeLane::answer(Number call, const Result<Bytes>& said)
{
    const auto it = m_calls.find(call);
    if (it == m_calls.end()) return;
    const Answer then = std::move(it->second);
    m_calls.erase(it);
    if (then) then(said);  // the last thing here: it may end the lane
}

bool RuntimeLane::takeBack(Number call)
{
    if (!m_lane->takeBack(call)) return false;
    m_calls.erase(call);
    return true;
}

void RuntimeLane::giveUp(Number call)
{
    if (takeBack(call)) return;
    m_calls.erase(call);
    m_lane->put({Lane::Do::Cancel, call});
}

RuntimeLane::Number RuntimeLane::subscribe(std::string event, Listener told)
{
    const Number number = ++m_last;
    m_listeners.emplace(number, std::make_shared<const Listener>(std::move(told)));
    m_lane->put({Lane::Do::Subscribe, number, std::move(event)});
    return number;
}

void RuntimeLane::unsubscribe(Number subscription)
{
    if (m_listeners.erase(subscription) == 0) return;
    if (!m_lane->takeBack(subscription)) m_lane->put({Lane::Do::End, subscription});
}

void RuntimeLane::later(std::function<void()> work)
{
    m_lane->put({.what = Lane::Do::Work, .work = std::move(work)});
}

void RuntimeLane::close()
{
    if (!m_thread.joinable()) return;
    m_here->close();
    m_lane->close();
    m_thread.join();
    m_calls.clear();
    m_listeners.clear();
}

}  // namespace logos::shell

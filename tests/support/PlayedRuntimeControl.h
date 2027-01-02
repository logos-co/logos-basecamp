#pragma once
// Runtime Control that is played for the shell module, with one module instance that is started, stopped and recovered as the Runtime does
// it: each change gives a new revision, a start gives a new wish, and a request that names an old revision changes nothing. Its list
// comes in pages of 100 records, all of them from the moment of the first. As logosd it keeps the lists with a further page, the last eight
// that were used, whether they have been read to their end or not. [SPEC RUNTIME §9.1, §9.3]

#include <logos/sdk/cbor.hpp>
#include <logos/sdk/consumer.hpp>

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace played {

class RuntimeControl {
public:
    using Bytes = std::vector<std::uint8_t>;
    using Value = ::logos::sdk::cbor::Value;

    // The instance. In `before`, and nowhere else once the test has begun, it may be changed from outside.
    struct Module {
        std::string instance = "m-0123-2", module = "notes_ui_view", state = "unloaded";
        std::uint64_t revision = 1;
        std::optional<std::uint64_t> wish;
        int others = 0;   // so many instances stand before it in the list
        std::string othersAre = "unloaded";
        const char* refuses = nullptr;   // "not ready" to each start, in these words

        void started() {   // by somebody's command
            wish = ++revision;
            comesTo("ready");
        }
        void stopped() {
            wish.reset();
            comesTo("unloaded");
        }
        void comesTo(std::string next) {   // by the Runtime itself, whose tries keep the wish
            state = std::move(next);
            ++revision;
        }
    };

    explicit RuntimeControl(Module module) : m_module(std::move(module)), m_thread([this]() { run(); }) {
        m_vtable.abi_version = LOGOS_RUNTIME_CONTROL_VTABLE_ABI_VERSION;
        m_vtable.struct_size = sizeof(m_vtable);
        // The SDK takes no binding that lacks an operation. Nobody here calls these.
        m_vtable.call = [](const logos_runtime_control_binding_t*, const char*, const std::uint8_t*, std::size_t, std::uint8_t**, std::size_t*) {
            return result(LOGOS_ERR_MODULE);
        };
        m_vtable.subscribe = [](const logos_runtime_control_binding_t* b, const char*, logos_event_handler_t, void*, logos_subscription_id_t* out) {
            static std::atomic<logos_subscription_id_t> last{0};
            static_cast<RuntimeControl*>(b->state)->goesInto("subscribe");
            *out = ++last;
            return result(LOGOS_OK);
        };
        m_vtable.unsubscribe = [](const logos_runtime_control_binding_t* b, logos_subscription_id_t) {
            static_cast<RuntimeControl*>(b->state)->goesInto("unsubscribe");
            return result(LOGOS_OK);
        };
        m_vtable.materialize_route = [](const logos_runtime_control_binding_t*, const char*, const std::uint8_t[32], const std::uint8_t*,
                                        std::size_t, logos_route_handle_t*) { return result(LOGOS_ERR_NOT_READY); };
        m_vtable.connect_remote = [](const logos_runtime_control_binding_t*, const std::uint8_t*, std::size_t, const std::uint8_t[32],
                                     logos_runtime_control_binding_t*) { return result(LOGOS_ERR_NOT_READY); };
        m_vtable.release = [](logos_runtime_control_binding_t*) {};
        m_vtable.release_response = [](const logos_runtime_control_binding_t*, std::uint8_t*, std::size_t) {};
        m_vtable.observe_subscription_end = [](const logos_runtime_control_binding_t*, logos_subscription_end_handler_t, void*) {
            return result(LOGOS_OK);
        };
        m_vtable.prepare_call = [](const logos_runtime_control_binding_t* b, const char* method, const std::uint8_t* params, std::size_t len,
                                   const logos_async_options_t*, const logos_async_callbacks_t* cb, logos_async_call_t* out) {
            auto call = std::make_shared<Call>();
            call->to = static_cast<RuntimeControl*>(b->state);
            call->to->goesInto("prepare");
            call->method = method;
            if (len > 0) call->params.assign(params, params + len);
            call->cb = *cb;
            *out = logos_async_call_t{calls(), new std::shared_ptr<Call>(std::move(call))};
            return result(LOGOS_OK);
        };
        binding = logos_runtime_control_binding_t{&m_vtable, this};
    }
    ~RuntimeControl() {
        {
            const std::lock_guard<std::mutex> lock(m_mu);
            m_ends = true;
            m_held.clear();
        }
        m_cv.notify_all();
        m_let.notify_all();
        m_thread.join();
    }
    RuntimeControl(const RuntimeControl&) = delete;
    RuntimeControl& operator=(const RuntimeControl&) = delete;

    logos_runtime_control_binding_t binding{};

    // What happens right before the next question of this kind is answered; one for each question, in their order.
    void before(const std::string& method, std::function<void(Module&)> happens) {
        const std::lock_guard<std::mutex> lock(m_mu);
        m_before.push_back({method, std::move(happens)});
    }
    // The next question of this kind fails without a word from the Runtime, or the one after so many others.
    void failNext(const std::string& method, int after = 0) {
        const std::lock_guard<std::mutex> lock(m_mu);
        m_failing.push_back({method, after});
    }
    Module now() {
        const std::lock_guard<std::mutex> lock(m_mu);
        return m_module;
    }
    int asked(const std::string& method) {
        const std::lock_guard<std::mutex> lock(m_mu);
        return static_cast<int>(std::count(m_asked.begin(), m_asked.end(), method));
    }
    // logosd stands still: from now on this operation of the binding does not return ("prepare", "release", "subscribe", "unsubscribe"),
    // or, with "answers", what was submitted gets no answer.
    void hold(const std::string& what) {
        const std::lock_guard<std::mutex> lock(m_mu);
        m_held.insert(what);
    }
    void letGo(const std::string& what = {}) {   // all of it, or this
        {
            const std::lock_guard<std::mutex> lock(m_mu);
            if (what.empty()) m_held.clear();
            else m_held.erase(what);
        }
        m_let.notify_all();
        m_cv.notify_all();
    }
    // The threads that wait in the operation that is held.
    int waiting() {
        const std::lock_guard<std::mutex> lock(m_mu);
        return m_waiting;
    }
    // How often an operation of the binding was called, "submit" and "cancel" too.
    int called(const std::string& what) {
        const std::lock_guard<std::mutex> lock(m_mu);
        return m_called[what];
    }
    // All the questions, in the order in which they came.
    std::vector<std::string> asked() {
        const std::lock_guard<std::mutex> lock(m_mu);
        return m_asked;
    }
    // The stops that were taken, not the refused ones.
    int stops() {
        const std::lock_guard<std::mutex> lock(m_mu);
        return static_cast<int>(m_stopped.size());
    }
    std::vector<std::string> stopped() {   // the instances that they named
        const std::lock_guard<std::mutex> lock(m_mu);
        return m_stopped;
    }

private:
    struct Call {
        RuntimeControl* to = nullptr;
        std::string method;
        Bytes params;
        logos_async_callbacks_t cb{};
        bool answered = false, released = false;
    };
    struct Happens {
        std::string method;
        std::function<void(Module&)> what;
    };
    struct Answer {
        logos_error_code_t code = LOGOS_OK;
        Value says = Value::map({});
        const char* message = nullptr;
    };

    static logos_result_t result(logos_error_code_t code) { return logos_result_t{code, nullptr, nullptr, 0}; }
    static std::shared_ptr<Call>& of(logos_async_call_t* c) { return *static_cast<std::shared_ptr<Call>*>(c->state); }
    static ::logos::sdk::cbor::Entry field(const char* name, Value v) { return {Value::text(name), std::move(v)}; }

    static const logos_async_call_vtable_t* calls() {
        static const logos_async_call_vtable_t vt{
            LOGOS_ASYNC_CALL_ABI_VERSION, sizeof(logos_async_call_vtable_t),
            [](logos_async_call_t* c) { of(c)->to->post(of(c), false); },
            [](logos_async_call_t* c) { of(c)->to->post(of(c), true); },
            [](logos_async_call_t* c) {
                RuntimeControl& to = *of(c)->to;
                to.goesInto("release");
                {
                    std::unique_lock<std::mutex> lock(to.m_mu);
                    of(c)->released = true;
                    // [SPEC INTERFACE] It returns only when no callback of the call runs any more. All of them run on the one thread.
                    if (std::this_thread::get_id() != to.m_thread.get_id()) to.m_idle.wait(lock, [&to]() { return !to.m_busy; });
                }
                delete static_cast<std::shared_ptr<Call>*>(c->state);
                c->state = nullptr;
            }};
        return &vt;
    }
    static Value record(const Module& m) {
        std::vector<::logos::sdk::cbor::Entry> execution{field("intent", Value::text(m.wish ? "requested" : "stopped")),
                                                        field("revision", Value::uint(m.revision))};
        if (m.wish) execution.push_back(field("intent_revision", Value::uint(*m.wish)));
        return Value::map({field("instance", Value::text(m.instance)), field("module", Value::text(m.module)),
                           field("mode", Value::text("direct")), field("state", Value::text(m.state)),
                           field("execution", Value::map(std::move(execution)))});
    }
    static Value other(int i, const std::string& state) {
        Module m;
        m.state = state;
        m.instance = "m-0000-" + std::to_string(i);
        m.module = "another_" + std::to_string(i);
        return record(m);
    }
    void goesInto(const std::string& what) {
        std::unique_lock<std::mutex> lock(m_mu);
        ++m_called[what];
        ++m_waiting;
        m_let.wait(lock, [&]() { return !m_held.contains(what); });
        --m_waiting;
    }
    void post(std::shared_ptr<Call> call, bool cancelled) {
        {
            const std::lock_guard<std::mutex> lock(m_mu);
            ++m_called[cancelled ? "cancel" : "submit"];
            m_calls.push_back({std::move(call), cancelled});
        }
        m_cv.notify_all();
    }
    void run() {
        std::unique_lock<std::mutex> lock(m_mu);
        while (true) {
            m_cv.wait(lock, [this]() { return m_ends || (!m_calls.empty() && !m_held.contains("answers")); });
            if (m_calls.empty()) return;
            const auto [call, cancelled] = std::move(m_calls.front());
            m_calls.pop_front();
            if (call->answered || call->released) continue;
            call->answered = true;
            const Answer a = cancelled ? Answer{LOGOS_ERR_CANCELLED} : answer(*call);
            m_busy = true;
            lock.unlock();
            logos_result_t r = result(a.code);
            r.message = a.message;
            auto* bytes = a.code == LOGOS_OK ? new Bytes(::logos::sdk::cbor::encode(a.says)) : nullptr;
            logos_response_owner_t owner{};
            if (bytes) {
                owner.state = bytes;
                owner.release = [](void* p) { delete static_cast<Bytes*>(p); };
            }
            call->cb.complete(call->cb.user_data, r, bytes ? bytes->data() : nullptr, bytes ? bytes->size() : 0, owner);
            lock.lock();
            m_busy = false;
            m_idle.notify_all();
        }
    }
    // Under the lock.
    Answer answer(const Call& call) {
        m_asked.push_back(call.method);
        const auto same = [&call](const Happens& h) { return h.method == call.method; };
        if (const auto it = std::find_if(m_before.begin(), m_before.end(), same); it != m_before.end()) {
            const auto happens = std::move(it->what);
            m_before.erase(it);
            happens(m_module);
        }
        const auto fails = std::find_if(m_failing.begin(), m_failing.end(), [&call](const auto& f) { return f.first == call.method; });
        if (fails != m_failing.end() && fails->second-- == 0) {
            m_failing.erase(fails);
            return {LOGOS_ERR_TIMEOUT};
        }
        Module& m = m_module;
        if (call.method == "list_modules") {
            const auto request = ::logos::sdk::cbor::decode(call.params);
            const Value* cursor = request ? request->find("cursor") : nullptr;
            const std::string of = cursor ? std::string(cursor->text_view()) : std::to_string(m_listsMade++) + ":0";
            const auto colon = of.find(':');
            const int number = std::stoi(of.substr(0, colon)), from = std::stoi(of.substr(colon + 1));
            const auto kept = std::find_if(m_lists.begin(), m_lists.end(), [number](const auto& list) { return list.first == number; });
            if (cursor && kept == m_lists.end()) return {LOGOS_ERR_INVALID_PARAMS, {}, "the cursor is not valid"};
            const Module then = cursor ? kept->second : m;
            const int all = then.others + 1;
            if (cursor) m_lists.erase(kept);
            if (cursor || all > 100) m_lists.emplace_back(number, then);   // the one that was used last is the last
            if (m_lists.size() > 8) m_lists.pop_front();
            std::vector<Value> page;
            for (int i = from; i < all && i < from + 100; ++i) page.push_back(i < then.others ? other(i, then.othersAre) : record(then));
            std::vector<::logos::sdk::cbor::Entry> says{field("modules", Value::array(std::move(page)))};
            if (from + 100 < all) says.push_back(field("next_cursor", Value::text(of.substr(0, colon + 1) + std::to_string(from + 100))));
            return {LOGOS_OK, Value::map(std::move(says))};
        }
        const auto asked = ::logos::sdk::cbor::decode(call.params);
        if (const Value* expected = asked->find("expected_execution_revision"); expected && expected->arg() != m.revision)
            return {LOGOS_OK, Value::map({field("error", Value::map({field("code", Value::text("stale-revision")),
                                                                     field("current_revision", Value::uint(m.revision))}))})};
        const bool runs = m.state == "loaded" || m.state == "ready";
        if (m.refuses && (call.method == "start_module" || call.method == "recover_module")) return {LOGOS_ERR_NOT_READY, {}, m.refuses};
        if (call.method == "stop_module") {
            m_stopped.emplace_back(asked->find("instance")->text_view());
            if (m.wish) m.stopped();
        } else if (call.method == "start_module") {
            if (!runs) m.started();
        } else if (call.method == "recover_module") {
            if (!m.wish) return {LOGOS_ERR_NOT_READY, {}, "the execution intent is not requested"};
            if (runs) return {LOGOS_ERR_NOT_READY, {}, "the module instance is ready"};
            m.comesTo("ready");
        } else {
            return {LOGOS_ERR_METHOD_NOT_FOUND};
        }
        return {LOGOS_OK, Value::map({field("instance", Value::text(m.instance)), field("module", Value::text(m.module)),
                                      field("state", Value::text(m.state))})};
    }

    Module m_module;
    std::mutex m_mu;
    std::condition_variable m_cv, m_idle, m_let;
    std::set<std::string> m_held;
    std::map<std::string, int> m_called;
    int m_waiting = 0;
    std::deque<std::pair<std::shared_ptr<Call>, bool>> m_calls;
    std::vector<Happens> m_before;
    std::vector<std::pair<std::string, int>> m_failing;
    std::vector<std::string> m_asked;
    std::deque<std::pair<int, Module>> m_lists;   // the kept ones: the number of each, and what it was made from
    int m_listsMade = 0;
    std::vector<std::string> m_stopped;
    bool m_busy = false, m_ends = false;
    logos_runtime_control_vtable_t m_vtable{};
    std::thread m_thread;   // last: it uses the others
};

}  // namespace played

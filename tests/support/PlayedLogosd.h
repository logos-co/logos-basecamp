#pragma once
// A logosd that is played over `logosctl.sock`, on every system: it answers when the test lets it, and keeps what it was asked.

#undef NDEBUG
#if defined(_WIN32)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#include <afunix.h>
#include <windows.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <unistd.h>
#endif

#include "lcn/DaemonCtlClient.h"

#include <logos/sdk/cbor.hpp>

#include <QCoreApplication>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QThread>

#include <algorithm>
#include <atomic>
#include <cassert>
#include <condition_variable>
#include <csignal>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <iostream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

namespace played {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

#if defined(_WIN32)
using Socket = SOCKET;
inline bool isBad(Socket s) { return s == INVALID_SOCKET; }
inline void closeSocket(Socket s) { ::shutdown(s, SD_BOTH); ::closesocket(s); }
#else
using Socket = int;
inline bool isBad(Socket s) { return s < 0; }
inline void closeSocket(Socket s) { ::shutdown(s, SHUT_RDWR); ::close(s); }
#endif

inline Entry field(const char* name, Value v) { return Entry{Value::text(name), std::move(v)}; }

inline Socket listenAt(const std::string& path) {
    const Socket s = ::socket(AF_UNIX, SOCK_STREAM, 0);
    assert(!isBad(s));
    sockaddr_un addr{};
    addr.sun_family = AF_UNIX;
    assert(path.size() < sizeof(addr.sun_path));
    std::memcpy(addr.sun_path, path.c_str(), path.size() + 1u);
    assert(::bind(s, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0);
#if !defined(_WIN32)
    assert(::chmod(path.c_str(), 0600) == 0);
#endif
    assert(::listen(s, 8) == 0);
    return s;
}

// A program that takes connections and says nothing: who asks it waits as long as they are willing to.
class Silent {
public:
    explicit Silent(const QString& path) : m_path(QDir::toNativeSeparators(path).toStdString()), m_listen(listenAt(m_path)) {}
    ~Silent() {
        closeSocket(m_listen);
        QFile::remove(QString::fromStdString(m_path));
    }
    Silent(const Silent&) = delete;
    Silent& operator=(const Silent&) = delete;

private:
    std::string m_path;
    Socket m_listen;
};

// What a start of a module comes to, and why. With `underWay` somebody else has begun one, which ends after that many readings.
struct Start {
    std::string state = "ready", failure, reason;
    int underWay = 0;
};

// Answers `daemon-info`, `list_modules` with the modules that run (one app's view, until the test says otherwise), a start with the state
// that it ends in, `get_readiness` with that state and why, and everything else with an empty map. An answer that is held is the one from
// when the question came.
class Logosd {
public:
    explicit Logosd(const QString& path) {
#if !defined(_WIN32)
        ::signal(SIGPIPE, SIG_IGN);   // who asked may be gone when the answer goes
#endif
        m_path = QDir::toNativeSeparators(path).toStdString();
        m_listen = listenAt(m_path);
        m_accepts = std::thread([this]() {
            while (true) {
                const Socket c = ::accept(m_listen, nullptr, nullptr);
                if (m_ends || isBad(c)) {
                    if (!isBad(c)) closeSocket(c);
                    return;
                }
                m_each.emplace_back([this, c]() { serve(c); closeSocket(c); });
            }
        });
    }
    ~Logosd() {
        m_ends = true;
        letAnswer();
        std::string err;
        (void)logos::lcn::DaemonCtlClient(m_path).daemonInfo(&err, 1000);   // wakes accept()
        m_accepts.join();
        closeSocket(m_listen);
        for (auto& t : m_each) t.join();
        QFile::remove(QString::fromStdString(m_path));
    }

    void hold() {
        std::lock_guard<std::mutex> lock(m_mu);
        m_held = true;
    }
    // Only the next question waits; the ones after it are answered.
    void holdNext() {
        std::lock_guard<std::mutex> lock(m_mu);
        m_next = m_oneHeld = true;
    }
    // Only this question waits, each time that it comes.
    void holdEach(std::string what) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_heldOne = std::move(what);
    }
    void setModules(std::vector<std::string> modules) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_modules = std::move(modules);
    }
    // An instance that the Package Manager made, which does not run. It is called otherwise than its module. That it came with a package is
    // not in the Runtime's list (`module_record` has no such field), so it is not in this one: only its execution summary says it.
    void addInstance(const std::string& instance, const std::string& module, const std::string& package = {}, const std::string& version = {}) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_made.push_back({instance, module, package, version});
    }
    // From now on its list, and `get_readiness`, say of these instances what runs, and a start of one that runs changes nothing.
    void listsWhatRuns() {
        std::lock_guard<std::mutex> lock(m_mu);
        m_saysWhatRuns = true;
    }
    void stopsTake(int ms) {   // and until then a module is stopping, and its start is refused
        std::lock_guard<std::mutex> lock(m_mu);
        m_stopTakes = std::chrono::milliseconds(ms);
    }
    void starts(const std::string& module) {   // by somebody else's command
        std::lock_guard<std::mutex> lock(m_mu);
        m_runs[module].starts();
    }
    void ends(const std::string& module) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_runs[module].ends();
    }
    bool runs(const std::string& module) {
        std::lock_guard<std::mutex> lock(m_mu);
        return m_runs[module].wish.has_value();
    }
    std::vector<std::string> did() {   // the starts and stops that came over its socket, each with its module
        std::lock_guard<std::mutex> lock(m_mu);
        return m_did;
    }
    void takeInstance(const std::string& instance) {
        std::lock_guard<std::mutex> lock(m_mu);
        std::erase_if(m_made, [&](const Made& m) { return m.instance == instance; });
    }
    void setState(std::string state) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_state = std::move(state);
    }
    // Until then a start ends in `ready`.
    void startsAs(const std::string& module, Start start) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_starts[module] = std::move(start);
    }
    // The Runtime refuses each start of it: "not now", or with another code, after which nobody asks again.
    void refuses(const std::string& module, std::uint64_t code = 8u) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_refused = module;
        m_refusedWith = code;
    }
    // What somebody else does right before the next question of this kind is answered: a start of this module by command, with a wish of its
    // own, or a try of logosd's, which keeps the wish.
    void beforeNext(const std::string& what, const std::string& module, bool byCommand, Start start = {}) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_between = [this, what, module, byCommand, start](const std::string& asked) {
            if (asked != what) return false;
            m_starts[module] = start;
            Run& run = m_runs[module];
            if (byCommand) run.wish = run.revision + 1u;
            run.revision += 2u;
            return true;
        };
    }
    // `daemon-info` says that it keeps states, and `kept-states` has these. Before, it knows neither that nor `upgrade-instance`.
    void keepsStates(std::vector<Value> states) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_kept = std::move(states);
    }
    void keepsNoStates() {
        std::lock_guard<std::mutex> lock(m_mu);
        m_kept.reset();
    }
    // The next `upgrade-instance`, in place of a move to the instance m-moved: this outcome, and whether it moved the state all the same.
    void nextMove(Value outcome, bool isDone = false) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_move = std::pair{std::move(outcome), isDone};
    }
    // The last question of this kind as it came, a map.
    Value lastAsked(const std::string& what) {
        std::lock_guard<std::mutex> lock(m_mu);
        const auto it = m_commands.find(what);
        return it == m_commands.end() ? Value::map({}) : it->second;
    }
    // The next questions of this kind get no answer: their connection just ends. The Runtime can have done what they ask for all the same.
    void noAnswerTo(const std::string& what, bool isDone, int times = 1) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_silent = what;
        m_silentTimes = times;
        m_silentIsDone = isDone;
    }
    // Each question of this kind is answered with this, and nothing is done.
    void answers(std::string what, Value with) {
        std::lock_guard<std::mutex> lock(m_mu);
        m_always = std::pair{std::move(what), std::move(with)};
    }
    std::vector<std::string> retired() {
        std::lock_guard<std::mutex> lock(m_mu);
        return m_retired;
    }
    std::vector<std::string> stopped() {   // the instances, without the stops that named an old revision
        std::lock_guard<std::mutex> lock(m_mu);
        return m_stopped;
    }
    void letAnswer() {
        {
            std::lock_guard<std::mutex> lock(m_mu);
            m_held = m_oneHeld = false;
            m_heldOne.clear();
        }
        m_let.notify_all();
    }
    std::atomic<int> refusals{0};   // the next questions are refused, as with all of logosd's connections taken
    void isBusyFor(std::string what, int times) {   // the next ones of this kind
        std::lock_guard<std::mutex> lock(m_mu);
        m_busyFor = std::pair{std::move(what), times};
    }
    int asked() {
        std::lock_guard<std::mutex> lock(m_mu);
        return static_cast<int>(m_asked.size());
    }
    int asked(const std::string& what) {
        std::lock_guard<std::mutex> lock(m_mu);
        return static_cast<int>(std::count(m_asked.begin(), m_asked.end(), what));
    }
    // How long this may take, as who asked last has said it: 0 when they have not, -1 when nobody has asked.
    std::int64_t deadlineOf(const std::string& what) {
        std::lock_guard<std::mutex> lock(m_mu);
        const auto it = m_deadlines.find(what);
        return it == m_deadlines.end() ? -1 : it->second;
    }
    void forgetDeadlines() {
        std::lock_guard<std::mutex> lock(m_mu);
        m_deadlines.clear();
    }

private:
    static bool readAll(Socket s, std::uint8_t* to, std::size_t n) {
        while (n > 0u) {
            const auto got = ::recv(s, reinterpret_cast<char*>(to), static_cast<int>(n), 0);
            if (got <= 0) return false;
            to += got;
            n -= static_cast<std::size_t>(got);
        }
        return true;
    }
    // The Runtime's answers about one module: a start says how it ended and not why, and a stop clears what is known of it.
    Value aboutModule(const std::string& what, const Value* params) {
        const auto asked = logos::sdk::cbor::decode(params->data());
        const std::string module(asked->find("module")->text_view());
        std::lock_guard<std::mutex> lock(m_mu);
        const Value* named = asked->find("instance");
        const std::string instance = named ? std::string(named->text_view()) : module;
        std::vector<Entry> says{field("instance", Value::text(instance)), field("module", Value::text(module))};
        if (m_between && m_between(what)) m_between = {};
        const auto stop = std::find(m_stopped.rbegin(), m_stopped.rend(), instance);
        Start& start = m_starts[module];
        // [SPEC RUNTIME §9.3] A start gives the module a new wish to run, and each change a new revision. A module that fails or is being
        // started has been started by somebody.
        Run& run = m_runs[module];
        const bool isNew = !run.wish && stop == m_stopped.rend() && (start.state == "error" || start.underWay > 0);
        const bool isStart = what == "start_module" && start.underWay == 0 && !(m_saysWhatRuns && run.wish);
        if (isNew || isStart) run.starts();
        if (what != "get_readiness") m_did.push_back(what + " " + module);
        if (what == "stop_module") {
            const Value* expected = asked->find("expected_execution_revision");
            if (expected && expected->arg() != run.revision)
                return Value::map({field("error", Value::map({field("code", Value::text("stale-revision")),
                                                               field("current_revision", Value::uint(run.revision))}))});
            run.ends();
            run.endsAt = std::chrono::steady_clock::now() + m_stopTakes;
            m_stopped.push_back(instance);
            says.push_back(field("state", Value::text("stopping")));
        } else if (what == "get_readiness" && run.isEnding()) {
            says.push_back(field("state", Value::text("stopping")));
        } else if (what == "get_readiness" && (m_saysWhatRuns ? !run.wish : stop != m_stopped.rend())) {
            says.push_back(field("state", Value::text("unloaded")));
        } else if (what == "get_readiness" && start.underWay > 0) {
            --start.underWay;
            says.push_back(field("state", Value::text("loaded")));
        } else if (what == "get_readiness") {
            says.push_back(field("state", Value::text(start.state)));
            if (!start.failure.empty()) says.push_back(field("failure", Value::text(start.failure)));
            if (!start.reason.empty()) says.push_back(field("reason", Value::text(start.reason)));
        } else {
            says.push_back(field("state", Value::text(start.underWay > 0 ? "loaded" : start.state)));
        }
        if (what == "get_readiness") {
            std::vector<Entry> execution{field("intent", Value::text(run.wish ? "requested" : "stopped")), field("revision", Value::uint(run.revision))};
            if (run.wish) execution.push_back(field("intent_revision", Value::uint(*run.wish)));
            says.push_back(field("execution", Value::map(std::move(execution))));
        }
        return Value::map(std::move(says));
    }
    // [SPEC RUNTIME §9.3] The Runtime's answers about an instance that the Package Manager made: its execution, and its retirement, which
    // names the revision and takes the instance out of the list.
    Value aboutInstance(const std::string& what, const Value* params) {
        const auto asked = logos::sdk::cbor::decode(params->data());
        const std::string instance(asked->find("target")->find("module_instance_id")->text_view());
        std::lock_guard<std::mutex> lock(m_mu);
        const auto made = std::find_if(m_made.begin(), m_made.end(), [&](const auto& m) { return m.instance == instance; });
        if (made == m_made.end()) return Value::map({});
        if (m_between && m_between(what)) m_between = {};
        const Run& run = m_runs[made->module];
        if (what == "retire_module") {
            if (asked->find("expected_execution_revision")->arg() != run.revision)
                return Value::map({field("error", Value::map({field("code", Value::text("stale-revision")),
                                                               field("current_revision", Value::uint(run.revision))}))});
            m_retired.push_back(instance);
            m_made.erase(made);
            return Value::map({});
        }
        const bool isStopped = std::find(m_stopped.begin(), m_stopped.end(), instance) != m_stopped.end();
        std::vector<Entry> says{field("execution", Value::map({field("intent", Value::text(run.wish ? "requested" : isStopped ? "stopped" : "uninitialized")),
                                                               field("revision", Value::uint(run.revision))})),
                                field("realization", Value::text(run.wish ? "current" : "absent")),
                                field("state", Value::text(run.wish ? "ready" : "unloaded"))};
        if (!made->package.empty())
            says.push_back(field("selection", Value::map({field("package", Value::map({field("package", Value::text(made->package)),
                                                                                        field("version", Value::text(made->version))}))})));
        return Value::map(std::move(says));
    }
    bool isRefused(const Value& params) {
        const auto asked = logos::sdk::cbor::decode(params.data());
        std::lock_guard<std::mutex> lock(m_mu);
        const std::string module(asked->find("module")->text_view());
        return m_runs[module].isEnding() || (!m_refused.empty() && module == m_refused);
    }
    void serve(Socket s) {
        std::uint8_t head[4]{};
        if (!readAll(s, head, 4u)) return;
        std::vector<std::uint8_t> body(logos::lcn::decodeFrameLength(head).value());
        if (!readAll(s, body.data(), body.size())) return;
        const auto message = logos::sdk::cbor::decode(body);
        const Value* command = message->find("command");
        std::string what(command->find("op")->text_view());
        if (what == "rc") what = std::string(command->find("method")->text_view());
        const bool refused = (refusals > 0 && refusals-- > 0) || [&] {
            std::lock_guard<std::mutex> lock(m_mu);
            return m_busyFor.first == what && m_busyFor.second-- > 0;
        }();
        const bool notNow = what == "start_module" && isRefused(*command->find("params"));
        std::vector<Value> modules;
        bool silent = false;
        {
            std::unique_lock<std::mutex> lock(m_mu);
            m_asked.push_back(what);
            m_commands.insert_or_assign(what, *command);
            silent = m_silent == what && m_silentTimes > 0;
            if (silent) --m_silentTimes;
            if (silent && !m_silentIsDone) return;
            const Value* deadline = command->find("deadline_ms");
            m_deadlines[what] = deadline ? std::int64_t(deadline->arg()) : 0;
            for (const std::string& m : m_modules)
                modules.push_back(Value::map({field("instance", Value::text(m)), field("module", Value::text(m)), field("state", Value::text(m_state))}));
            for (const Made& m : m_made)
                modules.push_back(Value::map({field("instance", Value::text(m.instance)), field("mode", Value::text("direct")),
                                              field("module", Value::text(m.module)),
                                              field("state", Value::text(m_saysWhatRuns && m_runs[m.module].wish ? "ready" : "unloaded"))}));
            const bool next = std::exchange(m_next, false);
            m_let.wait(lock, [this, next, &what] { return !m_held && !(next && m_oneHeld) && m_heldOne != what; });
        }
        Value result = Value::map({});
        std::optional<Value> instead;   // an outcome of the test's
        const auto always = [&] {
            std::lock_guard<std::mutex> lock(m_mu);
            return m_always && m_always->first == what ? std::optional<Value>(m_always->second) : std::nullopt;
        }();
        if (always) {
            result = *always;
        } else if (what == "daemon-info") {
            std::vector<Entry> info{field("runtime_instance_id", Value::text("the-runtime")), field("started_at_ms", Value::uint(4711u)),
                                    field("trust_revision", Value::uint(1u)), field("version", Value::text("played"))};
            std::lock_guard<std::mutex> lock(m_mu);
            if (m_kept) info.push_back(field("kept_states", Value::boolean(true)));
            result = Value::map(std::move(info));
        } else if (what == "kept-states") {
            std::lock_guard<std::mutex> lock(m_mu);
            result = Value::map({field("states", Value::array(m_kept.value_or(std::vector<Value>{})))});
        } else if (!refused && what == "upgrade-instance") {
            std::lock_guard<std::mutex> lock(m_mu);
            const auto move = std::exchange(m_move, {});
            if (move) instead = move->first;
            if (!move || move->second) m_made.push_back({"m-moved", std::string(command->find("module")->text_view()), {}, {}});
            result = Value::map({field("answer", Value::text("moved")), field("instance", Value::text("m-moved"))});
        } else if (what == "list_modules") {
            result = Value::map({field("modules", Value::array(std::move(modules)))});
        } else if (!refused && (what == "start_module" || what == "recover_module" || what == "stop_module" || what == "get_readiness")) {
            result = aboutModule(what, command->find("params"));
        } else if (!refused && (what == "get_execution_summary" || what == "retire_module")) {
            result = aboutInstance(what, command->find("params"));
        }
        if (silent) return;
        const Value outcome = instead  ? *instead
                              : refused ? Value::map({field("message", Value::text("every worker is busy")), field("reason", Value::text("busy")),
                                                    field("status", Value::text("refused"))})
                              : notNow ? Value::map({field("code", Value::uint(m_refusedWith)), field("message", Value::text("not now")),
                                                     field("status", Value::text("rc-error"))})
                                      : Value::map({field("result", Value::bytes(logos::sdk::cbor::encode(result))), field("status", Value::text("ok"))});
        const auto frame = logos::lcn::encodeFramedMessage(logos::sdk::cbor::encode(Value::map(
            {field("deployment", Value::text("production")), field("outcome", outcome), field("protocol", Value::text(logos::lcn::kCtlProtocol))})));
        for (std::size_t sent = 0u; sent < frame.size();) {
#if defined(MSG_NOSIGNAL)
            constexpr int kFlags = MSG_NOSIGNAL;
#else
            constexpr int kFlags = 0;
#endif
            const auto n = ::send(s, reinterpret_cast<const char*>(frame.data() + sent), static_cast<int>(frame.size() - sent), kFlags);
            if (n <= 0) return;   // who asked is gone
            sent += static_cast<std::size_t>(n);
        }
    }

    std::string m_path;
    Socket m_listen;
    std::atomic<bool> m_ends{false};
    std::mutex m_mu;
    std::condition_variable m_let;
    bool m_held = false, m_next = false, m_oneHeld = false;
    std::string m_heldOne;
    std::pair<std::string, int> m_busyFor;
    std::optional<std::pair<std::string, Value>> m_always;
    std::vector<std::string> m_modules{"basecamp_view"};
    std::string m_state = "ready";   // of each of them
    struct Made {
        std::string instance, module, package, version;
    };
    std::vector<Made> m_made;
    std::string m_refused;
    std::atomic<std::uint64_t> m_refusedWith{8u};
    std::string m_silent;
    int m_silentTimes = 0;
    bool m_silentIsDone = false;
    std::vector<std::string> m_asked;
    std::map<std::string, Value> m_commands;   // the last of each kind
    std::optional<std::vector<Value>> m_kept;
    std::optional<std::pair<Value, bool>> m_move;
    std::map<std::string, std::int64_t> m_deadlines;
    std::map<std::string, Start> m_starts;
    struct Run {
        std::uint64_t revision = 1;
        std::optional<std::uint64_t> wish;
        std::chrono::steady_clock::time_point endsAt{};
        bool isEnding() const { return std::chrono::steady_clock::now() < endsAt; }
        void starts() { wish = ++revision, ++revision; }
        void ends() { wish.reset(), ++revision; }
    };
    std::map<std::string, Run> m_runs;   // by module
    bool m_saysWhatRuns = false;
    std::chrono::milliseconds m_stopTakes{0};
    std::vector<std::string> m_did;
    std::function<bool(const std::string& asked)> m_between;
    std::vector<std::string> m_stopped, m_retired;
    std::thread m_accepts;
    std::vector<std::thread> m_each;
};

// What a session's own files say, as far as the shell reads them.
// With `views` the node is one whose apps' views logosd pairs, and there the shell verifies no package's view itself.
inline void makeSession(const QString& dir, bool packageManager, bool views = false) {
    assert(QDir(dir).mkpath(QStringLiteral("run")));
#if !defined(_WIN32)
    for (const QString& d : {dir, dir + QStringLiteral("/run")}) assert(::chmod(QFile::encodeName(d).constData(), 0700) == 0);
#endif
    std::vector<Entry> top;
    if (packageManager) top.push_back(field("package_manager", Value::map({})));
    if (views) top.push_back(field("ui_views", Value::map({})));
    const auto bytes = logos::sdk::cbor::encode(Value::map(std::move(top)));
    QFile config(dir + QStringLiteral("/daemon-config.cbor"));
    const bool written = config.open(QIODevice::WriteOnly) &&
                         config.write(reinterpret_cast<const char*>(bytes.data()), qint64(bytes.size())) == qint64(bytes.size());
    assert(written);
    config.setPermissions(QFileDevice::ReadOwner | QFileDevice::WriteOwner);
}

template <class Is>
void until(const char* what, Is is, int most = 20000) {
    QElapsedTimer t;
    t.start();
    while (!is()) {
        if (t.elapsed() > most) {
            std::cerr << "not within " << most << " ms: " << what << "\n";
            std::abort();
        }
        QCoreApplication::processEvents(QEventLoop::AllEvents, 20);
        QThread::msleep(2);
    }
}

inline void letRun(int ms) {
    QElapsedTimer t;
    t.start();
    until("time", [&] { return t.elapsed() >= ms; });
}

}  // namespace played

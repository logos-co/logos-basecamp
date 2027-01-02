#include "ShellRuntimeAdapter.h"
#include "SharedWindowOpening.h"

#include "../app/lcn/LateStop.h"
#include "../app/lcn/ModuleList.h"
#include "../app/lcn/WindowRestart.h"
#include "../app/lcn/WorkerThreads.h"

#include <QCoreApplication>
#include <QDebug>
#include <QFile>
#include <QMetaObject>
#include <QPointer>

#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <thread>
#include <utility>

namespace logos::shell {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Kind;
using logos::sdk::cbor::Value;

std::string textField(const Value& m, std::string_view key) {
    if (const Value* v = m.find(key); v && v->is(Kind::Text)) {
        return std::string(v->text_view());
    }
    return {};
}

// [SPEC RUNTIME §9.3] `get_self_response = { consumer: { runtime_instance_id, module_instance_id } }`.
std::string extractSelfRuntimeId(const Value& m) {
    if (const Value* cons = m.find("consumer"); cons && cons->is(Kind::Map)) {
        const std::string rt = textField(*cons, "runtime_instance_id");
        if (!rt.empty()) return rt;
    }
    return textField(m, "runtime_instance_id");
}

}  // namespace

ShellRuntimeAdapter::ShellRuntimeAdapter(const logos::sdk::Services& services,
                                         std::string ctlSocketPath,
                                         std::string nodeMode,
                                         QObject* parent,
                                         bool useFormBGroup)
    : ShellRuntimeAdapter(logos::sdk::RouteSet::create(services), std::move(ctlSocketPath), std::move(nodeMode), parent, useFormBGroup) {}

ShellRuntimeAdapter::ShellRuntimeAdapter(logos::sdk::RouteSet routes,
                                         std::string ctlSocketPath,
                                         std::string nodeMode,
                                         QObject* parent,
                                         bool useFormBGroup,
                                         AdapterLimits limits)
    : QObject(parent),
      m_limits(limits),
      m_routes(std::move(routes)),
      m_ctl(std::move(ctlSocketPath)),
      m_nodeMode(std::move(nodeMode)),
      m_useFormBGroup(useFormBGroup) {
    m_quitLimit.setSingleShot(true);
    connect(&m_quitLimit, &QTimer::timeout, this, &ShellRuntimeAdapter::quitWithoutTheStops);
}

ShellRuntimeAdapter::~ShellRuntimeAdapter() {
    shutdown();
}

void ShellRuntimeAdapter::startAsyncDiscovery() {
    if (m_shuttingDown.load(std::memory_order_acquire)) return;

    // 1. Resolve our own Runtime ID via async `get_self` (never sync in init!).
    submitRcCall("get_self", Value::map({}),
                 [this](bool ok, std::vector<std::uint8_t> bytes, std::string err) {
                     if (!ok) {
                         qWarning().noquote() << "basecamp_shell: get_self failed:"
                                              << QString::fromStdString(err);
                         return;
                     }
                     auto dec = logos::sdk::cbor::decode(bytes);
                     if (dec && dec->is(Kind::Map)) {
                         const std::string rtId = extractSelfRuntimeId(*dec);
                         if (!rtId.empty()) {
                             {
                                 std::lock_guard<std::mutex> lock(m_mu);
                                 m_localRuntimeId = rtId;
                             }
                             emit localRuntimeIdResolved(QString::fromStdString(rtId));
                         }
                     }
                 });

    // 2. Subscribe to live Runtime Control events (`S1` bounded RC subscriptions).
    startSubscriptions();

    // 3. Initial module inventory snapshot.
    refreshModulesAsync();
}

void ShellRuntimeAdapter::shutdown() {
    if (m_shuttingDown.exchange(true, std::memory_order_acq_rel)) return;

    m_quitLimit.stop();
    m_intents.reset();
    m_events.reset();
    m_lane.close();
    m_reading.reset();   // nobody is told any more
    m_nextListFor.clear();

    {
        std::lock_guard<std::mutex> lock(m_callsMu);
        for (auto& call : m_inFlightCalls) {
            if (call) {
                (void)call->cancel();
                call->release();
            }
        }
        m_inFlightCalls.clear();
    }

    m_routes.close();
}

std::string ShellRuntimeAdapter::localRuntimeId() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_localRuntimeId;
}

RuntimeLane::Number ShellRuntimeAdapter::submitRcCall(
    const std::string& method,
    const Value& params,
    std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err)> onGui) {
    return submitRcCall(method, params, [onGui = std::move(onGui)](bool ok, std::vector<std::uint8_t> respCbor, std::string err, bool) {
        if (onGui) onGui(ok, std::move(respCbor), std::move(err));
    });
}

RuntimeLane::Number ShellRuntimeAdapter::submitRcCall(
    const std::string& method,
    const Value& params,
    std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err, bool notReady)> onGui) {
    if (m_shuttingDown.load(std::memory_order_acquire)) {
        if (onGui) onGui(false, {}, "shell adapter shutting down", false);
        return 0;
    }
    return m_lane.call(method, logos::sdk::cbor::encode(params), [onGui = std::move(onGui)](const logos::sdk::Result<RuntimeLane::Bytes>& said) {
        if (!onGui) return;
        if (said) onGui(true, *said, {}, false);
        else onGui(false, {}, said.error().message.value_or("runtime control call failed"), said.error().code == logos::sdk::ErrorCode::NotReady);
    });
}

void ShellRuntimeAdapter::startSubscriptions() {
    const std::vector<std::string> events = {
        "logos.runtime_control.module_state_changed_event",
        "logos.runtime_control.inventory_changed_event",
        "logos.runtime_control.execution_state_changed_event",
    };
    m_events = std::make_unique<RuntimeEvents>(m_lane);
    connect(m_events.get(), &RuntimeEvents::received, this, [this](const std::vector<std::uint8_t>& payload) {
        if (auto dec = logos::sdk::cbor::decode(payload); dec && dec->is(Kind::Map)) {
            const QString inst = QString::fromStdString(textField(*dec, "instance"));
            const QString state = QString::fromStdString(textField(*dec, "state"));
            if (!inst.isEmpty() && !state.isEmpty()) emit moduleStateEvent(inst, state);
        }
        refreshModulesAsync();
    });
    connect(m_events.get(), &RuntimeEvents::missed, this, [this]() { refreshModulesAsync(); });
    // Always written, so that a test which looks for a refusal's line knows that it would see it.
    connect(m_events.get(), &RuntimeEvents::subscribed, this, [](std::size_t taken, std::size_t of) {
        qInfo().noquote() << "basecamp_shell: subscribed to" << taken << "of" << of << "Runtime Control events";
    });
    m_events->subscribe(events);
}

struct ShellRuntimeAdapter::Reading {
    std::vector<std::function<void(bool ok)>> wanted;
    logos::lcn::ModulePages pages;
};

void ShellRuntimeAdapter::takeModules(const std::vector<Value>& records) {
    std::vector<ShellModuleRecord> next;
    next.reserve(records.size());
    for (const Value& item : records) {
        if (!item.is(Kind::Map)) continue;
        ShellModuleRecord r;
        r.instance = QString::fromStdString(textField(item, "instance"));
        // What a built-in was before an update of Basecamp is never the one that is meant.
        if (m_names.isFormer(r.instance.toStdString())) continue;
        r.module = QString::fromStdString(textField(item, "module"));
        r.state = QString::fromStdString(textField(item, "state"));
        r.failure = QString::fromStdString(textField(item, "failure"));
        r.placement = QString::fromStdString(textField(item, "placement"));
        if (const Value* prov = item.find("provider"); prov && prov->is(Kind::Map)) {
            r.providerId = QString::fromStdString(textField(*prov, "provider"));
        }
        if (const Value* pkg = item.find("package"); pkg && pkg->is(Kind::Map)) {
            r.packageName = QString::fromStdString(textField(*pkg, "package"));
            r.packageVersion = QString::fromStdString(textField(*pkg, "version"));
        }
        if (const Value* exec = item.find("execution"); exec && exec->is(Kind::Map)) {
            if (const Value* rev = exec->find("revision"); rev && rev->is(Kind::Uint)) {
                r.executionRevision = rev->arg();
            }
            if (const Value* wish = exec->find("intent_revision"); wish && wish->is(Kind::Uint)) r.intentRevision = wish->arg();
        }
        r.running = (r.state == QLatin1String("ready") || r.state == QLatin1String("loaded"));
        next.push_back(std::move(r));
    }

    {
        std::lock_guard<std::mutex> lock(m_mu);
        m_modules = std::move(next);
    }
    emit modulesUpdated();
}

void ShellRuntimeAdapter::refreshModulesAsync(std::function<void(bool ok)> onDone) {
    m_nextListFor.push_back(std::move(onDone));
    if (!m_reading) readModules();
}

void ShellRuntimeAdapter::readModules() {
    m_reading = std::make_shared<Reading>(Reading{std::exchange(m_nextListFor, {}), logos::lcn::ModulePages{}});
    readNextPage();
}

void ShellRuntimeAdapter::readNextPage() {
    submitRcCall("list_modules", m_reading->pages.request(),
                 [this](bool ok, std::vector<std::uint8_t> bytes, std::string err) {
                     QString why = QString::fromStdString(err);
                     if (ok) {
                         const auto said = logos::sdk::cbor::decode(bytes);
                         ok = m_reading->pages.take(said ? *said : Value::map({}), &why);
                         if (ok && !m_reading->pages.whole()) return readNextPage();
                     }
                     if (!ok) {
                         std::fprintf(stderr, "basecamp_shell: list_modules failed: %s\n", why.toUtf8().constData());
                         std::fflush(stderr);
                     }
                     const auto read = std::exchange(m_reading, nullptr);
                     if (!m_nextListFor.empty()) readModules();
                     // Each in a turn of its own, after what hears of the new list below. Should one of them wait for a person there, it
                     // holds up nobody, and after one that ends the shell nobody is told.
                     for (auto& told : read->wanted) {
                         if (!told) continue;
                         QMetaObject::invokeMethod(this, [this, told = std::move(told), ok]() {
                             if (!m_shuttingDown.load(std::memory_order_acquire)) told(ok);
                         }, Qt::QueuedConnection);
                     }
                     if (ok) takeModules(std::move(read->pages).records());
                 });
}

std::optional<logos::lcn::StartHeld> ShellRuntimeAdapter::heldBack(const QString& instanceId) const {
    if (!m_startGuard) return std::nullopt;
    auto rec = findByInstance(instanceId);
    if (!rec) rec = findByModule(instanceId);
    return rec ? m_startGuard(rec->instance, rec->module.isEmpty() ? instanceId : rec->module, rec->packageName, rec->packageVersion)
               : m_startGuard(QString::fromStdString(m_names.present(instanceId.toStdString())), instanceId, {}, {});
}

StartAnswer readStartAnswer(std::span<const std::uint8_t> answer) {
    const auto said = logos::sdk::cbor::decode(answer);
    if (!said || !said->is(Kind::Map)) return {};
    const Value* refused = said->find("error");
    if (refused && refused->is(Kind::Map)) return {false, QString::fromStdString(textField(*refused, "code"))};
    return {textField(*said, "state") == "error", {}};
}

void ShellRuntimeAdapter::startModuleAsync(const QString& instanceId,
                                           std::function<void(bool ok, const QString& error)> onDone) {
    QString modName = instanceId;
    QString instId = QString::fromStdString(m_names.present(instanceId.toStdString()));
    if (auto rec = findByInstance(instanceId)) {
        if (!rec->module.isEmpty()) modName = rec->module;
        if (!rec->instance.isEmpty()) instId = rec->instance;
    } else if (auto byMod = findByModule(instanceId)) {
        if (!byMod->module.isEmpty()) modName = byMod->module;
        if (!byMod->instance.isEmpty()) instId = byMod->instance;
    }
    if (const auto held = heldBack(instanceId)) {
        std::fprintf(stderr, "basecamp_shell: %s (%s) is not started: %s\n", modName.toUtf8().constData(),
                     instId.toUtf8().constData(), held->byName().toUtf8().constData());
        std::fflush(stderr);
        if (onDone) onDone(false, held->byName());
        return;
    }
    Value params = Value::map({
        Entry{Value::text("instance"), Value::text(instId.toStdString())},
        Entry{Value::text("module"), Value::text(modName.toStdString())},
    });
    submitRcCall("start_module", params,
                 [this, instId, modName, onDone = std::move(onDone)](bool ok, std::vector<std::uint8_t> answer, std::string err, bool notReady) {
                     if (!ok) {
                         std::fprintf(stderr, "basecamp_shell: start_module failed for %s (%s): %s\n",
                                      modName.toUtf8().constData(), instId.toUtf8().constData(), err.c_str());
                         std::fflush(stderr);
                     }
                     answerStart(ok, answer, QString::fromStdString(err), notReady, instId, onDone);
                 });
}

// The list does not say who shares the one program of the views, so there any module counts that ends.
bool ShellRuntimeAdapter::stillEnds(const QString& instance) const {
    return std::ranges::any_of(cachedModules(), [&](const ShellModuleRecord& rec) {
        return rec.state == QLatin1String("stopping") && (m_useFormBGroup || rec.instance == instance);
    });
}

// The class of a failure is in the list of modules. Another logosd than Basecamp's own may refuse a start in words that nobody here knows:
// what its "not ready" means is there too, in the list before it or in the one after, when the view has just ended [G1515].
void ShellRuntimeAdapter::answerStart(bool ok, const std::vector<std::uint8_t>& answer, const QString& error, bool notReady,
                                      const QString& instance, const std::function<void(bool ok, const QString& error)>& onDone) {
    if (!onDone) return;
    if (notReady && !isKnownRefusal(error.toStdString())) {
        refreshModulesAsync([this, instance, error, onDone, ended = stillEnds(instance)](bool) {
            onDone(false, ended || stillEnds(instance) ? QString::fromUtf8(kStillEnds) : error);
        });
        return;
    }
    const StartAnswer said = ok ? readStartAnswer(answer) : StartAnswer{};
    if (!said.endedInError) {
        onDone(ok && said.refusal.isEmpty(), ok ? said.refusal : error);
        return;
    }
    refreshModulesAsync([this, instance, onDone](bool) {
        const auto rec = findByInstance(instance);
        const bool runs = rec && rec->running;   // started again meanwhile
        onDone(runs, runs ? QString() : rec && !rec->failure.isEmpty() ? rec->failure : QStringLiteral("error"));
    });
}

RuntimeLane::Number ShellRuntimeAdapter::stopModuleAsync(const QString& instanceId,
                                                         std::function<void(bool ok, const QString& error)> onDone,
                                                         std::optional<std::uint64_t> onlyAt,
                                                         const QString& module) {
    QString modName = module.isEmpty() ? instanceId : module;
    QString instId = QString::fromStdString(m_names.present(instanceId.toStdString()));
    if (auto rec = findByInstance(instanceId)) {
        if (!rec->module.isEmpty()) modName = rec->module;
        if (!rec->instance.isEmpty()) instId = rec->instance;
    } else if (auto byMod = findByModule(instanceId)) {
        if (!byMod->module.isEmpty()) modName = byMod->module;
        if (!byMod->instance.isEmpty()) instId = byMod->instance;
    }
    std::vector<Entry> params{
        Entry{Value::text("instance"), Value::text(instId.toStdString())},
        Entry{Value::text("module"), Value::text(modName.toStdString())},
    };
    if (onlyAt) params.push_back(Entry{Value::text("expected_execution_revision"), Value::uint(*onlyAt)});
    return submitRcCall("stop_module", Value::map(std::move(params)),
                 [instId, modName, onDone = std::move(onDone)](bool ok, std::vector<std::uint8_t> answer, std::string err) {
                     if (!ok) {
                         qWarning().noquote() << "basecamp_shell: stop_module failed for"
                                              << modName << "(" << instId << "):"
                                              << QString::fromStdString(err);
                     }
                     const QString refusal = ok ? readStartAnswer(answer).refusal : QString::fromStdString(err);
                     if (onDone) onDone(ok && refusal.isEmpty(), refusal);
                 });
}

void ShellRuntimeAdapter::recoverModuleAsync(const QString& instanceId,
                                             std::function<void(bool ok, const QString& error)> onDone,
                                             bool againIfStale) {
    QString modName = instanceId;
    QString instId = QString::fromStdString(m_names.present(instanceId.toStdString()));
    std::uint64_t execRev = 0;
    if (auto rec = findByInstance(instanceId)) {
        if (!rec->module.isEmpty()) modName = rec->module;
        if (!rec->instance.isEmpty()) instId = rec->instance;
        execRev = rec->executionRevision;
    } else if (auto byMod = findByModule(instanceId)) {
        if (!byMod->module.isEmpty()) modName = byMod->module;
        if (!byMod->instance.isEmpty()) instId = byMod->instance;
        execRev = byMod->executionRevision;
    }
    if (const auto held = heldBack(instanceId)) {
        if (onDone) onDone(false, held->byName());
        return;
    }
    Value params = Value::map({
        Entry{Value::text("expected_execution_revision"), Value::uint(execRev)},
        Entry{Value::text("instance"), Value::text(instId.toStdString())},
        Entry{Value::text("module"), Value::text(modName.toStdString())},
    });
    const auto until = std::chrono::steady_clock::now() + m_limits.calls.answer;
    submitRcCall("recover_module", params,
                 [this, instId, modName, onDone = std::move(onDone), againIfStale, until](bool ok, std::vector<std::uint8_t> answer, std::string err,
                                                                                          bool notReady) {
                     if (!ok) {
                         qWarning().noquote() << "basecamp_shell: recover_module failed for"
                                              << modName << "(" << instId << "):"
                                              << QString::fromStdString(err);
                     } else if (againIfStale && readStartAnswer(answer).refusal == QLatin1String(logos::lcn::kStaleRevision)) {
                         startAsListed(instId, until, true, onDone);
                         return;
                     }
                     answerStart(ok, answer, QString::fromStdString(err), notReady, instId, onDone);
                 });
}

void ShellRuntimeAdapter::startAsListed(const QString& instance, std::chrono::steady_clock::time_point until, bool again,
                                        std::function<void(bool ok, const QString& error)> onDone) {
    refreshModulesAsync([this, instance, until, again, onDone = std::move(onDone)](bool listed) {
        const bool inTime = std::chrono::steady_clock::now() < until;
        if (!listed && inTime && again) return startAsListed(instance, until, false, onDone);
        if (!listed || !inTime) {
            if (onDone) onDone(false, QStringLiteral("logosd did not answer"));
            return;
        }
        const auto now = findByInstance(instance);
        const bool failed = now && now->state == QLatin1String("error") && now->intentRevision;
        qInfo().noquote() << "basecamp_shell:" << instance << "has changed meanwhile:"
                          << (failed ? "it is recovered as it is now" : "it is started");
        if (failed) recoverModuleAsync(instance, onDone, false);
        else startModuleAsync(instance, onDone);
    });
}

void ShellRuntimeAdapter::getExecutionSummaryPackageAsync(
    const QString& instanceId,
    std::function<void(bool ok, const QString& pkgName, const QString& pkgVersion, const QString& error)> onDone) {
    if (!onDone) return;
    auto dispatchWithRuntimeId = [this, instanceId, onDone = std::move(onDone)](const std::string& rtId) mutable {
        if (rtId.empty()) {
            onDone(false, {}, {}, QStringLiteral("local runtime_instance_id unavailable"));
            return;
        }
        Value target = Value::map({
            Entry{Value::text("module_instance_id"), Value::text(instanceId.toStdString())},
            Entry{Value::text("runtime_instance_id"), Value::text(rtId)},
        });
        Value params = Value::map({
            Entry{Value::text("target"), std::move(target)},
        });
        submitRcCall(
            "get_execution_summary", params,
            [onDone = std::move(onDone)](bool ok, std::vector<std::uint8_t> bytes, std::string err) {
                if (!ok) {
                    onDone(false, {}, {}, QString::fromStdString(err));
                    return;
                }
                auto dec = logos::sdk::cbor::decode(bytes);
                if (!dec || !dec->is(Kind::Map)) {
                    onDone(false, {}, {}, QStringLiteral("malformed get_execution_summary response"));
                    return;
                }
                QString pkgName;
                QString pkgVersion;
                if (const Value* sel = dec->find("selection"); sel && sel->is(Kind::Map)) {
                    if (const Value* pkg = sel->find("package"); pkg && pkg->is(Kind::Map)) {
                        pkgName = QString::fromStdString(textField(*pkg, "package"));
                        pkgVersion = QString::fromStdString(textField(*pkg, "version"));
                    }
                }
                onDone(true, pkgName, pkgVersion, {});
            });
    };

    const std::string rtId = localRuntimeId();
    if (!rtId.empty()) {
        dispatchWithRuntimeId(rtId);
        return;
    }
    QPointer<ShellRuntimeAdapter> self(this);
    submitRcCall("get_self", Value::map({}),
                 [self, dispatchWithRuntimeId = std::move(dispatchWithRuntimeId)](
                     bool ok, std::vector<std::uint8_t> bytes, std::string err) mutable {
                     if (!self) return;
                     std::string resolved;
                     if (ok) {
                         auto dec = logos::sdk::cbor::decode(bytes);
                         if (dec && dec->is(Kind::Map)) {
                             resolved = extractSelfRuntimeId(*dec);
                             if (!resolved.empty()) {
                                 std::lock_guard<std::mutex> lock(self->m_mu);
                                 self->m_localRuntimeId = resolved;
                             }
                         }
                     }
                     (void)err;
                     dispatchWithRuntimeId(resolved);
                 });
}

std::vector<ShellModuleRecord> ShellRuntimeAdapter::cachedModules() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_modules;
}

std::optional<ShellModuleRecord> ShellRuntimeAdapter::findByInstance(const QString& name) const {
    const QString instance = QString::fromStdString(m_names.present(name.toStdString()));
    std::lock_guard<std::mutex> lock(m_mu);
    for (const auto& r : m_modules) {
        if (r.instance == instance) return r;
    }
    return std::nullopt;
}

std::optional<ShellModuleRecord> ShellRuntimeAdapter::findByModule(const QString& moduleName) const {
    std::lock_guard<std::mutex> lock(m_mu);
    for (const auto& r : m_modules) {
        if (r.module == moduleName) return r;
    }
    return std::nullopt;
}

// All of logosd's connections can be in use, by module starts for example. It says "busy" then at once and has done nothing, so it is asked
// again for `mostMs`, but not when hardly any time is left for the answer: a Quit that is taken then comes after the person has read that
// there was none [G1483].
static logos::lcn::CtlReply askWhenFree(const std::function<logos::lcn::CtlReply(int leftMs)>& ask, int mostMs) {
    using namespace std::chrono;
    constexpr milliseconds pause(200), forTheAnswer(1000);
    const auto end = steady_clock::now() + milliseconds(mostMs);
    while (true) {
        const auto left = duration_cast<milliseconds>(end - steady_clock::now());
        logos::lcn::CtlReply reply = ask(std::max<int>(static_cast<int>(left.count()), 1));
        if (!reply.is_refused || reply.error_reason != "busy" || steady_clock::now() + pause + forTheAnswer >= end) return reply;
        std::this_thread::sleep_for(pause);
    }
}

bool executeQuitAction(QuitAction action, logos::lcn::DaemonCtlClient& ctl, const std::string& shellInstance) {
    switch (action) {
        case QuitAction::ShutdownRuntime:
            // [B1-C5, B1B-R1] Managed mode (both Form A and Form B): call `shutdown_runtime`
            // directly (`cancelAtClose = false` on `logosctl.sock`) without calling `stop-group("ui")`
            // first — `stop-group("ui")` kills `lcn-qt-host` before returning, which would abort
            // `shutdown_runtime` and strand an orphan `logosd`!
            return askWhenFree([&ctl](int leftMs) { return ctl.shutdownRuntime(leftMs); }, 15000).ok;
        case QuitAction::StopUiGroup: {
            // [B1-B, B1B-R1, D2] External/Remote Form B: leave external `logosd` running and
            // stop group `"ui"` (non-bootstrap views first, `"shell"` last, reaping `lcn-qt-host`),
            // escalating to `force: true` if any member/host hangs.
            logos::lcn::StopGroupRequest stopReq;
            stopReq.group = ShellRuntimeAdapter::kUiHostGroup;
            stopReq.force = false;
            stopReq.deadline_ms = 10000u;
            std::string err;
            auto res = ctl.stopGroup(stopReq, &err, 15000);
            if (res && res->host_ended) return true;
            logos::lcn::StopGroupRequest forceReq;
            forceReq.group = ShellRuntimeAdapter::kUiHostGroup;
            forceReq.force = true;
            forceReq.deadline_ms = 5000u;
            std::string forceErr;
            auto forceRes = ctl.stopGroup(forceReq, &forceErr, 10000);
            return forceRes.has_value() && forceRes->host_ended;
        }
        case QuitAction::StopShellModule: {
            // [B1-C5, B1-C1] External/Remote Form A: leave `logosd` running and stop only our
            // non-reserved `"shell"` instance.
            const Value params = Value::map({
                Entry{Value::text("instance"), Value::text(shellInstance)},
                Entry{Value::text("module"), Value::text("basecamp_shell")},
            });
            return ctl.rcCallValue("stop_module", params, std::nullopt, 15000).ok;
        }
    }
    return false;
}

void ShellRuntimeAdapter::requestQuit(const QStringList& openViewInstances) {
    if (m_quitInProgress.exchange(true, std::memory_order_acq_rel)) return;

    // logosd does what it was sent whenever it comes to it: a Quit too, long after the person has read that Basecamp could not quit. So it
    // gets neither that nor the stop of an app before it has answered a question that changes nothing [G1483].
    askWhetherItAnswers(15000, [this, openViewInstances](bool answers) {
        if (answers) stopViewsAndQuit(openViewInstances);
        else giveUpTheQuit();
    });
}

void ShellRuntimeAdapter::askWhetherItAnswers(int mostMs, std::function<void(bool answers)> then) {
    QPointer<ShellRuntimeAdapter> self(this);
    logos::lcn::workers::start([self, sock = m_ctl.socketPath(), mostMs, then = std::move(then)]() {
        const Value question = Value::map({Entry{Value::text("op"), Value::text("daemon-info")}});
        const logos::lcn::DaemonCtlClient ctl(sock);
        const bool answers = askWhenFree([&](int leftMs) { return ctl.roundTrip(question, leftMs); }, mostMs).ok;
        QMetaObject::invokeMethod(qApp, [self, answers, then]() {
            if (self && !self->m_shuttingDown.load(std::memory_order_acquire)) then(answers);
        }, Qt::QueuedConnection);
    });
}

void ShellRuntimeAdapter::stopViewsAndQuit(const QStringList& openViewInstances) {
    // [B1-C5, B1B-R1] Stop all open non-bootstrap views asynchronously first (both Form A and Form B),
    // then run the selected quit wire action on a worker thread (never exiting host directly!).
    if (openViewInstances.isEmpty()) {
        finishQuitOffThread();
        return;
    }
    for (const QString& inst : openViewInstances) {
        const auto number = std::make_shared<RuntimeLane::Number>(0);
        *number = stopModuleAsync(inst, [this, number](bool, const QString&) {
            if (m_quitStops.erase(*number) == 0 || !m_quitStops.empty()) return;   // of a Quit that is over, or not the last
            m_quitLimit.stop();
            finishQuitOffThread();
        });
        m_quitStops.insert(*number);
    }
    m_quitLimit.start(m_limits.quitStopsMs);
}

// An app that stops slowly does not keep Basecamp from quitting: the end of logosd, or of the window's group, ends it. But a logosd that
// stands still would quit Basecamp whenever it goes on.
void ShellRuntimeAdapter::quitWithoutTheStops() {
    const std::set<RuntimeLane::Number> late = std::exchange(m_quitStops, {});
    std::vector<RuntimeLane::Number> sent;
    for (const RuntimeLane::Number stop : late)
        if (!m_lane.takeBack(stop)) sent.push_back(stop);
    askWhetherItAnswers(m_limits.quitLooksMs, [this, sent](bool answers) {
        qWarning().noquote() << "basecamp_shell: the apps did not stop in time;"
                             << (answers ? "Basecamp quits without waiting for them" : "logosd does not answer, so Basecamp does not quit");
        if (answers) return finishQuitOffThread();
        for (const RuntimeLane::Number stop : sent) m_lane.giveUp(stop);
        giveUpTheQuit();
    });
}

void ShellRuntimeAdapter::finishQuitOffThread() {
    const std::string sock = m_ctl.socketPath();
    const QuitAction action = selectQuitAction(isManagedMode(), m_useFormBGroup);
    QPointer<ShellRuntimeAdapter> self(this);
    logos::lcn::workers::start([self, sock, action, shell = m_names.present("shell")]() {
        logos::lcn::DaemonCtlClient ctl(sock);
        if (executeQuitAction(action, ctl, shell)) return;
        QMetaObject::invokeMethod(qApp, [self]() {
            if (self) self->giveUpTheQuit();
        }, Qt::QueuedConnection);
    });
}

void ShellRuntimeAdapter::giveUpTheQuit() {
    m_quitInProgress.store(false, std::memory_order_release);
    emit quitFailed();
}

void ShellRuntimeAdapter::whenNotQuitting(QObject* who, std::function<void()> then) {
    if (!quitRequested()) then();
    else connect(this, &ShellRuntimeAdapter::quitFailed, who, std::move(then), Qt::SingleShotConnection);
}

void ShellRuntimeAdapter::queryUiGroupAsync(
    std::function<void(bool ok, std::optional<logos::lcn::HostGroupInfo> info, const QString& err)> onGui) {
    const std::string sock = m_ctl.socketPath();
    QPointer<ShellRuntimeAdapter> self(this);
    logos::lcn::workers::start([self, sock, onGui = std::move(onGui)]() mutable {
        logos::lcn::DaemonCtlClient ctl(sock);
        std::string err;
        auto res = ctl.hostGroups(kUiHostGroup, &err, 10000);
        std::optional<logos::lcn::HostGroupInfo> info;
        if (res && !res->groups.empty()) {
            info = res->groups.front();
        }
        const bool ok = info.has_value();
        const QString qErr = QString::fromStdString(err);
        if (!self) return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, onGui = std::move(onGui), ok, info = std::move(info), qErr]() mutable {
                if (self && onGui && !self->m_shuttingDown.load(std::memory_order_acquire)) {
                    onGui(ok, std::move(info), qErr);
                }
            },
            Qt::QueuedConnection);
    });
}

void ShellRuntimeAdapter::admitUiGroupMemberAsync(
    const logos::lcn::AdmitGroupMemberRequest& req,
    std::function<void(bool ok, std::optional<logos::lcn::AdmitGroupMemberResult> res, const QString& err)> onGui) {
    const std::string sock = m_ctl.socketPath();
    QPointer<ShellRuntimeAdapter> self(this);
    logos::lcn::workers::start([self, sock, req, onGui = std::move(onGui)]() mutable {
        logos::lcn::DaemonCtlClient ctl(sock);
        std::string err;
        auto res = ctl.admitGroupMember(req, &err, 15000);
        const bool ok = res.has_value();
        const QString qErr = QString::fromStdString(err);
        if (!self) return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, onGui = std::move(onGui), ok, res = std::move(res), qErr]() mutable {
                if (self && onGui && !self->m_shuttingDown.load(std::memory_order_acquire)) {
                    onGui(ok, std::move(res), qErr);
                }
            },
            Qt::QueuedConnection);
    });
}

void ShellRuntimeAdapter::restartUiGroupAsync(std::function<void(const QString& why, bool mayStillCome)> onNot) {
    const std::string sock = m_ctl.socketPath();
    QPointer<ShellRuntimeAdapter> self(this);
    logos::lcn::workers::start([self, sock, onNot = std::move(onNot)]() mutable {
        logos::lcn::DaemonCtlClient ctl(sock);
        const auto r = logos::lcn::restartWindow([&ctl](bool force, std::string* error, bool* noAnswer) {
            logos::lcn::StopGroupRequest req;
            req.group = kUiHostGroup;
            req.force = force;
            req.deadline_ms = force ? 5000u : 10000u;
            req.start_again = true;   // on both: logosd starts nothing while the old window's program still runs
            return ctl.stopGroup(req, error, 25000, noAnswer);
        });
        qWarning().noquote() << "basecamp_shell: the window's restart by logosd:" << QString::fromStdString(r.why.empty() ? "asked for" : r.why);
        if (!self || r.started) return;
        QMetaObject::invokeMethod(
            self.data(),
            [self, onNot = std::move(onNot), why = QString::fromStdString(r.why), noAnswer = r.noAnswer]() {
                if (self && onNot && !self->m_shuttingDown.load(std::memory_order_acquire)) onNot(why, noAnswer);
            },
            Qt::QueuedConnection);
    });
}

void ShellRuntimeAdapter::keepIntentsRoute(const QString& lcnbdPath, const QString& rootPath) {
    const auto unusable = [](const QString& why) {
        qWarning().noquote() << "basecamp_shell: no route to intents_module:" << why;
    };
    QFile descFile(lcnbdPath);
    QFile rootFile(rootPath);
    if (!descFile.open(QIODevice::ReadOnly) || !rootFile.open(QIODevice::ReadOnly)) {
        unusable(QStringLiteral("intents_module description or root file missing"));
        return;
    }
    const QByteArray descRaw = descFile.readAll();
    const QByteArray expectedRootBytes = QByteArray::fromHex(rootFile.readAll().trimmed());
    if (expectedRootBytes.size() != 32) {
        unusable(QStringLiteral("intents_module root file is not 32 bytes"));
        return;
    }

    const auto decoded = logos::sdk::cbor::decode(std::span<const std::uint8_t>(
        reinterpret_cast<const std::uint8_t*>(descRaw.constData()),
        static_cast<std::size_t>(descRaw.size())));
    if (!decoded || !decoded->is(Kind::Map)) {
        unusable(QStringLiteral("intents_module.lcnbd is not valid CBOR"));
        return;
    }
    const Value* primary = nullptr;
    if (const Value* docs = decoded->find("documents"); docs && docs->is(Kind::Array)) {
        for (const Value& d : docs->items()) {
            if (d.is(Kind::Map) && textField(d, "place") == "primary") {
                primary = &d;
                break;
            }
        }
    }
    if (!primary) {
        unusable(QStringLiteral("intents_module.lcnbd has no primary document"));
        return;
    }
    const Value* rootV = primary->find("root");
    const Value* sourceV = primary->find("source");
    const Value* nsV = primary->find("namespace");
    const Value* declsV = primary->find("declarations");
    if (!rootV || !rootV->is(Kind::Bytes) || rootV->data().size() != 32 ||
        !sourceV || !sourceV->is(Kind::Text) ||
        !nsV || !nsV->is(Kind::Text) ||
        !declsV || !declsV->is(Kind::Array)) {
        unusable(QStringLiteral("intents_module.lcnbd primary document incomplete"));
        return;
    }
    if (std::memcmp(rootV->data().data(), expectedRootBytes.constData(), 32) != 0) {
        unusable(QStringLiteral("intents_module.lcnbd root mismatch"));
        return;
    }

    std::array<std::uint8_t, 32> contractRoot{};
    std::memcpy(contractRoot.data(), rootV->data().data(), 32);
    const std::string nsPrefix = std::string(nsV->text_view()) + ".";
    std::map<std::string, std::array<std::uint8_t, 32>> methods;
    std::map<std::string, std::array<std::uint8_t, 32>> events;
    for (const Value& d : declsV->items()) {
        if (!d.is(Kind::Map)) continue;
        const std::string k = textField(d, "kind");
        const std::string nm = textField(d, "name");
        const Value* subV = d.find("subtree");
        if (!subV || !subV->is(Kind::Bytes) || subV->data().size() != 32) continue;
        if (nm.rfind(nsPrefix, 0) != 0) continue;
        std::array<std::uint8_t, 32> sr{};
        std::memcpy(sr.data(), subV->data().data(), 32);
        if (k == "method") methods[nm.substr(nsPrefix.size())] = sr;
        else if (k == "event") events[nm.substr(nsPrefix.size())] = sr;
    }

    std::vector<std::array<std::uint8_t, 32>> wantMethods;
    for (const char* m : {"register_presenter", "register_handler", "list_pending_intents", "respond_intent",
                          "invoke_intent", "get_intent_result", "cancel_intent"}) {
        auto it = methods.find(m);
        if (it == methods.end()) {
            unusable(QStringLiteral("intents_module missing method %1").arg(QLatin1String(m)));
            return;
        }
        wantMethods.push_back(it->second);
    }
    std::sort(wantMethods.begin(), wantMethods.end());

    m_intentsEvents.clear();
    std::vector<std::array<std::uint8_t, 32>> wantEvents;
    for (const char* e : {"intent_requested_event", "intent_resolved_event"}) {
        auto it = events.find(e);
        if (it == events.end()) {
            unusable(QStringLiteral("intents_module missing event %1").arg(QLatin1String(e)));
            return;
        }
        wantEvents.push_back(it->second);
        m_intentsEvents.push_back(nsPrefix + e);  // an event goes by its whole name, unlike a method
    }
    std::sort(wantEvents.begin(), wantEvents.end());

    const std::vector<std::uint8_t> schemaCbor = logos::sdk::cbor::encode(Value::map({
        Entry{Value::text("interface_schemas"), Value::array({})},
        Entry{Value::text("schema"), Value::text(std::string(sourceV->text_view()))},
        Entry{Value::text("supporting_schemas"), Value::array({})},
    }));

    logos::sdk::RouteRequest req;
    req.cardinality = logos::sdk::RouteCardinality::Single;
    req.contract_root = contractRoot;
    req.schema_cbor = schemaCbor;
    req.access.methods = std::move(wantMethods);
    req.access.subscribe_events = std::move(wantEvents);

    m_intentsRequest = std::move(req);
    // With the modules listed the route names the instance that it is for, not just any that offers the contract.
    connect(this, &ShellRuntimeAdapter::modulesUpdated, this, &ShellRuntimeAdapter::openIntentsRoute);
    refreshModulesAsync([this](bool) { openIntentsRoute(); });
}

// The provider's id stays when the instance starts again, and is a new one when the instance was made again: a route
// that names the old one would never open.
void ShellRuntimeAdapter::openIntentsRoute() {
    if (!m_intentsRequest || m_shuttingDown.load(std::memory_order_acquire)) return;
    std::optional<logos::sdk::RouteProviderAddress> wanted = m_intentsRequest->provider;
    const auto rec = findByInstance(QStringLiteral("intents"));
    if (rec && !rec->providerId.isEmpty()) {
        const std::string id = rec->providerId.toStdString();
        if (!wanted || wanted->provider != id) {
            wanted.emplace();
            wanted->provider = id;
            if (const std::string rtId = localRuntimeId(); !rtId.empty()) wanted->runtime_instance_id = rtId;
            m_intents.reset();
        }
    }
    if (m_intents) {
        // It runs, perhaps started again by somebody else: without this it would be found at the keeper's next pause.
        if (rec && rec->running) m_intents->askAgain();
        return;
    }
    m_intentsRequest->provider = std::move(wanted);
    KeptRoute::Options options;
    options.always = true;
    m_intents = std::make_unique<KeptRoute>(m_lane, m_routes, *m_intentsRequest, m_intentsEvents, std::move(options));
    connect(m_intents.get(), &KeptRoute::opened, this, &ShellRuntimeAdapter::intentsRouteOpened);
    connect(m_intents.get(), &KeptRoute::received, this, [this](const QString& event) {
        emit intentsEventReceived(event.section(QLatin1Char('.'), -1));
    });
    connect(m_intents.get(), &KeptRoute::down, this, [](const QString& why) {
        qWarning().noquote() << "basecamp_shell: intents_module cannot be reached:" << why;
    });
}

void ShellRuntimeAdapter::callIntentsAsync(
    const std::string& method,
    std::vector<std::uint8_t> reqCbor,
    std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err)> onGui) {
    if (m_shuttingDown.load(std::memory_order_acquire)) {
        if (onGui) onGui(false, {}, "shell adapter shutting down");
        return;
    }
    if (!hasIntentsRoute()) {
        if (onGui) onGui(false, {}, "intents_module route is not open");
        return;
    }
    QPointer<ShellRuntimeAdapter> self(this);
    auto callHolder = std::make_shared<std::shared_ptr<logos::sdk::PreparedCall>>();
    auto cb = logos::sdk::CompletionCallback(
        [self, onGui = std::move(onGui), callHolder](logos::sdk::Result<std::vector<std::uint8_t>> res) mutable {
            const bool ok = res.has_value();
            std::vector<std::uint8_t> bytes;
            std::string err;
            if (ok) bytes = std::move(*res);
            else err = res.error().message.value_or("intents_module call failed");
            if (!self) return;
            QMetaObject::invokeMethod(
                self.data(),
                [self, onGui = std::move(onGui), callHolder, ok,
                 bytes = std::move(bytes), err = std::move(err)]() mutable {
                    if (self && callHolder && *callHolder) {
                        std::lock_guard<std::mutex> lock(self->m_callsMu);
                        auto& v = self->m_inFlightCalls;
                        v.erase(std::remove(v.begin(), v.end(), *callHolder), v.end());
                        (*callHolder)->release();
                    }
                    if (self && onGui && !self->m_shuttingDown.load(std::memory_order_acquire)) {
                        onGui(ok, std::move(bytes), std::move(err));
                    }
                },
                Qt::QueuedConnection);
        });
    auto prepared = m_intents->route().prepare_raw(method, reqCbor, std::uint64_t{30000}, std::move(cb), false);
    if (!prepared) {
        if (onGui) onGui(false, {}, prepared.error().message.value_or("prepare_raw failed"));
        return;
    }
    auto sp = std::make_shared<logos::sdk::PreparedCall>(std::move(*prepared));
    *callHolder = sp;
    {
        std::lock_guard<std::mutex> lock(m_callsMu);
        m_inFlightCalls.push_back(sp);
    }
    if (auto subRes = sp->submit(); !subRes) {
        {
            std::lock_guard<std::mutex> lock(m_callsMu);
            auto& v = m_inFlightCalls;
            v.erase(std::remove(v.begin(), v.end(), sp), v.end());
        }
        sp->release();
        if (onGui) onGui(false, {}, subRes.error().message.value_or("submit failed"));
    }
}

}  // namespace logos::shell

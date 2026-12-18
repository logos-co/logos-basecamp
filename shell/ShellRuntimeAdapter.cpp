#include "ShellRuntimeAdapter.h"

#include "../app/lcn/WorkerThreads.h"

#include <QDebug>
#include <QMetaObject>
#include <QPointer>

#include <atomic>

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

}  // namespace

ShellRuntimeAdapter::ShellRuntimeAdapter(const logos::sdk::Services& services,
                                         std::string ctlSocketPath,
                                         std::string nodeMode,
                                         QObject* parent)
    : QObject(parent),
      m_routes(logos::sdk::RouteSet::create(services)),
      m_ctl(std::move(ctlSocketPath)),
      m_nodeMode(std::move(nodeMode)) {}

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
                         const std::string rtId = textField(*dec, "runtime_instance_id");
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

    for (auto& sub : m_subscriptions) {
        (void)sub.unsubscribe();
    }
    m_subscriptions.clear();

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

void ShellRuntimeAdapter::submitRcCall(
    const std::string& method,
    const Value& params,
    std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err)> onGui) {
    if (m_shuttingDown.load(std::memory_order_acquire)) {
        if (onGui) onGui(false, {}, "shell adapter shutting down");
        return;
    }

    const std::vector<std::uint8_t> reqBytes = logos::sdk::cbor::encode(params);
    QPointer<ShellRuntimeAdapter> self(this);
    auto callHolder = std::make_shared<std::shared_ptr<logos::sdk::PreparedCall>>();

    auto cb = logos::sdk::CompletionCallback(
        [self, onGui = std::move(onGui), callHolder](logos::sdk::Result<std::vector<std::uint8_t>> res) mutable {
            // Never wait on GUI thread inside Runtime completion callback (`SPEC INTERFACE l.2041`).
            const bool ok = res.has_value();
            std::vector<std::uint8_t> bytes;
            std::string err;
            if (ok) {
                bytes = std::move(*res);
            } else {
                err = res.error().message.value_or(std::string{});
                if (err.empty()) err = "runtime control call failed";
            }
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

    auto prepared = m_routes.prepare_rc_raw(method, reqBytes, std::uint64_t{30000}, std::move(cb), false);
    if (!prepared) {
        if (onGui) onGui(false, {}, prepared.error().message.value_or("prepare_rc_raw failed"));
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

void ShellRuntimeAdapter::startSubscriptions() {
    const std::array<const char*, 3> events = {
        "logos.runtime_control.module_state_changed_event",
        "logos.runtime_control.inventory_changed_event",
        "logos.runtime_control.execution_state_changed_event",
    };

    QPointer<ShellRuntimeAdapter> self(this);
    for (const char* evName : events) {
        std::string evStr(evName);
        auto sub = m_routes.subscribe_rc_raw(
            evStr,
            logos::sdk::EventCallback([self, evStr](std::vector<std::uint8_t> payload) {
                if (!self) return;
                QString inst;
                QString state;
                if (auto dec = logos::sdk::cbor::decode(payload); dec && dec->is(Kind::Map)) {
                    inst = QString::fromStdString(textField(*dec, "instance"));
                    state = QString::fromStdString(textField(*dec, "state"));
                }
                QMetaObject::invokeMethod(
                    self.data(),
                    [self, inst, state]() {
                        if (!self || self->m_shuttingDown.load(std::memory_order_acquire)) return;
                        if (!inst.isEmpty() && !state.isEmpty()) {
                            emit self->moduleStateEvent(inst, state);
                        }
                        self->refreshModulesAsync();
                    },
                    Qt::QueuedConnection);
            }));
        if (sub) {
            m_subscriptions.push_back(std::move(*sub));
        } else {
            qWarning().noquote() << "basecamp_shell: subscribe_rc" << QLatin1String(evName)
                                 << "failed:" << QString::fromStdString(sub.error().message.value_or("unknown"));
        }
    }
}

void ShellRuntimeAdapter::parseModulesList(std::span<const std::uint8_t> cborBytes) {
    auto dec = logos::sdk::cbor::decode(cborBytes);
    if (!dec || !dec->is(Kind::Map)) return;
    const Value* mods = dec->find("modules");
    if (!mods || !mods->is(Kind::Array)) return;

    std::vector<ShellModuleRecord> next;
    next.reserve(mods->items().size());
    for (const Value& item : mods->items()) {
        if (!item.is(Kind::Map)) continue;
        ShellModuleRecord r;
        r.instance = QString::fromStdString(textField(item, "instance"));
        r.module = QString::fromStdString(textField(item, "module"));
        r.state = QString::fromStdString(textField(item, "state"));
        r.placement = QString::fromStdString(textField(item, "placement"));
        if (const Value* pkg = item.find("package"); pkg && pkg->is(Kind::Map)) {
            r.packageName = QString::fromStdString(textField(*pkg, "package"));
            r.packageVersion = QString::fromStdString(textField(*pkg, "version"));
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
    submitRcCall("list_modules", Value::map({}),
                 [this, onDone = std::move(onDone)](bool ok, std::vector<std::uint8_t> bytes, std::string) {
                     if (ok) parseModulesList(bytes);
                     if (onDone) onDone(ok);
                 });
}

void ShellRuntimeAdapter::startModuleAsync(const QString& instanceId,
                                           std::function<void(bool ok, const QString& error)> onDone) {
    Value params = Value::map({
        Entry{Value::text("instance"), Value::text(instanceId.toStdString())},
    });
    submitRcCall("start_module", params,
                 [onDone = std::move(onDone)](bool ok, std::vector<std::uint8_t>, std::string err) {
                     if (onDone) onDone(ok, QString::fromStdString(err));
                 });
}

void ShellRuntimeAdapter::stopModuleAsync(const QString& instanceId,
                                          std::function<void(bool ok, const QString& error)> onDone) {
    Value params = Value::map({
        Entry{Value::text("instance"), Value::text(instanceId.toStdString())},
    });
    submitRcCall("stop_module", params,
                 [onDone = std::move(onDone)](bool ok, std::vector<std::uint8_t>, std::string err) {
                     if (onDone) onDone(ok, QString::fromStdString(err));
                 });
}

void ShellRuntimeAdapter::recoverModuleAsync(const QString& instanceId,
                                             std::function<void(bool ok, const QString& error)> onDone) {
    Value params = Value::map({
        Entry{Value::text("instance"), Value::text(instanceId.toStdString())},
    });
    submitRcCall("recover_module", params,
                 [onDone = std::move(onDone)](bool ok, std::vector<std::uint8_t>, std::string err) {
                     if (onDone) onDone(ok, QString::fromStdString(err));
                 });
}

std::vector<ShellModuleRecord> ShellRuntimeAdapter::cachedModules() const {
    std::lock_guard<std::mutex> lock(m_mu);
    return m_modules;
}

std::optional<ShellModuleRecord> ShellRuntimeAdapter::findByInstance(const QString& instanceId) const {
    std::lock_guard<std::mutex> lock(m_mu);
    for (const auto& r : m_modules) {
        if (r.instance == instanceId) return r;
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

void ShellRuntimeAdapter::requestQuit(const QStringList& openViewInstances) {
    if (m_quitInProgress.exchange(true, std::memory_order_acq_rel)) return;

    // [B1-C5] Stop all open views asynchronously first, then trigger Managed shutdown_runtime
    // or External/Remote stop_module("shell") on a worker thread (never exiting host directly!).
    if (openViewInstances.isEmpty()) {
        finishQuitOffThread();
        return;
    }

    auto remaining = std::make_shared<std::atomic<int>>(static_cast<int>(openViewInstances.size()));
    QPointer<ShellRuntimeAdapter> self(this);
    for (const QString& inst : openViewInstances) {
        stopModuleAsync(inst, [self, remaining](bool, const QString&) {
            if (remaining->fetch_sub(1, std::memory_order_acq_rel) == 1 && self) {
                self->finishQuitOffThread();
            }
        });
    }
}

void ShellRuntimeAdapter::finishQuitOffThread() {
    const std::string sock = m_ctl.socketPath();
    const bool managed = isManagedMode();
    logos::lcn::workers::start([sock, managed]() {
        logos::lcn::DaemonCtlClient ctl(sock);
        if (managed) {
            // [B1-C5] Managed mode: `shutdown_runtime` executes with `cancelAtClose = false`
            // on `logosctl.sock`, stopping `basecamp_shell` via the Loader, reaping `lcn-qt-host`,
            // and exiting `logosd` cleanly with zero orphan processes!
            (void)ctl.shutdownRuntime(15000);
        } else {
            // [B1-C5, B1-C1] External/Remote mode: leave `logosd` running and stop only our
            // non-reserved `"shell"` instance.
            const Value params = Value::map({
                Entry{Value::text("instance"), Value::text(kShellInstanceId)},
            });
            (void)ctl.rcCallValue("stop_module", params, std::nullopt, 15000);
        }
    });
}

}  // namespace logos::shell

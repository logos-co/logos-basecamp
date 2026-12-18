#pragma once
// ShellRuntimeAdapter.h: `basecamp_shell`'s async Runtime Control (`S1`) and off-GUI-thread
// `DaemonCtlClient` adapter (`G1260`, `G1265`, `B1-C1`, `B1-C5`).
//
// Threading & lifecycle invariants:
//   - NEVER invokes synchronous Runtime Control inside `_MODULE_init` (`H-25`) or on Qt's GUI thread!
//   - Uses `S1` `logos::sdk::RouteSet` (`prepare_rc_raw`, `subscribe_rc_raw`) for all Runtime
//     Control calls (`get_self`, `list_modules`, `start_module`, `stop_module`, `recover_module`)
//     and live subscriptions (`module_state_changed`, `inventory_changed`, `execution_state_changed`).
//   - Marshals all completions onto the Qt GUI thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`
//     without ever blocking inside a Runtime completion callback (`SPEC INTERFACE l.2041`).
//   - Executes `logosd` admin operations (`DaemonCtlClient`: `configure-module-install`,
//     `clear-module-install`, `set-package-pin`, `shutdown_runtime`) on `WorkerThreads`.
//   - Implements `B1-C5` Quit flow:
//       - Managed mode: stop open views asynchronously, then send `shutdown_runtime` over
//         `logosctl.sock` (`cancelAtClose = false`).
//       - External/Remote mode: stop open views asynchronously, then send `stop_module("shell")`
//         over `logosctl.sock` (`B1-C1` non-reserved instance ID `"shell"`).

#include "../app/lcn/DaemonCtlClient.h"

#include <logos/sdk/consumer.hpp>
#include <logos/sdk/provider.hpp>

#include <QObject>
#include <QString>
#include <QStringList>

#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace logos::shell {

struct ShellModuleRecord {
    QString instance;
    QString module;
    QString state;
    QString placement;
    QString packageName;
    QString packageVersion;
    QString providerId;
    std::uint64_t executionRevision = 0;
    bool running = false;
};

class ShellRuntimeAdapter final : public QObject {
    Q_OBJECT

public:
    // Non-reserved shell instance ID in `daemon-config.cbor` (`B1-C1`).
    static constexpr const char* kShellInstanceId = "shell";

    ShellRuntimeAdapter(const logos::sdk::Services& services,
                        std::string ctlSocketPath,
                        std::string nodeMode,
                        QObject* parent = nullptr);
    ~ShellRuntimeAdapter() override;

    ShellRuntimeAdapter(const ShellRuntimeAdapter&) = delete;
    ShellRuntimeAdapter& operator=(const ShellRuntimeAdapter&) = delete;

    // Must be called AFTER `_MODULE_init` returns (e.g. via `QTimer::singleShot(0, ...)`),
    // never synchronously inside `_MODULE_init` (`H-25`).
    void startAsyncDiscovery();

    // Ordered teardown (`G1109`): cancels subscriptions & closes RouteSet cleanly.
    void shutdown();

    std::string localRuntimeId() const;
    std::string nodeMode() const { return m_nodeMode; }
    bool isRemoteMode() const noexcept { return m_nodeMode == "remote"; }
    bool isManagedMode() const noexcept { return m_nodeMode == "managed"; }

    // Async Runtime Control operations (`S1` `RouteSet::prepare_rc_raw`, marshalled to GUI thread).
    void refreshModulesAsync(std::function<void(bool ok)> onDone = {});
    void startModuleAsync(const QString& instanceId,
                          std::function<void(bool ok, const QString& error)> onDone = {});
    void stopModuleAsync(const QString& instanceId,
                         std::function<void(bool ok, const QString& error)> onDone = {});
    void recoverModuleAsync(const QString& instanceId,
                            std::function<void(bool ok, const QString& error)> onDone = {});

    // Cached snapshot of module records (updated from `list_modules` & RC event subscriptions).
    std::vector<ShellModuleRecord> cachedModules() const;
    std::optional<ShellModuleRecord> findByInstance(const QString& instanceId) const;
    std::optional<ShellModuleRecord> findByModule(const QString& moduleName) const;

    // Off-GUI-thread `DaemonCtlClient` access (`D1` install wiring, `shutdown_runtime`).
    const logos::lcn::DaemonCtlClient& ctlClient() const noexcept { return m_ctl; }

    // [B1A-R11] S1 route to `intents_module` (`instance: "intents"`) for `IntentsModuleHost`.
    void openIntentsRouteAsync(const QString& lcnbdPath,
                               const QString& rootPath,
                               std::function<void(bool ok, const QString& error)> onGui);
    bool hasIntentsRoute() const;
    void callIntentsAsync(
        const std::string& method,
        std::vector<std::uint8_t> reqCbor,
        std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err)> onGui);

    // [B1-C5] Clean Quit flow:
    //   1. Stops all `openViewInstances` asynchronously via `stop_module`.
    //   2. Managed mode -> sends `shutdown_runtime` on `logosctl.sock` (`cancelAtClose = false`).
    //   3. External/Remote mode -> leaves `logosd` running and sends `stop_module("shell")`.
    void requestQuit(const QStringList& openViewInstances);

signals:
    void localRuntimeIdResolved(const QString& runtimeId);
    void modulesUpdated();
    void moduleStateEvent(const QString& instanceId, const QString& state);
    void intentsEventReceived(const QString& eventName);

private:
    void submitRcCall(const std::string& method,
                      const logos::sdk::cbor::Value& params,
                      std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err)> onGui);
    void startSubscriptions();
    void parseModulesList(std::span<const std::uint8_t> cborBytes);
    void finishQuitOffThread();

    logos::sdk::RouteSet m_routes;
    logos::lcn::DaemonCtlClient m_ctl;
    std::string m_nodeMode;
    std::atomic<bool> m_shuttingDown{false};
    std::atomic<bool> m_quitInProgress{false};

    mutable std::mutex m_mu;
    std::string m_localRuntimeId;
    std::vector<ShellModuleRecord> m_modules;

    std::vector<logos::sdk::Subscription> m_subscriptions;
    std::shared_ptr<logos::sdk::Route> m_intentsRoute;
    std::vector<logos::sdk::Subscription> m_intentsSubs;
    std::mutex m_callsMu;
    std::vector<std::shared_ptr<logos::sdk::PreparedCall>> m_inFlightCalls;
};

}  // namespace logos::shell

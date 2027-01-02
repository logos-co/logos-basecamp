#pragma once
// ShellRuntimeAdapter.h: `basecamp_shell`'s async Runtime Control (`S1`) and off-GUI-thread
// `DaemonCtlClient` adapter (`G1260`, `G1265`, `B1-C1`, `B1-C5`).
//
// Threading & lifecycle invariants:
//   - NEVER invokes synchronous Runtime Control inside `_MODULE_init` (`H-25`) or on Qt's GUI thread!
//   - Uses `S1` `logos::sdk::RouteSet` (`prepare_rc_raw`, `subscribe_rc_raw`), on a thread of its own (RuntimeLane.h), for all Runtime
//     Control calls (`get_self`, `list_modules`, `start_module`, `stop_module`, `recover_module`)
//     and live subscriptions (`module_state_changed`, `inventory_changed`, `execution_state_changed`).
//   - Marshals all completions onto the Qt GUI thread via `QMetaObject::invokeMethod(..., Qt::QueuedConnection)`
//     without ever blocking inside a Runtime completion callback (`SPEC INTERFACE l.2041`).
//   - Executes `logosd` admin operations (`DaemonCtlClient`: `configure-module-install`,
//     `clear-module-install`, `set-package-pin`, `shutdown_runtime`) on `WorkerThreads`.
//   - Implements `B1-C5` & `B1B-R1` Quit flow:
//       - Stops open non-bootstrap views asynchronously first (both Form A and Form B).
//       - Managed mode (both Form A and Form B): sends `shutdown_runtime` directly over
//         `logosctl.sock` (`cancelAtClose = false`) — NEVER `stop-group("ui")` first, which
//         would kill `lcn-qt-host` before `shutdown_runtime` runs and orphan `logosd` (`B1B-R1`).
//       - External/Remote mode Form B: leaves `logosd` running and sends `stop-group("ui")`
//         (graceful + `--force` escalation fallback) to stop non-bootstrap views and `"shell"`.
//       - External/Remote mode Form A: leaves `logosd` running and sends `stop_module("shell")`
//         over `logosctl.sock` (`B1-C1` non-reserved instance ID `"shell"`).

#include "RuntimeLane.h"
#include "ShellRoutes.h"
#include "../app/interfaces/InstanceNames.h"
#include "../app/lcn/DaemonCtlClient.h"
#include "../app/lcn/StartGuard.h"

#include <logos/sdk/consumer.hpp>
#include <logos/sdk/provider.hpp>

#include <QObject>
#include <QString>
#include <QStringList>
#include <QTimer>

#include <atomic>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <vector>

namespace logos::shell {

enum class QuitAction {
    ShutdownRuntime,  // Managed mode (both Form A & Form B): `shutdown_runtime` directly (`B1B-R1`)
    StopUiGroup,      // External/Remote Form B: `stop-group("ui")` (graceful -> force fallback)
    StopShellModule,  // External/Remote Form A: `stop_module("shell")`
};

// Pure Quit dispatch rule (`B1-C5`, `B1B-R1`), unit-tested directly in `tst_form_b_trusted_dialog`.
[[nodiscard]] constexpr QuitAction selectQuitAction(bool managed, bool formB) noexcept {
    if (managed) return QuitAction::ShutdownRuntime;
    return formB ? QuitAction::StopUiGroup : QuitAction::StopShellModule;
}

// Executes the selected Quit wire action on `ctl` (`B1-C5`, `B1B-R1`).
bool executeQuitAction(QuitAction action, logos::lcn::DaemonCtlClient& ctl,
                       const std::string& shellInstance = "shell");

// What the answer to a `start_module` or a `recover_module` says. The Runtime answers a start that began and failed too, with
// the state that it ended in and nothing more.
struct StartAnswer {
    bool endedInError = false;
    QString refusal;   // a refusal that has a code of its own; empty: none
};
StartAnswer readStartAnswer(std::span<const std::uint8_t> answer);

struct AdapterLimits {
    LaneLimits calls;
    int quitStopsMs = 10000;   // for all the stops of a Quit together
    int quitLooksMs = 5000;    // for logosd's word that it answers, when they have taken longer
};

struct ShellModuleRecord {
    QString instance;
    QString module;
    QString state;
    QString failure;   // why it is in `error`, or was not started: the Runtime's class
    QString placement;
    QString packageName;
    QString packageVersion;
    QString providerId;
    std::uint64_t executionRevision = 0;
    std::optional<std::uint64_t> intentRevision;   // of the wish that it runs; none: nobody has one
    bool running = false;
};

class ShellRuntimeAdapter final : public QObject {
    Q_OBJECT

public:
    static constexpr const char* kUiHostGroup = "ui";

    ShellRuntimeAdapter(const logos::sdk::Services& services,
                        std::string ctlSocketPath,
                        std::string nodeMode,
                        QObject* parent = nullptr,
                        bool useFormBGroup =
#if defined(__linux__) && !defined(LOGOS_LINUX_FORM_B)
                            false
#else
                            true
#endif
    );
    // The same over another way to the Runtime: a played one, in the tests.
    ShellRuntimeAdapter(logos::sdk::RouteSet routes, std::string ctlSocketPath, std::string nodeMode, QObject* parent, bool useFormBGroup,
                        AdapterLimits limits = {});
    ~ShellRuntimeAdapter() override;

    void setUseFormBGroup(bool enabled) noexcept { m_useFormBGroup = enabled; }
    // What the built-ins are called in this session. Before startAsyncDiscovery().
    void setNames(logos::builtin::InstanceNames names) { m_names = std::move(names); }
    // Before anything is started. A start that it holds back is answered with its words, and logosd is not asked.
    void setStartGuard(logos::lcn::StartGuard guard) { m_startGuard = std::move(guard); }
    // Why this one would not be started now.
    std::optional<logos::lcn::StartHeld> heldBack(const QString& instanceId) const;
    bool useFormBGroup() const noexcept { return m_useFormBGroup; }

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
    bool quitRequested() const noexcept { return m_quitInProgress.load(std::memory_order_acquire); }

    // Async Runtime Control operations (`S1` `RouteSet::prepare_rc_raw`, marshalled to GUI thread).
    // The list is read whole, page by page, and is taken with its last page. Until then, and where a page fails, the one before stays.
    // After `ok` the list is from after this call. One is read at a time, and who asks meanwhile is answered with all the others who do, by the
    // one after it: each event asks, many come at once, and the Runtime keeps the further pages of eight lists [G1546].
    void refreshModulesAsync(std::function<void(bool ok)> onDone = {});
    // A start or a recovery that began and failed is not `ok` either: `error` is then the failure's class, else the Runtime's words.
    void startModuleAsync(const QString& instanceId,
                          std::function<void(bool ok, const QString& error)> onDone = {});
    // With `onlyAt` it stops what the list has shown with this revision, or nothing: `error` is `kStaleRevision` then (LateStop.h).
    // The list says whose instance it is. `module` does where the list may not have been read yet.
    RuntimeLane::Number stopModuleAsync(const QString& instanceId,
                                        std::function<void(bool ok, const QString& error)> onDone = {},
                                        std::optional<std::uint64_t> onlyAt = std::nullopt,
                                        const QString& module = {});
    // A recovery names the revision that the list has shown. When that is too old, the list is read again, and what is there then says
    // whether it takes a recovery or a start: once, and the second answer is the answer [G1501]. A list that fails is read once more. None of
    // it after the time of an answer: the app's surface has given up by then, and its stop is on the way.
    void recoverModuleAsync(const QString& instanceId,
                            std::function<void(bool ok, const QString& error)> onDone = {},
                            bool againIfStale = true);
    // [RUN-0994, RUN-0995, LFB-C4] Queries `get_execution_summary` to determine authoritatively
    // whether `instanceId` is backed by a package (`selection.package.{package, version}`) or is
    // a non-package offline built-in (`pkgName.isEmpty()`). Fails closed on RC/decode error.
    void getExecutionSummaryPackageAsync(
        const QString& instanceId,
        std::function<void(bool ok, const QString& pkgName, const QString& pkgVersion, const QString& error)> onDone);

    // Cached snapshot of module records (updated from `list_modules` & RC event subscriptions).
    std::vector<ShellModuleRecord> cachedModules() const;
    std::optional<ShellModuleRecord> findByInstance(const QString& instanceId) const;
    std::optional<ShellModuleRecord> findByModule(const QString& moduleName) const;

    // Off-GUI-thread `DaemonCtlClient` access (`D1` install wiring, `D2` host groups, `shutdown_runtime`).
    const logos::lcn::DaemonCtlClient& ctlClient() const noexcept { return m_ctl; }

    // [B1-B, D2, G1266] Async off-GUI-thread host-group queries & runtime admission for group `"ui"`.
    void queryUiGroupAsync(
        std::function<void(bool ok, std::optional<logos::lcn::HostGroupInfo> info, const QString& err)> onGui);
    void admitUiGroupMemberAsync(
        const logos::lcn::AdmitGroupMemberRequest& req,
        std::function<void(bool ok, std::optional<logos::lcn::AdmitGroupMemberResult> res, const QString& err)> onGui);
    // The window's own restart by logosd (StopGroupRequest::start_again). This process ends with it, so `onNot` hears only of one
    // that did not happen, or, with `mayStillCome`, of one that logosd gave no answer about.
    void restartUiGroupAsync(std::function<void(const QString& why, bool mayStillCome)> onNot);

    // [B1A-R11] The route to `intents_module` (`instance: "intents"`) for `IntentsModuleHost`: opened once the modules
    // are listed, and kept until shutdown(). intentsRouteOpened() tells of each new handle.
    void keepIntentsRoute(const QString& lcnbdPath, const QString& rootPath);
    bool hasIntentsRoute() const { return m_intents && m_intents->route(); }
    // The module was started again: a route that is gone is tried now.
    void askIntentsRouteAgain() { if (m_intents) m_intents->askAgain(); }
    void callIntentsAsync(
        const std::string& method,
        std::vector<std::uint8_t> reqCbor,
        std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err)> onGui);

    // [B1-C5, B1B-R1] Clean Quit flow, once `logosd` has answered a `daemon-info`:
    //   1. Stops all `openViewInstances` asynchronously via `stop_module` (both Form A & Form B), and right behind them the modules that
    //      `others` names then, without waiting for the views' end: a shutdown of logosd does not either [G1547].
    //   2. Managed mode (Form A & Form B) -> sends `shutdown_runtime` directly on `logosctl.sock`.
    //   3. External/Remote Form B -> leaves `logosd` running and sends `stop-group("ui")`.
    //   4. External/Remote Form A -> leaves `logosd` running and sends `stop_module("shell")`.
    // One at a time. quitFailed() tells of one that logosd refused or did not answer, and the next one is asked for again.
    // The stops have a time together. After it the Quit goes on without them if logosd still answers, and is given up if not [G1512].
    void requestQuit(const QStringList& openViewInstances, std::function<QStringList()> others = {});
    // At once, or, while Basecamp quits, when that has failed.
    void whenNotQuitting(QObject* who, std::function<void()> then);

signals:
    void quitFailed();
    void localRuntimeIdResolved(const QString& runtimeId);
    void modulesUpdated();
    void moduleStateEvent(const QString& instanceId, const QString& state);
    void intentsRouteOpened();
    void intentsEventReceived(const QString& eventName);

private:
    // `onGui` is told once, later, and not after shutdown(). `notReady`: the Runtime refused it with that code.
    RuntimeLane::Number submitRcCall(const std::string& method,
                                     const logos::sdk::cbor::Value& params,
                                     std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err, bool notReady)> onGui);
    RuntimeLane::Number submitRcCall(const std::string& method,
                                     const logos::sdk::cbor::Value& params,
                                     std::function<void(bool ok, std::vector<std::uint8_t> respCbor, std::string err)> onGui);
    void startSubscriptions();
    void openIntentsRoute();
    void startAsListed(const QString& instance, std::chrono::steady_clock::time_point until, bool again,
                       std::function<void(bool ok, const QString& error)> onDone);
    void answerStart(bool ok, const std::vector<std::uint8_t>& answer, const QString& error, bool notReady, const QString& instance,
                     const std::function<void(bool ok, const QString& error)>& onDone);
    bool stillEnds(const QString& instance) const;
    void readModules();
    void readNextPage();
    void takeModules(const std::vector<logos::sdk::cbor::Value>& records);
    void askWhetherItAnswers(int mostMs, std::function<void(bool answers)> then);
    void stopAppsAndQuit(const QStringList& instances);
    void quitWithoutTheStops();
    void finishQuitOffThread();
    void giveUpTheQuit();

    const AdapterLimits m_limits;
    logos::sdk::RouteSet m_routes;
    RuntimeLane m_lane{m_routes, m_limits.calls};
    logos::lcn::DaemonCtlClient m_ctl;
    std::string m_nodeMode;
    bool m_useFormBGroup = false;
    logos::builtin::InstanceNames m_names;
    logos::lcn::StartGuard m_startGuard;
    std::atomic<bool> m_shuttingDown{false};
    std::atomic<bool> m_quitInProgress{false};
    std::set<RuntimeLane::Number> m_quitStops;   // of the Quit that is under way, not answered yet
    QTimer m_quitLimit;

    mutable std::mutex m_mu;
    std::string m_localRuntimeId;
    std::vector<ShellModuleRecord> m_modules;
    // The window's thread alone: the list that is read, who waits for it, and who waits for the next one.
    struct Reading;
    std::shared_ptr<Reading> m_reading;
    std::vector<std::function<void(bool ok)>> m_nextListFor;

    std::unique_ptr<RuntimeEvents> m_events;
    std::optional<logos::sdk::RouteRequest> m_intentsRequest;  // its provider: the one that m_intents asks for
    std::vector<std::string> m_intentsEvents;
    std::unique_ptr<KeptRoute> m_intents;
    std::mutex m_callsMu;
    std::vector<std::shared_ptr<logos::sdk::PreparedCall>> m_inFlightCalls;   // over the route to intents_module
};

}  // namespace logos::shell

#pragma once

#include "BuiltInGrants.h"
#include "BuiltInPairs.h"
#include "DaemonCtlClient.h"
#include "GrantBuilder.h"
#include "ICoreRuntime.h"
#include "LcnCallClient.h"
#include "ShellClient.h"
#include "StartGuard.h"
#include "StoreOrder.h"
#include "UninstallOrder.h"
#include "ViewConnection.h"
#include "ViewPairs.h"
#include "../interfaces/InstanceNames.h"

#include <QObject>
#include <QProcess>
#include <QString>
#include <QStringList>
#include <QVariantList>
#include <QVariantMap>

#include <atomic>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

namespace logos::lcn {

enum class NodeConnectionMode {
    ManagedLocal = 0,   // Default: Basecamp spawns and supervises a local logosd
    ExternalLocal = 1,  // Attach to an already running local logosd (--session-dir)
    RemoteFacades = 2,  // Mode T2-Remote: local logosd with remote-module facades ([G327]/[G758])
};

struct ExtraModuleSpec {
    QString instance;                         // e.g. "openmetrics_ui_backend"
    QString module;                           // e.g. "openmetrics_ui_backend"
    QString artifactPath;                     // path to lib<module>.{so,dylib}
    QString placement = QStringLiteral("process");  // "process" | "sandbox"
    QString stateAssignment;                  // defaults to instance if empty
    std::optional<std::array<std::uint8_t, 32>> primaryContractRoot;
    bool autoStart = true;
    bool allowInspectorAccess = true;         // grants lcn_call (the Module Inspector) provider-access
};

struct NodeConnectionConfig {
    NodeConnectionMode mode = NodeConnectionMode::ManagedLocal;
    // External: the session dir. Managed and remote: Basecamp's data directory; the node's
    // session is `<sessionDir>/node`, or a short persistent directory when that is too long for
    // its sockets (LcnCoreRuntime::managedSessionDir).
    QString sessionDir;
    QString logosdPath;       // Path to logosd binary (auto-discovered beside LogosBasecamp / PATH)
    QString logosctlPath;     // Path to logosctl binary (optional)
    QString moduleHostPath;   // Optional override for logos-module-host
    QString viewLibPath;      // Optional override for libbasecamp_view.{so,dylib} (ui_views.artifact)
    QString pmLibPath;        // Optional override for liblogos_package_manager.{so,dylib}
    QString localStoreLibPath;// Optional override for liblcn_local_store.{so,dylib}
    QString httpsFetchLibPath;// Optional override for liblogos_https_fetch_module.{so,dylib}
    QString intentsLibPath;   // Optional override for liblogos_intents_module.{so,dylib}
    // Optional override for intents_module's configuration declaration (G985): the package's
    // share/logos-core/configuration-declaration.cbor, staged beside its library. Absent, the
    // module is configured without one, as a build before G985 needs.
    QString intentsConfigDeclPath;
    // intents_module's description (its package's `intents_module.lcnbd`), for basecamp_shell's
    // `ui_views.intents` target; resolved beside the library as `logos_intents_module.lcnbd`.
    QString intentsDescriptionPath;
    // Its package's `intents_module.root` (the contract root, hex), which the description's must
    // equal; resolved beside the library as `logos_intents_module.root`.
    QString intentsRootPath;
    // Whether basecamp_shell may ask intents of its own (`ui_views.intents.requester_methods`,
    // G1032): the search box, launcher and install offers the person used in the shell. Off, the
    // Capability Authority refuses the shell's invoke_intent and those asks open the app's section
    // instead; the live test's control turns it off.
    bool shellIntentRequests = true;
    QString remoteEndpoint;   // Mode T2-Remote: host:port
    QString remoteNodeName;   // Mode T2-Remote: friendly name
    QString remoteRuntimeId;  // Mode T2-Remote: remote runtime UUID v4
    // Development trust (D27) for a session Basecamp initializes: off unless the operator selects
    // it (`--development-trust`), and the node then calls itself non-production (BCP l.403-404).
    // It applies only at `logosctl init`; a session keeps the switch its trust file holds.
    bool allowDevTrust = false;
    // Apps whose view may run inside Basecamp's own process (daemon-config `ui_views.in_process`,
    // written for a session Basecamp initializes; Q-C (a)). Every other app's view runs in a view
    // host of its own, or does not open where there is none.
    QStringList inProcessApps;
    std::vector<ExtraModuleSpec> extraModules;
    // Basecamp's built-in apps as configured view pairs (G984), written for a session Basecamp
    // initializes: empty, managed mode takes them from the bundle (BuiltInPairs.h).
    std::vector<BuiltInAppSpec> builtInApps;
    // [B1-C6] Package Manager state dir (`<session>/state/modules/pm`) and `qt_view.config`
    // configuration declaration CBOR path for pre-write `ViewPackageVerifier` checks.
    QString pmStateDir;
    QString qtViewConfigDeclPath;
    // What the built-ins are called in this session, where an update gave one another instance.
    logos::builtin::InstanceNames names;
    // ExternalLocal: how long start() itself waits for logosd's first answer, and the pause between two
    // questions after that ([IMPL]; LcnCoreRuntime::askAgain).
    int firstAnswerMs = 3000;
    int askAgainMs = 500;
};

struct ModuleRecordInfo {
    QString instance;
    QString module;
    QString state;       // "running" | "stopped" | "failed" | "unloaded" | ...
    QString placement;   // "sandbox" | "process" | "direct"
    QString packageName;
    QString packageVersion;
    QString providerId;
    QString runtimeId;
    bool running = false;
    bool remote = false;
};

// A module that somebody wants to run, as it was when it was looked at [G1501].
struct ModuleRun {
    QString module, instance;
    std::optional<std::uint64_t> wish;
};

// LcnCoreRuntime — Logos Basecamp's `logos-core-nim` runtime implementation behind
// `ICoreRuntime`, replacing legacy `QtLogosCoreRuntime` (`liblogos_core`).
//
// Owns:
//   - Managed local `logosd` lifecycle (with macOS `sun_path <= 104` short socket dir `[G58]`,
//     clean `shutdown_runtime` drain on teardown so zero orphan `logos-module-host`s remain),
//   - External local `logosd` attach (`--session-dir`),
//   - Remote `logosd` facade mode (`Mode T2-Remote`, surfacing `remoteReadOnly` for `[G327]`/`[G758]`),
//   - `DaemonCtlClient` (`logosctl.sock`): Runtime Control as the logosctl instance;
//   - `LcnCallClient` (`lcn_call.sock`): describe, the Module Inspector's calls, grants, removal;
//   - `ShellClient` (`basecamp-shell.sock`): the Package Manager's reads and the intents presenter;
//   - one `ViewConnection` per open app, to its view instance ([G967 on]).
// What an uninstall works on once its GUI-thread part is done.
struct UninstallJob {
    std::vector<logos::lcn::UninstallInstance> instances;
    QString package;
    QString version;
};

class LcnCoreRuntime final : public ICoreRuntime {
public:
    explicit LcnCoreRuntime(NodeConnectionConfig config);
    ~LcnCoreRuntime() override;

    // ── ICoreRuntime ─────────────────────────────────────────────────────
    // GUI thread. ExternalLocal: a logosd that does not answer in time is asked on, beside the GUI thread, until it
    // answers or stop() comes. While its Runtime writes its state to a slow disk it answers nobody, for seconds.
    void start() override;
    // Called on the GUI thread when that answer came late. Before start().
    void setOnLateAnswer(std::function<void()> f) { m_onLateAnswer = std::move(f); }
    // Whether that answer is still awaited. Until it is there logosd is asked nothing else from here: the window would stand
    // still with each question. So nothing is known of its modules, and that none runs is not said.
    bool isWaiting() const { return m_waiting; }
    // Whether logosd has said who it is.
    bool hasAnswered() const { return m_cachedDaemonInfo.has_value(); }
    // An install can bring back what a removed app stored (KeptState.h), as logosd said when it was met.
    bool givesKeptStatesBack() const { return m_cachedDaemonInfo && m_cachedDaemonInfo->kept_states; }
    // An answer that comes from now on is dropped.
    void endAsking();
    // Whether this node's own settings say that it has a Package Manager, whether or not one answers.
    bool hasPackageManager() const { return uiViews()->packageManager; }
    QStringList knownModules() const override;
    QStringList loadedModules() const override;
    // Whether an instance of `module` runs, whatever the instance is called.
    bool moduleRuns(const QString& module) const;
    // The same from the list that was read last, without a question: the window goes by these, since it would stand still
    // for as long as logosd does not answer. Whoever wants a newer list calls refreshModules() on a thread beside it.
    QStringList knownModulesAsRead() const { return namesIn(lastRows(), false); }
    QStringList loadedModulesAsRead() const { return namesIn(lastRows(), true); }
    bool moduleRunsAsRead(const QString& module) const { return runsIn(lastRows(), module); }
    QString modulesInfoAsRead() const { return infoOf(lastRows()); }
    using ModuleRows = std::shared_ptr<const std::vector<ModuleRecordInfo>>;
    ModuleRows lastRows() const;
    // Whether the list has been read at all from this logosd.
    bool hasModules() const;
    bool loadModule(const QString& name, LoadPolicy policy = LoadPolicy::RequiredDeps) override;
    bool unloadModule(const QString& name, bool withDependents = false) override;
    QString registerModuleFile(const QString& path) override;
    QString modulesInfoJson() const override;
    void refreshModules() override;   // any thread
    bool readModules() const;   // the same; false: the list was not read, and is the one from before
    QVariantList allStats() const override;   // any thread

    // ── Extended LCN Runtime Surface ─────────────────────────────────────
    void stop();
    bool isConnected() const;
    QString lastError() const { return m_lastError; }
    // Why the last start of `name` was refused, e.g. a sandbox placement this host does not offer, or
    // how it failed; empty once a start of it succeeds. loadModule() runs on the dependency
    // loader's thread, and the shell reads this on its own, so it is kept under a lock.
    QString lastStartError(const QString& name) const;
    // Whether that start was not even asked of logosd, since a rule of the person's holds the app back.
    bool wasHeldBack(const QString& name) const;
    // Whether it failed because the module was built for another version of Logos Core. For the words to the person only.
    bool wasMadeForAnotherCore(const QString& name) const;
    // The app of `package` gives up on `name`, its own backend. When its last start ended in a failure, it is stopped: logosd makes another
    // try for as long as somebody wants the module to run. Blocking; not on the window's thread.
    void giveUp(const QString& name, const QString& package);

    // For an app that was closed [G1547]. All three ask logosd and wait for it: not on the window's thread. `isOver`: the window ends, and
    // nothing waits any more.
    // Those of these modules that somebody wants to run now, each as the instance that loadModule() starts by this name.
    std::vector<ModuleRun> runsOf(const QStringList& modules) const;
    // The modules that run or start, once no instance of this one is left running or ending, or after so long.
    QSet<QString> runningOnceEnded(const QString& module, int mostMs, const std::atomic<bool>& isOver) const;
    // Ends this run, and no later one, and waits for its end. What goes wrong is in the log.
    void stopRun(const ModuleRun& run, const QString& app, const std::atomic<bool>& isOver) const;
    // Whether a new install of that package would bring another build than the one that was made for another version. `giveUp` asked.
    bool isAnotherBuildOffered(const QString& name) const;
    // Before anything is started.
    void setStartGuard(StartGuard guard) { m_startGuard = std::move(guard); }
    void setWhyNotSetUp(WhyNotSetUp why) { m_whyNotSetUp = std::move(why); }
    // When this logosd started, since 1970; 0 while there is none.
    std::uint64_t startedAtMs() const { return m_cachedDaemonInfo ? m_cachedDaemonInfo->started_at_ms : 0u; }

    NodeConnectionMode nodeMode() const { return m_config.mode; }
    QString nodeModeName() const;
    bool isRemoteReadOnly() const { return m_config.mode == NodeConnectionMode::RemoteFacades; }
    // Whether the connected node reports itself non-production (development trust on, D27).
    bool isNonProduction() const {
        return m_cachedDaemonInfo && m_cachedDaemonInfo->deployment == "non-production";
    }
    QVariantMap nodeStatus() const;

    // Mode T2-Remote fail-closed policy guard ([G327] _sensitive, [G758] remote="never").
    // Returns false and populates `refusalReasonOut` whenever `isRemoteReadOnly()` is true
    // and the operation is marked sensitive or declares `remotePolicy == "never"`.
    bool canInvokeOperation(const QString& methodName,
                            bool isSensitive,
                            const QString& remotePolicy = {},
                            QString* refusalReasonOut = nullptr) const;

    // Reconnects in a new mode (ManagedLocal / ExternalLocal / RemoteFacades).
    bool switchNodeMode(const NodeConnectionConfig& newConfig, QString* errorOut = nullptr);

    QString activeSessionDir() const { return m_activeSessionDir; }
    QString runDir() const { return m_runDir; }
    // Any thread: a late answer sets it while a store step can run.
    QString runtimeInstanceId() const {
        std::lock_guard<std::mutex> lock(m_idMu);
        return m_runtimeInstanceId;
    }
    QString pmStateDir() const;
    QString qtViewConfigDeclPath() const;
    QString ctlSocketPath() const { return m_ctlSocketPath; }
    QString cliSocketPath() const { return m_cliSocketPath; }
    QString shellSocketPath() const { return m_shellSocketPath; }

    DaemonCtlClient* ctlClient() { return m_ctl.get(); }
    const DaemonCtlClient* ctlClient() const { return m_ctl.get(); }
    LcnCallClient* cliClient() const { return m_cli.get(); }
    ShellClient* shellClient() const { return m_shell.get(); }

    // ── Per-app views ([G967 on]; plan §2.2, §2.5) ───────────────────────
    // The session's `ui_views` settings, read from its daemon-config at connect.
    std::shared_ptr<const UiViewsSettings> uiViews() const;   // on any thread
    // logosd's pairs and in-process marks (`view-pairs` on logosctl.sock), asked each time.
    std::optional<ViewPairsSnapshot> viewPairs(QString* errorOut = nullptr) const;
    // Tests swap where the pairs come from; null puts back logosd's control socket.
    void setViewPairSource(std::shared_ptr<IViewPairSource> source);
    // Whether the operator marked `app` for a view inside Basecamp's own process (logosd's
    // `in_process`, Q-C (a)).
    bool appMayRunInProcess(const QString& app) const;
    // `app`'s ready and usable pair.
    std::optional<ViewPair> viewPairFor(const QString& app, QString* errorOut = nullptr) const;
    // Starts `app`'s view instance if needed (start_module once, or recover_module after a
    // failure; never create_module or retire_module, which are logosd's) and connects to it; one
    // connection per app, kept until closeAppView. A view that fails to start, or binds no socket,
    // is unavailable; nothing retries it.
    std::shared_ptr<ViewConnection> openAppView(const QString& app, QString* errorOut = nullptr);
    std::shared_ptr<ViewConnection> appView(const QString& app) const;
    // Ends the app's connections, so every file id it was given ends too.
    void closeAppView(const QString& app);
    // Brings an instance to `ready` through the logosctl instance (start, or recover after an
    // error), as the launcher's activation does (DAEMON.md §7a).
    // With `actOnce`, it starts or recovers at most once and gives up when the instance fails.
    // Any thread (lcn_call's activator runs on the store step's and the uninstall's).
    bool ensureInstanceRunning(const QString& module, const QString& instance, int timeoutMs,
                               QString* errorOut = nullptr, bool actOnce = false);

    // basecamp_shell's own calls: `package_manager` and, when configured, `intents`.
    bool shellHasTarget(const QString& target) const;
    QVariantMap callShellTarget(const QString& target, const QString& method, const QVariantMap& params,
                                QString* errorOut = nullptr);

    std::vector<ModuleRecordInfo> listModuleRecords() const;
    std::optional<DaemonInfo> daemonInfo() const;

    // Runtime Control & Capability Authority helpers for Permissions / Inspector / Installer UX.
    bool recoverModule(const QString& instance, QString* errorOut = nullptr);
    QVariantMap getPermissionSettings(const QString& instance, QString* errorOut = nullptr) const;
    bool updatePermissionSettings(const QString& instance,
                                  quint64 expectedRevision,
                                  const std::vector<PermissionSpec>& permissions,
                                  QString* errorOut = nullptr);
    // Grants, as lcn_call reads them (an operator `inspect` rule for lcn_call shows them) and
    // revokes them (its `revoke` rules decide).
    QVariantList listGrants(const QString& targetInstance = {}, QString* errorOut = nullptr) const;
    bool revokeGrant(const QString& grantId, const QString& reason = {}, QString* errorOut = nullptr);

    // Provider introspection: `lcn_call describe` (the provider's contracts, methods and events).
    QVariantMap describeProvider(const QString& moduleOrInstance, QString* errorOut = nullptr) const;

    // The Module Inspector's call: `lcn_call call` with the whole request as JSON, answered with
    // the response as lcn_call renders it (byte strings as hex). Marked methods are refused.
    QVariantMap invokeInspectorMethod(const QString& moduleOrInstance,
                                      const QString& methodName,
                                      const QVariantMap& paramsMap,
                                      QString* errorOut = nullptr) const;

    // Package Manager (`logos_package_manager`) reads through basecamp_shell.
    QVariantList listInstalledPackages(QString* errorOut = nullptr) const;
    QVariantList listAvailablePackages(QString* errorOut = nullptr) const;

    // One instance's uninstall (none: the package's automatic grants and the package), in
    // UninstallOrder.h's order: stopped and seen stopped first, then revoke-auto-grants,
    // clear-package-pin, retire, revoke_grant, and remove_package last ([BC-C5], G975, Fable's F6).
    bool uninstallModuleCleanup(const QString& instanceId,
                                const QString& moduleName,
                                const QString& packageName,
                                const QString& packageVersion,
                                QString* errorOut = nullptr);

    // A package's uninstall: all of its instances (the Runtime's records that name it, and a UI
    // app's paired backend) in one UninstallOrder.h run, every one stopped before anything goes and
    // the package removed once, after all of them; with no instance, its automatic grants revoked
    // and the package removed. False, with `errorOut`, when a step failed or ended the uninstall.
    bool uninstallPackage(const QString& package, const QString& version, QString* errorOut = nullptr);
    // The same, with the steps that wait run away from the GUI thread (Fable's smaller point on
    // 70b4d0a): `done(ok, error)` on `context`'s thread, and not at all once it is gone.
    void uninstallPackageOffThread(const QString& package, const QString& version, QObject* context,
                                   std::function<void(bool ok, const QString& error)> done);

    // After an update of Basecamp: the apps' grants go over to the present built-ins, and the former ones are retired
    // (BuiltInGrants.h). Away from the GUI thread; `done` on `context`'s thread. Nothing where no built-in was renewed.
    void settleBuiltInsOffThread(QObject* context,
                                 std::function<void(const std::vector<GrantNews>& news)> done) const;

    // ── The shell's store step (Fable's (b); StoreOrder.h) ─────────────────
    // What provider a Package Manager storage binding of this session is, as managed mode writes
    // the bindings: `local` is the local store. No HTTPS binding is written yet (basecamp-fixes'
    // item (F)); any other name is Unknown.
    BindingKind storageBindingKind(const QString& binding) const;
    // lcn_call `package inspect`: what the sheet is shown for. Blocking. A `source` is refused:
    // lcn_call's `package` command takes none yet (logosd 72533e2), and the catalog's package is not
    // the one the requester named.
    std::optional<PackageInspection> inspectPackage(const QString& package, const QString& version,
                                                    const std::optional<PackageSource>& source = std::nullopt,
                                                    QString* errorOut = nullptr, int timeoutMs = 60000) const;
    // The same of what is installed, to set it up: by the Package Manager's record, so it needs no catalogue. `view` is its view module;
    // a record does not say which of them it is. Blocking.
    std::optional<PackageInspection> inspectInstalled(const QString& package, const QString& version, const QString& view,
                                                      QString* errorOut = nullptr) const;
    // What an install of it can offer of what the app stored before (KeptState.h). Blocking.
    KeptOffer keptFor(const QString& package, const QString& version, const PackageInspection& seen) const;
    // The store step's calls on this node: lcn_call for the Package Manager's writes,
    // logosctl.sock for the pin and the create. Each blocks; the store step runs off the GUI thread.
    StoreOps storeOps() const;
    // An approved install, in StoreOrder's order. Blocking.
    InstallOutcome runApprovedInstall(const InstallPlan& plan,
                                      const std::function<void(InstallStep)>& progress = {}) const;

    // Helper: builds a canonical `daemon-config.cbor` for ManagedLocal mode.
    static std::vector<std::uint8_t> buildManagedDaemonConfigCbor(
        const NodeConnectionConfig& cfg,
        const QString& runtimeInstanceId,
        const QString& runDir,
        const QString& localStoreDir,
        const std::vector<std::uint8_t>& catalogDigest32);

    static std::vector<std::uint8_t> buildInitialTrustCbor(bool development);

private:
    bool uninstallInstances(const std::vector<logos::lcn::UninstallInstance>& instances, const QString& packageName,
                            const QString& packageVersion, QString* errorOut);
    // The instances a package's uninstall stops: the Runtime's records that name it, read whole now,
    // and a UI app's paired backend. Nullopt, with `errorOut`, when the list cannot be read (A2 on
    // 8d64782): the uninstall ends. GUI thread.
    std::optional<std::vector<logos::lcn::UninstallInstance>> packageInstances(const QString& package,
                                                                               const QString& version,
                                                                               QString* errorOut) const;
    // The uninstall's GUI-thread part: the built-in refusal and the app's view closed. Nullopt, with
    // `errorOut`, when it is refused.
    std::optional<UninstallJob> beginUninstall(const std::vector<logos::lcn::UninstallInstance>& instances,
                                               const QString& packageName, const QString& packageVersion,
                                               QString* errorOut);
    // The rest, on any thread (UninstallOrder.h).
    bool runUninstallJob(const UninstallJob& job, QString* errorOut) const;
    logos::lcn::UninstallOps uninstallOps() const;
    // The managed node's session directory, derived from the data directory in `sessionDir`
    // (never that directory itself); empty with `errorOut` set when no path fits.
    QString managedSessionDir(QString* errorOut) const;
    bool startManagedDaemon(const QString& daemonSessionDir);
    // Everything that the session's own files say is set, whatever logosd answers and when.
    bool attachExternalDaemon(const QString& sessionDir);
    // One question after `askAgainMs`, on a thread of its own, and so on until one is answered.
    void askAgain();
    void knowDaemon(const DaemonInfo& info);
    void connected(bool late);
    bool waitForSockets(int timeoutMs);
    void bindDaemonSockets(const QString& sessionDir);
    bool activateSystemInstance(const QString& module, const QString& instance, const QString& socketPath,
                                int timeoutMs, QString* errorOut);
    // The provider (module, instance) lcn_call should name for `moduleOrInstance`.
    std::pair<QString, QString> cliProviderFor(const QString& moduleOrInstance) const;
    // Any thread. The window's thread, the one that starts an app's dependencies and the ones that read beside the window all
    // do this, and one answer can overtake another: the list whose reading began last stays, so that a list from before a
    // start or a stop never covers the one from after it.
    void refreshCacheInternal() const { readModules(); }
    void keepRows(std::vector<ModuleRecordInfo> rows, std::uint64_t reading) const;
    void forgetRows();   // another logosd: what is still on its way from the last one is dropped as well
    ModuleRows freshRows() const;
    // The config's, for any thread: a switch of the node replaces them under a reading.
    std::shared_ptr<const logos::builtin::InstanceNames> names() const;
    void keepNames(logos::builtin::InstanceNames names);
    void keepUiViews(UiViewsSettings settings);
    QStringList namesIn(const ModuleRows& rows, bool runningOnly) const;
    static bool runsIn(const ModuleRows& rows, const QString& module);
    QString infoOf(const ModuleRows& rows) const;
    // The module list, read whole now; nullopt when it cannot be. Touches no cache: any thread.
    std::optional<std::vector<ModuleRecordInfo>> readModuleRows(bool formerToo = false) const;
    std::optional<std::uint64_t> queryExecutionRevision(const QString& instance) const;
    QString resolveModuleNameFor(const QString& instanceOrModule) const;
    // Basecamp knows a built-in by its first name, the Runtime by its present instance.
    QString presentName(const QString& name) const;
    QString shownName(const ModuleRecordInfo& m) const;
    bool isCalled(const ModuleRecordInfo& m, const QString& name) const;
    QString resolveBinary(const QString& overridePath, const QString& name) const;
    QString resolveCompanionLib(const QString& overridePath, const QString& libBaseName) const;

    NodeConnectionConfig m_config;
    QString m_activeSessionDir;
    QString m_runDir;
    QString m_ctlSocketPath;
    QString m_cliSocketPath;
    QString m_shellSocketPath;
    mutable std::mutex m_idMu;
    QString m_runtimeInstanceId;
    QString m_lastError;
    std::function<void()> m_onLateAnswer;
    std::uint64_t m_asking = 0;   // counts the starts and stops: an answer to an older one is dropped
    std::atomic<bool> m_waiting{false};   // see isWaiting()

    std::unique_ptr<QProcess> m_managedDaemon;
    bool m_stopOnExit = false;
    bool m_started = false;

    std::unique_ptr<DaemonCtlClient> m_ctl;
    std::unique_ptr<LcnCallClient> m_cli;
    std::unique_ptr<ShellClient> m_shell;
    std::shared_ptr<IViewPairSource> m_pairSource;
    mutable std::mutex m_viewsMu;
    std::map<QString, std::shared_ptr<ViewConnection>> m_views;

    mutable std::mutex m_startErrorsMu;
    bool wouldBringAnotherBuild(const QString& package) const;
    struct StartError {
        QString why;
        bool held = false;
        bool failed = false;
        bool madeForAnotherCore = false;
        bool anotherBuild = false;
        std::string node;   // which one it was, exactly
        QString module, instance;
        std::optional<std::uint64_t> wish;   // that stood when it had failed, when logosd has said it (LateStop.h)
    };
    std::map<QString, StartError> m_startErrors;
    StartGuard m_startGuard;
    WhyNotSetUp m_whyNotSetUp;

    mutable std::atomic<std::uint64_t> m_readings{0};   // counts them as they begin
    mutable std::mutex m_rowsMu;
    mutable ModuleRows m_rows;   // null: never read
    mutable std::uint64_t m_rowsReading = 0;
    std::shared_ptr<const logos::builtin::InstanceNames> m_names;   // under m_rowsMu too
    std::shared_ptr<const UiViewsSettings> m_uiViews = std::make_shared<const UiViewsSettings>();   // and this
    mutable std::optional<DaemonInfo> m_cachedDaemonInfo;
    QObject m_here;   // on the GUI thread, for what comes back to it; the last member, so it goes first
};

// The `admit-group-member` that lets one of a package's views into the window's shared program [G1476]. Nullopt: `signer` is not
// the 48 bytes of a key, or `manifestRoot` not the 32 of a root.
std::optional<AdmitGroupMemberRequest> windowAdmission(const QString& module, const QString& instance, const QByteArray& signer,
                                                       const QByteArray& manifestRoot);

}  // namespace logos::lcn

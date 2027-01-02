#pragma once

#include <logos/sdk/cbor.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cstdint>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <thread>
#include <vector>

namespace logos::lcn {

inline constexpr std::string_view kCtlProtocol = "logos-core-nim.ctl.v1";
inline constexpr std::size_t kMaxCtlFrameBytes = 33554432;  // 32 MiB (ctl.cddl)

struct DaemonInfo {
    std::string version;
    std::string runtime_instance_id;
    std::uint64_t trust_revision = 0;
    std::uint64_t started_at_ms = 0;
    std::string socket;
    std::string deployment;  // "production" | "non-production"
    bool kept_states = false;  // `kept-states` and `upgrade-instance` are there, and the operator allows them
};

struct HostStatEntry {
    std::uint32_t pid = 0;
    std::string instance;
    std::string module;
    std::uint64_t rss_bytes = 0;
    std::uint64_t cpu_time_ms = 0;
};

struct HostStatsResult {
    std::uint32_t daemon_pid = 0;
    std::vector<HostStatEntry> hosts;
};

struct RevokeAutoGrantsResult {
    std::uint32_t revoked_grants = 0;
    std::vector<std::string> instances;
};

struct ReloadTrustResult {
    std::uint64_t previous_revision = 0;
    std::uint64_t revision = 0;
    std::uint32_t anchors = 0;
};

// [D1, G1190-G1197, G1268] Generic per-module install bindings (`ctl.cddl`).
struct CtlResourceBinding {
    std::string subdir;
    std::string config_field;  // optional; e.g. "resource_folder"
};

struct CtlHostChannelSpec {
    std::string name;                          // e.g. "surface"
    std::string target_module;                 // e.g. "basecamp_shell"
    std::optional<std::string> target_instance; // [B1-C1] omit when targeting module "basecamp_shell"
    std::optional<bool> require_display;
};

struct CtlPermissionSetting {
    std::string permission;                    // e.g. "logos-core-nim.display"
    std::vector<std::uint8_t> constraints_cbor; // deterministic CBOR map (e.g. h'a0')
};

struct ConfigureModuleInstallRequest {
    std::string module;
    std::optional<std::string> instance;
    std::optional<std::string> host_program;
    std::optional<CtlResourceBinding> resource;
    std::vector<CtlHostChannelSpec> host_channels;
    std::vector<CtlPermissionSetting> permissions;
};

struct ConfigureModuleInstallResult {
    std::string module;
    std::string host_program;
    std::string resource_folder;
    std::uint32_t channels_set = 0;
    bool permissions_applied = false;
};

struct ClearModuleInstallResult {
    std::string module;
    bool cleared = false;
    std::uint32_t permissions_revoked = 0;
};

struct ModuleInstallConfigEntry {
    std::string module;
    std::string host_program;
    std::string resource_folder;
    std::vector<CtlHostChannelSpec> host_channels;
};

struct ModuleInstallConfigResult {
    std::uint64_t revision = 0;
    std::vector<ModuleInstallConfigEntry> entries;
};

// [D1 Option A2, GPA-C1..C4] Request/result for `grant-provider-access` on `logosctl.sock`.
struct GrantProviderAccessRequest {
    std::string consumer;  // instance id (package-backed)
    std::string provider;  // instance id (package-backed)
    std::vector<std::string> actions;  // optional subset of discover/establish-route/renew-route/call/subscribe-event
    std::optional<bool> describe_provider;
    std::vector<std::array<std::uint8_t, 32>> contracts;  // optional 32-byte contract root filter
};

struct GrantProviderAccessResult {
    std::vector<std::string> grants;
};

// [D2, G1243, G1244, G1246, G1266] Generic host-group runtime admission, teardown,
// status, and quarantine commands (`logosd-nim/logos_daemon/ctl.cddl`).
struct AdmitGroupMemberRequest {
    std::string group;                                     // e.g. "ui"
    std::string module;                                    // e.g. "<app>_view"
    std::array<std::uint8_t, 48> signer{};                 // verified SLH-DSA-SHA2-192s 48-byte pubkey
    std::optional<std::string> instance;
    std::optional<std::array<std::uint8_t, 32>> expected_manifest_root;
};

struct AdmitGroupMemberResult {
    std::string group;
    std::string module;
    std::array<std::uint8_t, 48> signer{};
    bool already_admitted = false;
    std::uint64_t store_revision = 0;
    std::uint64_t runtime_group_revision = 0;
    bool restart_required = false;
};

struct RemoveGroupMemberRequest {
    std::string group;
    std::string module;
    std::optional<std::array<std::uint8_t, 48>> signer;
    std::optional<bool> stop_removed;
};

struct RemoveGroupMemberResult {
    std::string group;
    std::string module;
    bool removed = false;
    std::uint64_t store_revision = 0;
    std::uint64_t runtime_group_revision = 0;
    std::vector<std::string> stopped_instances;
};

struct StopGroupRequest {
    std::string group;
    std::optional<bool> force;
    std::optional<std::uint32_t> deadline_ms;
    // [G1474] Then logosd starts the group's first member again, also where the caller ended with the group. A logosd that does
    // not know this refuses the request and stops nothing.
    bool start_again = false;
};

struct StopGroupResult {
    std::string group;
    std::vector<std::string> stopped;
    bool forced = false;
    bool host_ended = false;
    std::optional<bool> started_again;   // with start_again alone
    std::string not_ready;               // why: no start was made, or it failed
};

struct HostGroupAdmissionInfo {
    std::string module;
    std::array<std::uint8_t, 48> signer{};
    std::string package;
    std::string version;
};

struct HostGroupLiveMember {
    std::string instance;
    std::string module;
    std::string state;
    bool realization_live = false;
    bool pending_force = false;
};

struct HostGroupQuarantineInfo {
    std::string instance;
    std::string module;
    std::uint32_t crashes_attributed = 0;
    std::uint64_t quarantined_at_ms = 0;
    std::string reason;
};

struct HostGroupInfo {
    std::string name;
    std::string program;
    std::string bootstrap_member;
    bool allow_solo_fallback = false;
    bool allow_runtime_admission = false;
    std::string recovery_mode;
    std::uint64_t definition_revision = 0;
    bool host_alive = false;
    std::uint64_t host_generation = 0;
    std::optional<std::uint32_t> host_pid;
    bool exhausted = false;
    std::uint32_t offline_members = 0;
    std::vector<HostGroupAdmissionInfo> runtime_admissions;
    std::vector<HostGroupLiveMember> live_members;
    std::vector<HostGroupQuarantineInfo> quarantined;

    // The daemon admits a module of one signer: the same module of another one is not a member.
    bool admits(const std::string& module, const std::array<std::uint8_t, 48>& signer) const {
        for (const HostGroupAdmissionInfo& a : runtime_admissions)
            if (a.module == module && a.signer == signer) return true;
        return false;
    }
};

struct HostGroupsResult {
    std::uint64_t store_revision = 0;
    std::vector<HostGroupInfo> groups;
};

struct ClearGroupQuarantineResult {
    std::string group;
    std::uint32_t cleared = 0;
    bool exhausted_reset = false;
};

struct CtlReply {
    bool ok = false;
    bool is_rc_error = false;
    bool is_refused = false;
    bool no_answer = false;   // it may have been sent, and what came of it is not known
    std::string deployment;
    std::uint8_t rc_code = 0;
    std::string error_reason;
    std::string error_message;
    std::vector<std::uint8_t> detail_cbor;
    std::vector<std::uint8_t> result_cbor;
};

// Platform-neutral socket handle returned by `connectOwnerSocketHandle` (POSIX fd or Win32 SOCKET).
using OwnerSocketHandle = std::intptr_t;
inline constexpr OwnerSocketHandle kInvalidOwnerSocket = -1;

// Connects to the Unix stream socket at `path` and checks that its listener runs as this user
// (`SO_PEERCRED` / `getpeereid` on POSIX; `SIO_AF_UNIX_GETPEERPID` + `OpenProcess` +
// `GetTokenInformation(TokenUser)` + `EqualSid` + `TRN-0358` liveness re-check on Windows [`P6-C6`])
// before a byte is sent ([BC-C1]). The descriptor is non-blocking and non-inheritable;
// returns `kInvalidOwnerSocket` with `errorOut` set on failure.
OwnerSocketHandle connectOwnerSocketHandle(const std::string& path,
                                           int timeoutMs,
                                           std::string* errorOut = nullptr);
void closeOwnerSocket(OwnerSocketHandle handle) noexcept;

#if defined(_WIN32)
// [P6-C6] Verifies a connected Windows AF_UNIX socket's peer PID & token user SID against
// the current process's user SID (or an explicit expected SID when supplied for tests).
bool verifyWindowsPeerOwnerSid(OwnerSocketHandle sock,
                               std::string* errorOut = nullptr,
                               const void* expectedSidOverride = nullptr);
#endif

// Legacy POSIX-typed wrapper around `connectOwnerSocketHandle`.
int connectOwnerSocket(const std::string& path, int timeoutMs, std::string* errorOut = nullptr);

// Pure wire framing & codec helpers (unit-tested without sockets).
std::vector<std::uint8_t> encodeFramedMessage(std::span<const std::uint8_t> cborBody);
std::optional<std::uint32_t> decodeFrameLength(std::span<const std::uint8_t> header4);

std::vector<std::uint8_t> encodeCtlCommand(const logos::sdk::cbor::Value& commandMap);
CtlReply decodeCtlReply(std::span<const std::uint8_t> cborBytes);

// All of logosd's workers can be taken, as by starts of modules. It says "busy" then while it accepts the connection, and has read nothing.
// So `ask(leftMs)` comes again within `mostMs`: after 100 ms, and then after twice as long each time, up to a second. It comes for the last
// time while there is a second for the answer, or half of a short call's time [G1548].
bool mayWaitHere() noexcept;
template <typename Ask, typename IsBusy>
auto askWhenFree(int mostMs, Ask ask, IsBusy isBusy) {
    using namespace std::chrono;
    const auto end = steady_clock::now() + milliseconds(mostMs);
    const milliseconds forTheAnswer(std::min(1000, mostMs / 2));
    for (milliseconds pause(100);; pause = std::min(pause * 2, milliseconds(1000))) {
        const auto left = duration_cast<milliseconds>(end - steady_clock::now()).count();
        auto reply = ask(static_cast<int>(std::max<long long>(left, 1)));
        if (!isBusy(reply) || !mayWaitHere() || steady_clock::now() + pause + forTheAnswer >= end) return reply;
        std::this_thread::sleep_for(pause);
    }
}
// What is said of a command that logosd had no place for to the end.
inline constexpr const char* kStillBusy = "logosd is busy and has not done this. Try again in a moment.";

// For the window's own thread: "busy" is the answer there, since the window would stand still meanwhile.
void neverWaitHere() noexcept;

// Connects to `<run_dir>/logosctl.sock`, verifies POSIX peer UID (SO_PEERCRED /
// LOCAL_PEERCRED) matches `geteuid()` BEFORE sending a single byte ([BC-C1]),
// and speaks `logos-core-nim.ctl.v1` (`ctl.cddl`).
class DaemonCtlClient {
public:
    explicit DaemonCtlClient(std::string socketPath = {});
    ~DaemonCtlClient() = default;

    // Any thread: a switch to another node sets it while a list is read beside the window.
    void setSocketPath(std::string socketPath) {
        std::lock_guard<std::mutex> lock(path_mu_);
        socket_path_ = std::move(socketPath);
    }
    std::string socketPath() const {
        std::lock_guard<std::mutex> lock(path_mu_);
        return socket_path_;
    }

    // Verifies the socket exists, is connectable, and belongs to the current user.
    bool ping(int timeoutMs = 2000) const;

    // One command, by the rule of askWhenFree(): "busy" comes back only if logosd said so to the end.
    CtlReply roundTrip(const logos::sdk::cbor::Value& commandMap, int timeoutMs = 15000) const;

    // `daemon-info`
    std::optional<DaemonInfo> daemonInfo(std::string* errorOut = nullptr, int timeoutMs = 5000) const;

    // `rc`: invoke any of the 18 Runtime Control methods with CBOR params.
    CtlReply rcCall(std::string_view method,
                    std::span<const std::uint8_t> paramsCbor,
                    std::optional<std::uint32_t> deadlineMs = std::nullopt,
                    int timeoutMs = 30000) const;

    CtlReply rcCallValue(std::string_view method,
                         const logos::sdk::cbor::Value& paramsMap,
                         std::optional<std::uint32_t> deadlineMs = std::nullopt,
                         int timeoutMs = 30000) const;

    // `set-package-pin`
    CtlReply setPackagePin(std::string_view module,
                           std::string_view package,
                           std::string_view version,
                           int timeoutMs = 10000) const;
    // `set-package-pin` with `expected_manifest_root` (G967 on) and optional explicit `placement`
    // (`"process"` | `"sandbox"`, D1-C1(b), B1-C6).
    CtlReply setPackagePin(std::string_view module,
                           std::string_view package,
                           std::string_view version,
                           std::span<const std::uint8_t> expectedManifestRoot,
                           int timeoutMs = 10000) const;
    CtlReply setPackagePin(std::string_view module,
                           std::string_view package,
                           std::string_view version,
                           std::span<const std::uint8_t> expectedManifestRoot,
                           std::optional<std::string_view> placement,
                           int timeoutMs = 10000) const;

    // `clear-package-pin` ([BC-C5])
    CtlReply clearPackagePin(std::string_view module, int timeoutMs = 10000) const;

    // [D1, G1268] Ordered `configure-module-install`, reverse `clear-module-install`,
    // `module-install-config` inspection, and Option A2 `grant-provider-access`.
    std::optional<ConfigureModuleInstallResult> configureModuleInstall(
        const ConfigureModuleInstallRequest& req,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000) const;
    std::optional<GrantProviderAccessResult> grantProviderAccess(
        const GrantProviderAccessRequest& req,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000) const;

    std::optional<ClearModuleInstallResult> clearModuleInstall(
        std::string_view module,
        std::optional<std::string_view> instance = std::nullopt,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000) const;

    std::optional<ModuleInstallConfigResult> moduleInstallConfig(
        std::optional<std::string_view> module = std::nullopt,
        std::string* errorOut = nullptr,
        int timeoutMs = 10000) const;

    // [D2, G1243, G1244, G1246, G1266] Host-group commands on `logosctl.sock`.
    std::optional<AdmitGroupMemberResult> admitGroupMember(
        const AdmitGroupMemberRequest& req,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000) const;

    std::optional<RemoveGroupMemberResult> removeGroupMember(
        const RemoveGroupMemberRequest& req,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000) const;

    std::optional<StopGroupResult> stopGroup(
        const StopGroupRequest& req,
        std::string* errorOut = nullptr,
        int timeoutMs = 20000,
        bool* noAnswer = nullptr) const;

    std::optional<HostGroupsResult> hostGroups(
        std::optional<std::string_view> group = std::nullopt,
        std::string* errorOut = nullptr,
        int timeoutMs = 10000) const;

    std::optional<ClearGroupQuarantineResult> clearGroupQuarantine(
        std::string_view group,
        std::optional<std::string_view> instance = std::nullopt,
        std::string* errorOut = nullptr,
        int timeoutMs = 10000) const;

    // Pure CBOR command builders & result decoders for D2 host-group commands (unit-tested).
    static logos::sdk::cbor::Value buildAdmitGroupMemberCommand(const AdmitGroupMemberRequest& req);
    static logos::sdk::cbor::Value buildRemoveGroupMemberCommand(const RemoveGroupMemberRequest& req);
    static logos::sdk::cbor::Value buildStopGroupCommand(const StopGroupRequest& req);
    static logos::sdk::cbor::Value buildHostGroupsCommand(std::optional<std::string_view> group);
    static logos::sdk::cbor::Value buildClearGroupQuarantineCommand(
        std::string_view group, std::optional<std::string_view> instance);
    static std::optional<AdmitGroupMemberResult> decodeAdmitGroupMemberResult(
        std::span<const std::uint8_t> cborBytes);
    static std::optional<RemoveGroupMemberResult> decodeRemoveGroupMemberResult(
        std::span<const std::uint8_t> cborBytes);
    static std::optional<StopGroupResult> decodeStopGroupResult(
        std::span<const std::uint8_t> cborBytes);
    static std::optional<HostGroupsResult> decodeHostGroupsResult(
        std::span<const std::uint8_t> cborBytes);
    static std::optional<ClearGroupQuarantineResult> decodeClearGroupQuarantineResult(
        std::span<const std::uint8_t> cborBytes);

    // `revoke-auto-grants` ([BC-C5])
    std::optional<RevokeAutoGrantsResult> revokeAutoGrants(
        std::optional<std::string_view> instance,
        std::optional<std::string_view> package,
        std::string* errorOut = nullptr,
        int timeoutMs = 15000) const;

    // `host-stats`
    std::optional<HostStatsResult> hostStats(std::string* errorOut = nullptr,
                                             int timeoutMs = 5000) const;

    // `reload-package-trust` ([O-BC1], [BC-C7])
    std::optional<ReloadTrustResult> reloadPackageTrust(
        std::span<const std::uint8_t> trustCbor,
        std::string* errorOut = nullptr,
        int timeoutMs = 30000) const;

    // `reload-package-catalog` ([O-BC1], [BC-C9])
    CtlReply reloadPackageCatalog(std::string_view storage,
                                  std::span<const std::uint8_t> object,
                                  std::span<const std::uint8_t> digest32,
                                  int timeoutMs = 30000) const;

    // Convenience: `rc shutdown_runtime` for clean daemon stop.
    CtlReply shutdownRuntime(int timeoutMs = 15000) const;

private:
    CtlReply ask(const logos::sdk::cbor::Value& commandMap, int timeoutMs) const;

    mutable std::mutex path_mu_;
    std::string socket_path_;
};

}  // namespace logos::lcn

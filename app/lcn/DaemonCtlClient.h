#pragma once

#include <logos/sdk/cbor.hpp>

#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <string_view>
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

struct CtlReply {
    bool ok = false;
    bool is_rc_error = false;
    bool is_refused = false;
    std::string deployment;
    std::uint8_t rc_code = 0;
    std::string error_reason;
    std::string error_message;
    std::vector<std::uint8_t> detail_cbor;
    std::vector<std::uint8_t> result_cbor;
};

// Connects to the Unix stream socket at `path` and checks that its listener runs as this user
// (SO_PEERCRED / getpeereid) before a byte is sent ([BC-C1]). The descriptor is non-blocking and
// close-on-exec; -1 with `errorOut` set on failure, and on platforms without Unix sockets.
int connectOwnerSocket(const std::string& path, int timeoutMs, std::string* errorOut = nullptr);

// Pure wire framing & codec helpers (unit-tested without sockets).
std::vector<std::uint8_t> encodeFramedMessage(std::span<const std::uint8_t> cborBody);
std::optional<std::uint32_t> decodeFrameLength(std::span<const std::uint8_t> header4);

std::vector<std::uint8_t> encodeCtlCommand(const logos::sdk::cbor::Value& commandMap);
CtlReply decodeCtlReply(std::span<const std::uint8_t> cborBytes);

// Connects to `<run_dir>/logosctl.sock`, verifies POSIX peer UID (SO_PEERCRED /
// LOCAL_PEERCRED) matches `geteuid()` BEFORE sending a single byte ([BC-C1]),
// and speaks `logos-core-nim.ctl.v1` (`ctl.cddl`).
class DaemonCtlClient {
public:
    explicit DaemonCtlClient(std::string socketPath = {});
    ~DaemonCtlClient() = default;

    void setSocketPath(std::string socketPath) { socket_path_ = std::move(socketPath); }
    const std::string& socketPath() const noexcept { return socket_path_; }

    // Verifies the socket exists, is connectable, and belongs to the current user.
    bool ping(int timeoutMs = 2000) const;

    // Low-level single round trip.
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
    std::string socket_path_;
};

}  // namespace logos::lcn

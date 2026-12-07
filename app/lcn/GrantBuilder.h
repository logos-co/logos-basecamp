#pragma once

#include <logos/sdk/cbor.hpp>

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace logos::lcn {

// One `logos-core-nim.permission-profile.v2` permission setting/scope.
struct PermissionSpec {
    std::string permission;                  // e.g. "logos-core-nim.net-outbound" or "logos-core-nim.host-ambient"
    std::vector<std::uint8_t> constraints;   // deterministic CBOR constraints bytes (0xa0 for host-ambient)
};

struct ModuleInstanceAddress {
    std::string runtime_instance_id;
    std::string instance_id;
};

// Closed `logos.runtime.module_provider_address` (`RNT/9.2.runtime-types.cddl:13-16`):
// ONLY `provider` and optional `runtime_instance_id` (no `instance` field).
struct ProviderAddress {
    std::optional<std::string> runtime_instance_id;
    std::string provider_id;
};

struct GrantASpec {
    ModuleInstanceAddress consumer;          // issuer (e.g. basecamp_bridge)
    ModuleInstanceAddress target;            // module instance being started
    std::string runtime_instance_id;
    std::string module_name;
    std::optional<std::string> instance_id;
    std::vector<std::string> modes = {"local-transport"};
    std::vector<std::string> placements = {"sandbox"};  // bound per [BC-C5]
    std::optional<std::string> package_name;            // bound per [BC-C5]
    std::optional<std::string> package_version;         // bound per [BC-C5]
    std::vector<PermissionSpec> permissions;            // combined in ONE grant per [G207]
};

struct DependencyGrantSpec {
    ModuleInstanceAddress consumer;          // issuer (e.g. basecamp_bridge)
    ModuleInstanceAddress target;            // module instance receiving access
    std::array<std::uint8_t, 32> contract_root{};
    std::vector<std::string> actions = {
        "establish-route",
        "renew-route",
        "call",
        "subscribe-event",
    };
    std::vector<ProviderAddress> providers;  // applied ONLY to non-discover scope ([I148]!)
    std::vector<std::array<std::uint8_t, 32>> allowed_method_roots;
    std::vector<std::array<std::uint8_t, 32>> allowed_event_roots;
};

struct UninstallTeardownStep {
    enum class Kind {
        StopModule,
        RetireModule,
        RevokeGrant,
        RevokeAutoGrants,
        ClearPackagePin,
        RemovePackage,
    };
    Kind kind;
    std::string target;
    std::string extra;  // grant_id or package version
};

// Encapsulates Capability Authority & permission-profile.v2 CBOR construction
// enforcing [G207] single-grant atomicity, [I148] un-narrowed discover,
// [G377] strict deterministic-CBOR ascending set ordering, and [BC-C5]
// placement/package binding + Option 2 protected-grant uninstall cleanup.
class GrantBuilder {
public:
    // Compares two CBOR values by their deterministic-CBOR encoded byte order ([G377]).
    static bool canonicalLess(const logos::sdk::cbor::Value& a, const logos::sdk::cbor::Value& b);

    // Sorts `items` strictly ascending by deterministic-CBOR bytes and removes duplicates ([G377]).
    static std::vector<logos::sdk::cbor::Value> sortCanonicalSet(
        std::vector<logos::sdk::cbor::Value> items);

    // Validates that `items` is strictly ascending by deterministic-CBOR bytes with no duplicates.
    static bool isCanonicalSet(const std::vector<logos::sdk::cbor::Value>& items);

    // Normalizes short names ("net-outbound") to canonical "logos-core-nim.net-outbound".
    static std::string canonicalPermissionName(std::string_view name);

    // Builds Grant A (`logos_capability_authority.issue_grant_request`):
    // ONE single grant holding `module-execution: [start]` (bound to modes,
    // placements, package@version per [BC-C5]) PLUS every saved `permission` scope
    // ([G207] atomicity), with all set-valued arrays sorted via canonicalOrder ([G377]).
    static logos::sdk::cbor::Value buildGrantA(const GrantASpec& spec);

    // Builds Grant C (`logos_capability_authority.issue_grant_request`):
    // Scope 1: `provider-access` with `actions: ["discover"]` and NO `providers` field ([I148]/S14!).
    // Scope 2: `provider-access` with remaining actions + optional `providers` + optional `access`.
    // Both scopes sorted via canonicalOrder ([G377]).
    static logos::sdk::cbor::Value buildGrantC(const DependencyGrantSpec& spec);

    // Builds Grant D (`logos_capability_authority.issue_grant_request`):
    // Grants `basecamp_bridge` `provider-access` (discover without providers + route/call/subscribe)
    // to `<app>_backend` (1:1 app view binding per [BC-C2]).
    static logos::sdk::cbor::Value buildUiBridgeGrantD(
        const ModuleInstanceAddress& issuer,
        const ModuleInstanceAddress& bridgeInstance,
        const std::array<std::uint8_t, 32>& backendContractRoot,
        const ProviderAddress& backendProvider);

    // Builds `logos_capability_authority.revoke_grant_request`.
    static logos::sdk::cbor::Value buildRevokeGrantRequest(
        const ModuleInstanceAddress& consumer,
        std::string_view grantId,
        std::string_view reason = "revoked-by-basecamp");

    // Builds `logos_capability_authority.list_grants_request`.
    static logos::sdk::cbor::Value buildListGrantsRequest(
        const ModuleInstanceAddress& consumer,
        const std::optional<ModuleInstanceAddress>& target = std::nullopt,
        std::optional<std::string_view> status = std::nullopt);

    // Builds `logos_runtime_control.get_permission_settings_request`
    // (`RNT/9.3.runtime-control.cddl:430-432`) with `target: { runtime_instance_id, module_instance_id }`.
    static logos::sdk::cbor::Value buildGetPermissionSettingsRequest(
        const ModuleInstanceAddress& target);

    // Builds `logos_runtime_control.update_permission_settings_request`
    // (`RNT/9.3.runtime-control.cddl:439-443`) with `target: { runtime_instance_id, module_instance_id }`
    // and canonically sorted `permission-profile.v2` entries.
    static logos::sdk::cbor::Value buildUpdatePermissionSettingsRequest(
        const ModuleInstanceAddress& target,
        std::uint64_t expectedRevision,
        const std::vector<PermissionSpec>& permissions);

    // Builds standard `permission-profile.v2` constraint CBOR values.
    static PermissionSpec makeHostAmbientPermission();
    static PermissionSpec makeFsPermission(std::string_view shortName,
                                           const std::vector<std::string>& paths);
    static PermissionSpec makeNetPermission(std::string_view shortName,
                                            const std::vector<std::string>& protocols,
                                            std::string_view scope,
                                            const std::vector<std::uint16_t>& tcpPorts = {});
    static PermissionSpec makeProcessSpawnPermission(std::optional<std::uint16_t> maxProcesses = std::nullopt);
    static PermissionSpec makeResourcesPermission(std::optional<std::uint64_t> maxMemoryBytes = std::nullopt,
                                                  std::optional<std::uint32_t> maxOpenFiles = std::nullopt,
                                                  std::optional<std::uint64_t> maxFileSizeBytes = std::nullopt,
                                                  std::optional<std::uint64_t> maxCpuSeconds = std::nullopt);

    // Produces the normative ordered uninstall teardown sequence ([O2/G728], [BC-C5]):
    //   1. stop_module
    //   2. retire_module
    //   3. revoke_grant (every non-protected grant issued to/for instance)
    //   4. logosctl revoke-auto-grants (clears Option 2 AutoGrantSource protected grants)
    //   5. logosctl clear-package-pin (clears runtime package pin)
    //   6. logos_package_manager.remove_package
    static std::vector<UninstallTeardownStep> planUninstallTeardown(
        std::string_view instanceId,
        std::string_view moduleName,
        std::string_view packageName,
        std::string_view packageVersion,
        const std::vector<std::string>& grantIdsToRevoke);
};

}  // namespace logos::lcn

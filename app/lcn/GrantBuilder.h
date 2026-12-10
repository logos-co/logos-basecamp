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
    ModuleInstanceAddress consumer;          // issuer (e.g. logosctl)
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
    ModuleInstanceAddress consumer;          // issuer (e.g. logosctl)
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

// What the uninstall needs of a Capability Authority grant (CAP `grant`: `issuer` is a module or
// `protected-policy`).
struct GrantSummary {
    std::string grant_id;
    std::string status;                  // "active" / "expired" / "revoked"
    std::string issuer_kind;             // "module" / "protected-policy"
    std::string issuer_module_instance;  // the issuing module's instance id, when issuer_kind is "module"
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

    // Produces the ordered uninstall teardown sequence ([BC-C5]; [G975] logosd's uninstall order,
    // with Fable's stop first: nothing of the app runs once its pin and grants start to go):
    //   1. stop_module (the caller has closed the app's screen and view already)
    //   2. logosctl revoke-auto-grants (Option 2 protected grants; for a UI app logosd first marks
    //      its pair removing, retires the view and revokes the view's grant, and removes the pair last)
    //   3. logosctl clear-package-pin (the runtime package pin; the same view steps if a pair is left)
    //   4. retire_module
    //   5. revoke_grant (the active grants `lcn_call` issued to the instance: grantsIssuedByCli;
    //      retirement leaves them, G728)
    //   6. logos_package_manager.remove_package
    // The grants the uninstall revokes through `lcn_call`: the active ones `cliInstance` issued. The
    // operator's `revoke` rule for lcn_call covers only those (`targets: "issued"`); logosd's
    // protected grants go with revoke-auto-grants (G975), and another module's grants to a retired
    // instance authorize nothing (G728), so they are left to their expiry.
    static std::vector<std::string> grantsIssuedByCli(const std::vector<GrantSummary>& grants,
                                                      std::string_view cliInstance);

    static std::vector<UninstallTeardownStep> planUninstallTeardown(
        std::string_view instanceId,
        std::string_view moduleName,
        std::string_view packageName,
        std::string_view packageVersion,
        const std::vector<std::string>& grantIdsToRevoke);
};

}  // namespace logos::lcn

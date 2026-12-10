#include "GrantBuilder.h"

#include <algorithm>
#include <utility>

namespace logos::lcn {

namespace {

using logos::sdk::cbor::Entry;
using logos::sdk::cbor::Value;

// `logos.runtime.module_instance_address` (`RNT/9.2.runtime-types.cddl:8-11`)
Value encodeAddress(const ModuleInstanceAddress& addr) {
    return Value::map({
        Entry{Value::text("module_instance_id"), Value::text(addr.instance_id)},
        Entry{Value::text("runtime_instance_id"), Value::text(addr.runtime_instance_id)},
    });
}

// Closed `logos.runtime.module_provider_address` (`RNT/9.2.runtime-types.cddl:13-16`)
Value encodeProviderAddress(const ProviderAddress& addr) {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("provider"), Value::text(addr.provider_id)});
    if (addr.runtime_instance_id && !addr.runtime_instance_id->empty()) {
        entries.push_back(
            Entry{Value::text("runtime_instance_id"), Value::text(*addr.runtime_instance_id)});
    }
    return Value::map(std::move(entries));
}

// Canonical `logos.schema_commitment` (all 4 required fields).
Value encodeSchemaCommitment(const std::array<std::uint8_t, 32>& root) {
    return Value::map({
        Entry{Value::text("commitment_model"), Value::text("logos.commitment-model.2026-10")},
        Entry{Value::text("hash_profile"), Value::text("logos.hash-profile.2026-08.choice-index")},
        Entry{Value::text("hash_suite"), Value::text("logos.hash-suite.blake3-256")},
        Entry{Value::text("schema_root"), Value::bytes(root)},
    });
}

std::vector<Value> toTextValues(const std::vector<std::string>& strs) {
    std::vector<Value> out;
    out.reserve(strs.size());
    for (const auto& s : strs) out.push_back(Value::text(s));
    return GrantBuilder::sortCanonicalSet(std::move(out));
}

std::vector<Value> toBytesValues(const std::vector<std::array<std::uint8_t, 32>>& roots) {
    std::vector<Value> out;
    out.reserve(roots.size());
    for (const auto& r : roots) out.push_back(Value::bytes(r));
    return GrantBuilder::sortCanonicalSet(std::move(out));
}

}  // namespace

bool GrantBuilder::canonicalLess(const Value& a, const Value& b) {
    const auto ea = logos::sdk::cbor::encode(a);
    const auto eb = logos::sdk::cbor::encode(b);
    return std::lexicographical_compare(ea.begin(), ea.end(), eb.begin(), eb.end());
}

std::vector<Value> GrantBuilder::sortCanonicalSet(std::vector<Value> items) {
    struct Keyed {
        std::vector<std::uint8_t> encoded;
        Value val;
    };
    std::vector<Keyed> keyed;
    keyed.reserve(items.size());
    for (auto& v : items) {
        auto enc = logos::sdk::cbor::encode(v);
        keyed.push_back(Keyed{std::move(enc), std::move(v)});
    }
    std::sort(keyed.begin(), keyed.end(), [](const Keyed& x, const Keyed& y) {
        return std::lexicographical_compare(
            x.encoded.begin(), x.encoded.end(), y.encoded.begin(), y.encoded.end());
    });
    std::vector<Value> out;
    out.reserve(keyed.size());
    for (std::size_t i = 0; i < keyed.size(); ++i) {
        if (i > 0 && keyed[i].encoded == keyed[i - 1].encoded) continue;
        out.push_back(std::move(keyed[i].val));
    }
    return out;
}

bool GrantBuilder::isCanonicalSet(const std::vector<Value>& items) {
    std::vector<std::uint8_t> prev;
    for (std::size_t i = 0; i < items.size(); ++i) {
        const auto cur = logos::sdk::cbor::encode(items[i]);
        if (i > 0) {
            if (!std::lexicographical_compare(prev.begin(), prev.end(), cur.begin(), cur.end())) {
                return false;
            }
        }
        prev = cur;
    }
    return true;
}

std::string GrantBuilder::canonicalPermissionName(std::string_view name) {
    constexpr std::string_view kPrefix = "logos-core-nim.";
    if (name.starts_with(kPrefix)) return std::string(name);
    return std::string(kPrefix) + std::string(name);
}

Value GrantBuilder::buildGrantA(const GrantASpec& spec) {
    std::vector<Value> scopes;

    // 1. `module-execution` scope bound to start + modes + placements + package@version ([BC-C5])
    std::vector<Entry> execEntries;
    execEntries.push_back(Entry{Value::text("kind"), Value::text("module-execution")});
    execEntries.push_back(Entry{Value::text("runtime"), Value::text(spec.runtime_instance_id)});
    execEntries.push_back(Entry{Value::text("module"), Value::text(spec.module_name)});
    if (spec.instance_id && !spec.instance_id->empty()) {
        execEntries.push_back(Entry{Value::text("instance"), Value::text(*spec.instance_id)});
    }
    execEntries.push_back(Entry{Value::text("actions"), Value::array(toTextValues({"start"}))});
    if (!spec.modes.empty()) {
        execEntries.push_back(Entry{Value::text("modes"), Value::array(toTextValues(spec.modes))});
    }
    if (!spec.placements.empty()) {
        execEntries.push_back(
            Entry{Value::text("placements"), Value::array(toTextValues(spec.placements))});
    }
    if (spec.package_name && !spec.package_name->empty()) {
        execEntries.push_back(Entry{Value::text("package"), Value::text(*spec.package_name)});
    }
    if (spec.package_version && !spec.package_version->empty()) {
        execEntries.push_back(Entry{Value::text("version"), Value::text(*spec.package_version)});
    }
    scopes.push_back(Value::map(std::move(execEntries)));

    // 2. Every saved `permission` scope in the SAME grant ([G207] single-grant atomicity!)
    for (const PermissionSpec& p : spec.permissions) {
        const std::vector<std::uint8_t> cborBytes =
            p.constraints.empty() ? logos::sdk::cbor::encode(Value::map({})) : p.constraints;
        scopes.push_back(Value::map({
            Entry{Value::text("kind"), Value::text("permission")},
            Entry{Value::text("permission"), Value::text(canonicalPermissionName(p.permission))},
            Entry{Value::text("constraints"), Value::bytes(cborBytes)},
        }));
    }

    return Value::map({
        Entry{Value::text("consumer"), encodeAddress(spec.consumer)},
        Entry{Value::text("target"), encodeAddress(spec.target)},
        Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(scopes)))},
    });
}

Value GrantBuilder::buildGrantC(const DependencyGrantSpec& spec) {
    std::vector<Value> scopes;

    // Scope 1: `discover` MUST omit `providers` per [I148] / S14!
    scopes.push_back(Value::map({
        Entry{Value::text("kind"), Value::text("provider-access")},
        Entry{Value::text("contract"), encodeSchemaCommitment(spec.contract_root)},
        Entry{Value::text("actions"), Value::array({Value::text("discover")})},
    }));

    // Scope 2: non-discover actions, optionally narrowed to `providers` and `route_access`.
    std::vector<std::string> nonDiscover;
    for (const auto& act : spec.actions) {
        if (act != "discover") nonDiscover.push_back(act);
    }
    if (!nonDiscover.empty()) {
        std::vector<Entry> pa;
        pa.push_back(Entry{Value::text("kind"), Value::text("provider-access")});
        pa.push_back(Entry{Value::text("contract"), encodeSchemaCommitment(spec.contract_root)});
        pa.push_back(Entry{Value::text("actions"), Value::array(toTextValues(nonDiscover))});
        if (!spec.providers.empty()) {
            std::vector<Value> provs;
            provs.reserve(spec.providers.size());
            for (const auto& p : spec.providers) provs.push_back(encodeProviderAddress(p));
            pa.push_back(Entry{Value::text("providers"), Value::array(sortCanonicalSet(std::move(provs)))});
        }
        if (!spec.allowed_method_roots.empty() || !spec.allowed_event_roots.empty()) {
            std::vector<Entry> accessEntries;
            if (!spec.allowed_method_roots.empty()) {
                accessEntries.push_back(
                    Entry{Value::text("methods"), Value::array(toBytesValues(spec.allowed_method_roots))});
            }
            if (!spec.allowed_event_roots.empty()) {
                accessEntries.push_back(Entry{Value::text("subscribe_events"),
                                              Value::array(toBytesValues(spec.allowed_event_roots))});
            }
            pa.push_back(Entry{Value::text("access"), Value::map(std::move(accessEntries))});
        }
        scopes.push_back(Value::map(std::move(pa)));
    }

    return Value::map({
        Entry{Value::text("consumer"), encodeAddress(spec.consumer)},
        Entry{Value::text("target"), encodeAddress(spec.target)},
        Entry{Value::text("scopes"), Value::array(sortCanonicalSet(std::move(scopes)))},
    });
}

Value GrantBuilder::buildRevokeGrantRequest(const ModuleInstanceAddress& consumer,
                                            std::string_view grantId,
                                            std::string_view reason) {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("consumer"), encodeAddress(consumer)});
    entries.push_back(Entry{Value::text("grant_id"), Value::text(grantId)});
    if (!reason.empty()) {
        entries.push_back(Entry{Value::text("reason"), Value::text(reason)});
    }
    return Value::map(std::move(entries));
}

Value GrantBuilder::buildListGrantsRequest(const ModuleInstanceAddress& consumer,
                                           const std::optional<ModuleInstanceAddress>& target,
                                           std::optional<std::string_view> status) {
    std::vector<Entry> entries;
    entries.push_back(Entry{Value::text("consumer"), encodeAddress(consumer)});
    if (target) {
        entries.push_back(Entry{Value::text("target"), encodeAddress(*target)});
    }
    if (status && !status->empty()) {
        entries.push_back(Entry{Value::text("status"), Value::text(*status)});
    }
    return Value::map(std::move(entries));
}

Value GrantBuilder::buildGetPermissionSettingsRequest(const ModuleInstanceAddress& target) {
    return Value::map({
        Entry{Value::text("target"), encodeAddress(target)},
    });
}

Value GrantBuilder::buildUpdatePermissionSettingsRequest(
    const ModuleInstanceAddress& target,
    std::uint64_t expectedRevision,
    const std::vector<PermissionSpec>& permissions) {
    std::vector<Value> entries;
    entries.reserve(permissions.size());
    for (const auto& p : permissions) {
        const std::vector<std::uint8_t> cborBytes =
            p.constraints.empty() ? logos::sdk::cbor::encode(Value::map({})) : p.constraints;
        entries.push_back(Value::map({
            Entry{Value::text("permission"), Value::text(canonicalPermissionName(p.permission))},
            Entry{Value::text("constraints"), Value::bytes(cborBytes)},
        }));
    }
    return Value::map({
        Entry{Value::text("expected_revision"), Value::uint(expectedRevision)},
        Entry{Value::text("permissions"), Value::array(sortCanonicalSet(std::move(entries)))},
        Entry{Value::text("target"), encodeAddress(target)},
    });
}

PermissionSpec GrantBuilder::makeHostAmbientPermission() {
    return PermissionSpec{
        "logos-core-nim.host-ambient",
        logos::sdk::cbor::encode(Value::map({})),
    };
}

PermissionSpec GrantBuilder::makeFsPermission(std::string_view shortName,
                                              const std::vector<std::string>& paths) {
    const Value body = Value::map({
        Entry{Value::text("paths"), Value::array(toTextValues(paths))},
    });
    return PermissionSpec{canonicalPermissionName(shortName), logos::sdk::cbor::encode(body)};
}

PermissionSpec GrantBuilder::makeNetPermission(std::string_view shortName,
                                               const std::vector<std::string>& protocols,
                                               std::string_view scope,
                                               const std::vector<std::uint16_t>& tcpPorts) {
    std::vector<Entry> entries;
    if (!protocols.empty()) {
        entries.push_back(Entry{Value::text("protocols"), Value::array(toTextValues(protocols))});
    }
    // Strictly accept only `permission-profile.v2` scopes: "loopback" or "any" (omit otherwise).
    if (scope == "loopback" || scope == "any") {
        entries.push_back(Entry{Value::text("scope"), Value::text(scope)});
    }
    if (!tcpPorts.empty()) {
        std::vector<Value> ports;
        ports.reserve(tcpPorts.size());
        for (std::uint16_t port : tcpPorts) ports.push_back(Value::uint(port));
        entries.push_back(Entry{Value::text("tcp_ports"), Value::array(sortCanonicalSet(std::move(ports)))});
    }
    return PermissionSpec{
        canonicalPermissionName(shortName),
        logos::sdk::cbor::encode(Value::map(std::move(entries))),
    };
}

PermissionSpec GrantBuilder::makeProcessSpawnPermission(std::optional<std::uint16_t> maxProcesses) {
    std::vector<Entry> entries;
    if (maxProcesses) {
        entries.push_back(Entry{Value::text("max_processes"), Value::uint(*maxProcesses)});
    }
    return PermissionSpec{
        "logos-core-nim.process-spawn",
        logos::sdk::cbor::encode(Value::map(std::move(entries))),
    };
}

PermissionSpec GrantBuilder::makeResourcesPermission(std::optional<std::uint64_t> maxMemoryBytes,
                                                     std::optional<std::uint32_t> maxOpenFiles,
                                                     std::optional<std::uint64_t> maxFileSizeBytes,
                                                     std::optional<std::uint64_t> maxCpuSeconds) {
    std::vector<Entry> entries;
    if (maxMemoryBytes) {
        entries.push_back(Entry{Value::text("max_memory_bytes"), Value::uint(*maxMemoryBytes)});
    }
    if (maxOpenFiles) {
        entries.push_back(Entry{Value::text("max_open_files"), Value::uint(*maxOpenFiles)});
    }
    if (maxFileSizeBytes) {
        entries.push_back(Entry{Value::text("max_file_size_bytes"), Value::uint(*maxFileSizeBytes)});
    }
    if (maxCpuSeconds) {
        entries.push_back(Entry{Value::text("max_cpu_seconds"), Value::uint(*maxCpuSeconds)});
    }
    return PermissionSpec{
        "logos-core-nim.resources",
        logos::sdk::cbor::encode(Value::map(std::move(entries))),
    };
}

std::vector<std::string> GrantBuilder::grantsIssuedByCli(const std::vector<GrantSummary>& grants,
                                                        std::string_view cliInstance) {
    std::vector<std::string> out;
    for (const auto& g : grants) {
        if (g.grant_id.empty() || g.status != "active") continue;
        if (g.issuer_kind != "module" || g.issuer_module_instance != cliInstance) continue;
        out.push_back(g.grant_id);
    }
    return out;
}

std::vector<UninstallTeardownStep> GrantBuilder::planUninstallTeardown(
    std::string_view instanceId,
    std::string_view moduleName,
    std::string_view packageName,
    std::string_view packageVersion,
    const std::vector<std::string>& grantIdsToRevoke) {
    std::vector<UninstallTeardownStep> steps;
    // Fable's order (basecamp-builtin-backends.md, the upgrade order, which uninstall shares): the
    // app's screen and view are closed and its backend stopped before the pin moves, so nothing of
    // the app runs while its grants and pin go. Then [G975] logosd's order: revoke-auto-grants (for
    // a UI app it removes the app's view pair around its own steps), clear-package-pin, and the
    // backend's retirement.
    if (!instanceId.empty()) {
        steps.push_back({UninstallTeardownStep::Kind::StopModule, std::string(instanceId), {}});
    }
    if (!instanceId.empty() || !packageName.empty()) {
        steps.push_back({UninstallTeardownStep::Kind::RevokeAutoGrants, std::string(instanceId),
                         std::string(packageName)});
    }
    if (!moduleName.empty()) {
        steps.push_back({UninstallTeardownStep::Kind::ClearPackagePin, std::string(moduleName), {}});
    }
    if (!instanceId.empty()) {
        steps.push_back({UninstallTeardownStep::Kind::RetireModule, std::string(instanceId), {}});
    }
    for (const auto& gid : grantIdsToRevoke) {
        if (!gid.empty()) {
            steps.push_back({UninstallTeardownStep::Kind::RevokeGrant, std::string(instanceId), gid});
        }
    }
    if (!packageName.empty()) {
        steps.push_back({UninstallTeardownStep::Kind::RemovePackage, std::string(packageName),
                         std::string(packageVersion)});
    }
    return steps;
}

}  // namespace logos::lcn

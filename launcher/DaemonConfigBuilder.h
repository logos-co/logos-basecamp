#pragma once
// DaemonConfigBuilder.h: Pure, zero-Qt builder for `logos-core-nim.daemon-config.v1`
// under Phase 5 B1 (`G1260`, `G1263`, `B1-C1`, `B1-C3`, `B1` §13.2 #2).
//
// Invariants enforced by construction:
//   - Omits `dc.ui_views` completely (`B1-C3`).
//   - Uses `permissions.profile = "logos-core-nim.permission-profile.v3"` (supports `logos-core-nim.display`).
//   - Module name `"basecamp_shell"`, non-reserved instance ID `"shell"` (`B1-C1`).
//   - `runtime.host_programs`:
//       * `qt-host` -> `lcn-qt-host`, forwarding display/Qt vars + `LD_LIBRARY_PATH` on Linux (`B1` §13.2 #2).
//       * `qt-view-host` -> `lcn-qt-view-host`, `env: []` (NEVER forwards `LD_LIBRARY_PATH`!).
//   - `runtime.require_host_assignment = true`.
//   - `host_program_assignments`: `[{ module: "basecamp_shell", instance: "shell", program: "qt-host" }]`.
//   - `package_manager.readers` explicitly lists `"lcn_call"`, `"shell"`, and built-in reader backends (`B1-C3`).
//   - Explicit CA policy rules (`capability-authority`), every set-valued array sorted strictly ascending
//     by deterministic-CBOR bytes (`[G377]`):
//       * `lcn_call` gets `call`/`establish-route`/`renew-route` ONLY on `basecamp_shell_link`
//         (all four methods) at `providers: { instances: ["shell"] }`, NEVER on
//         `consent_prompt`! (Read-only `discover` on `basecamp_shell`'s served contracts is included so
//         `lcn_call`'s `describe_provider` passes `SPEC CA l.249-256`.)
//       * `"shell"` gets explicit `runtime-control`, `module-execution` + `permission` (`host-ambient`,
//         `display`), `inspect`, `revoke`, and optional `intents` / `package_manager` rules.
//       * `call_audit` / `commitment` NEVER sets `retain-root` on `consent_prompt` rules (`B1-C3`).

#include "../app/interfaces/InstanceNames.h"

#include <logos/sdk/cbor.hpp>

#include <array>
#include <cstdint>
#include <functional>
#include <map>
#include <optional>
#include <string>
#include <vector>

namespace logos::launcher {

struct ShellArtifactSpec {
    std::string instance = "shell";
    std::string libPath;                           // absolute path to libbasecamp_shell.{so,dylib}
    std::array<std::uint8_t, 32> blake3Hash{};     // verified BLAKE3-256 digest
    std::array<std::uint8_t, 32> primaryRoot{};    // basecamp_shell.root
    std::array<std::uint8_t, 32> consentRoot{};    // consent_prompt.root
    std::array<std::uint8_t, 32> linkRoot{};       // basecamp_shell_link.root
    std::array<std::uint8_t, 32> openLinkRoot{};   // basecamp_shell_link.open_link method root
    std::array<std::uint8_t, 32> waitWindowRoot{}; // basecamp_shell_link.wait_window method root
    std::array<std::uint8_t, 32> otherVersionRoot{};  // basecamp_shell_link.other_version_started method root
    std::array<std::uint8_t, 32> renewedRoot{};       // basecamp_shell_link.session_renewed method root
    std::vector<std::uint8_t> configDeclaration;   // basecamp_shell.configuration-declaration.cbor
};

struct ShellConfigSpec {
    std::string ctlSocket;
    std::string cliSocket;
    std::string userDir;
    std::string sessionDir;
    std::string pmStateDir;
    std::string nodeMode = "managed";              // "managed" | "external" | "remote"
    std::optional<std::string> remoteEndpoint;
    std::optional<std::string> remoteNodeName;
    std::optional<std::string> remoteRuntimeId;
    std::optional<std::string> intentsAttention;   // "bundled" | "interactive" | "immediate"
    // The built-in apps' backends found for this session (G1459), by the names that they had first.
    std::vector<std::string> builtInBackends;
    logos::builtin::InstanceNames builtInInstances;
    std::optional<bool> developmentTrust;
    std::optional<std::uint32_t> windowWidth;
    std::optional<std::uint32_t> windowHeight;
};

struct CompanionModuleSpec {
    std::string instance;
    std::string module;
    std::string libPath;
    std::array<std::uint8_t, 32> blake3Hash{};
    std::string placement = "process";             // "process" | "sandbox"
    bool autoStart = false;
    std::optional<std::string> stateAssignment;
    std::optional<std::array<std::uint8_t, 32>> primaryContract;
    std::vector<std::array<std::uint8_t, 32>> implements;
    std::vector<std::uint8_t> configDeclaration;
    // The value that it is provisioned with, if any. It may name other built-ins, by the names they have now.
    std::function<logos::sdk::cbor::Value(const logos::builtin::InstanceNames&)> provisioned;
    bool pmReader = false;                         // include in `package_manager.readers`
    bool allowConsentPrompt = false;               // backend declares `requires: consent_prompt`
};

struct IntentsPolicySpec {
    std::string instance = "intents";
    std::string module = "intents_module";
    std::array<std::uint8_t, 32> contractRoot{};
    std::vector<std::array<std::uint8_t, 32>> presenterMethods;
    std::vector<std::array<std::uint8_t, 32>> presenterEvents;
    std::vector<std::array<std::uint8_t, 32>> shellRequesterMethods;
    std::vector<std::array<std::uint8_t, 32>> backendRequesterMethods;
    std::optional<std::array<std::uint8_t, 32>> invokeIntentMethodRoot;
    std::vector<std::string> invokeIntentCallers;  // e.g. package_manager_ui_backend, user app backends
};

struct PackageManagerSpec {
    std::string state = "pm";
    std::string libPath;                           // optional companion override
    std::optional<std::array<std::uint8_t, 32>> libHash;
    std::string storageName = "local";
    std::string storageInstance = "local_store";
    std::vector<std::pair<std::string, std::string>> extraStorageBindings;  // e.g. {"https", "https_fetch"}
    std::array<std::uint8_t, 32> catalogDigest{};
    bool allowRuntimePins = true;
    std::vector<std::string> extraReaders;         // built-in reader backends (merged with lcn_call + shell)
};

// [B2 Wave 3, B2-C4] Configured built-in Q5 view module (e.g., `package_manager_ui_view`,
// `app_manager_ui_view`): runs in sandboxed `qt-view-host` with its verified format-1 stub,
// protected `resource_folder`, C2 `"surface"` channel targeting `"basecamp_shell"` (omitted
// `target_instance`), `logos-core-nim.display` permission, and CA route to its paired backend.
struct BuiltInQ5ViewSpec {
    std::string appId;                             // e.g. "package_manager_ui"
    std::string backendInstance;                   // e.g. "package_manager_ui_backend"
    std::string viewModule;                        // e.g. "package_manager_ui_view"
    std::string viewInstance;                      // e.g. "package_manager_ui_view"
    std::string stubPath;                          // absolute path to untouched lib<view>.view.{so,dylib}
    std::array<std::uint8_t, 32> stubHash{};       // verified format-1 stub BLAKE3-256
    std::string resourceDir;                       // canonical absolute path to <view>/ Q5 folder
    std::vector<std::uint8_t> qtViewConfigDecl;    // qt_view_config.configuration-declaration.cbor
    std::array<std::uint8_t, 32> backendContractRoot{};
};

// [B2-C4] Read-only S22-equivalent `logos_package_manager` CA policy for built-in reader backends
// (`package_manager_ui_backend`, `app_manager_ui_backend`) — NEVER write/install/remove methods!
struct PmReadPolicySpec {
    std::string instance = "package_manager";
    std::array<std::uint8_t, 32> contractRoot{};
    std::vector<std::array<std::uint8_t, 32>> readMethods;
    std::vector<std::array<std::uint8_t, 32>> readEvents;
    std::vector<std::string> readers;
};

// [B2-C4] Read-only S22-equivalent `lcn.storage_fetch` (`stat_object`, `read_object`) CA policy.
struct StorageFetchReadPolicySpec {
    std::array<std::uint8_t, 32> contractRoot{};
    std::vector<std::array<std::uint8_t, 32>> readMethods;
    std::vector<std::string> providers;
    std::vector<std::string> readers;
};

struct DaemonConfigSpec {
    std::string runtimeInstanceId;
    std::string runDir;                            // ctl.socket_dir & cli.socket_dir
    std::string moduleHostPath;
    std::string qtHostPath;
    std::string qtViewHostPath;
    bool isLinux = true;
    bool isWindows = false;                        // [WS6-4, G1127, O11] Windows Form B ("ui" group + explicit "plain" host program)
    bool useFormBGroup = false;                    // [B1-B, WS6-4, G1266] Shared host group "ui" (always on when !isLinux || isWindows)
    bool disclaimResponsibility = false;           // [G1101] macOS-only `qt-host` privacy identity (NEVER on Windows!)
    bool forwardLdLibraryPathToQtHost = true;      // B1 §13.2 #2: qt-host ONLY, NEVER qt-view-host!
    std::optional<std::string> cliLibPath;
    std::optional<std::array<std::uint8_t, 32>> cliLibHash;

    ShellArtifactSpec shell;
    ShellConfigSpec shellConfig;

    std::vector<CompanionModuleSpec> extraModules;
    std::vector<BuiltInQ5ViewSpec> builtInQ5Views;
    std::optional<PackageManagerSpec> packageManager;
    std::optional<IntentsPolicySpec> intentsPolicy;
    std::optional<PmReadPolicySpec> pmReadPolicy;
    std::optional<StorageFetchReadPolicySpec> storageFetchReadPolicy;

    logos::builtin::InstanceNames names;           // put in by useNames()
};

// A spec is made with the names that the built-ins had first. This puts in the ones that they have in this session.
void useNames(DaemonConfigSpec& spec, logos::builtin::InstanceNames names);

class DaemonConfigBuilder {
public:
    static constexpr const char* kShellModule = "basecamp_shell";
    static constexpr const char* kQtHostProgram = "qt-host";
    static constexpr const char* kQtViewHostProgram = "qt-view-host";
    static constexpr const char* kPlainHostProgram = "plain";
    static constexpr const char* kUiHostGroup = "ui";
    static constexpr const char* kCliInstance = "lcn_call";

    // Encodes `basecamp_shell_config.config` into deterministic CBOR.
    static std::vector<std::uint8_t> encodeShellConfig(const ShellConfigSpec& cfg);

    // Builds the full `logos-core-nim.daemon-config.v1` CBOR value.
    static logos::sdk::cbor::Value build(const DaemonConfigSpec& spec);

    // Convenience: builds and encodes to deterministic CBOR bytes.
    static std::vector<std::uint8_t> buildCbor(const DaemonConfigSpec& spec);

    // Builds a canonical initial `logos-core-nim.trust.v2` CBOR document.
    static std::vector<std::uint8_t> buildInitialTrustCbor(bool development);

    // The package's own deny: the shell and the system's instances never ask `consent_prompt` for a consent.
    static logos::sdk::cbor::Value consentGuard(const std::string& shell, const std::array<std::uint8_t, 32>& consentRoot);

    // Canonical deterministic-CBOR set sort + deduplication (`[G377]`).
    static std::vector<logos::sdk::cbor::Value> sortCanonicalSet(
        std::vector<logos::sdk::cbor::Value> items);
};

}  // namespace logos::launcher

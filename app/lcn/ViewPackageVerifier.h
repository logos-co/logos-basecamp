#pragma once
// ViewPackageVerifier.h: Pre-write installer verification for Q5 view module packages
// (`G1267`, `B1-C6`, `basecamp-refactor-plan.md` §1.1, §1.3, `presentation-profile.md` §2.4).
//
// Runs BEFORE ANY protected configuration (`set-package-pin`, `configure-module-install`,
// `create_module`, or permission grant) is written to `logosd`:
//   1. Reads `<pm_state_dir>/install/index.cbor`, `<rid>/record.cbor`, and `<rid>/manifest.cbor`
//      via `O_NOFOLLOW` and verifies `record.cbor`'s `manifest_commitment` matches
//      `expectedManifestRoot` (from `InstallPlan.approved`) BEFORE reading `r/<rid>/a/`.
//   2. Identifies EVERY view module declared in the package and checks ALL of them fail-closed:
//      a. Consumer-only declaration: NO `primary_contract`, NO `implements`, NO `extends`.
//      b. Protected `qt_view.config` declaration (`SPEC CONFIGURATION l.134`): NO `default_artifact`,
//         NO `live_reconfiguration: true`, exact 4-key `schema_commitment` matching `qt_view.config`.
//      c. Zero `module-binary` artifacts inside `<view_module>/` (`D1-3` precondition).
//      d. Reads `<view_module>/view.cbor` (`O_NOFOLLOW`), rejects unsupported `stub_format > 1`
//         with an actionable upgrade message, verifies manifest stub digest via `lcn_sc_check`
//         (`kind == LCN_SC_STUB`), AND verifies actual on-disk BLAKE3-256 of the installed stub
//         file matches the manifest digest.
//      e. Runs `lcn_view_kit_core`'s `lcn::view_kit::checkPaths({viewDir}, { .isViewDir = true })`
//         (`ViewResources::checkFolder` `O_NOFOLLOW` + `ViewFiles::validateViewResourceFolder`
//         + `QmlChecker` static AST rules).

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace logos::lcn {

struct VerifiedViewModule {
    std::string moduleName;
    std::string resourceSubdir;        // e.g. "<view_module>"
    std::string entryPath;             // e.g. "Main.qml"
    std::string title;                 // App-supplied title from view.cbor (untrusted text)
    std::uint8_t stubFormat = 1u;
    std::array<std::uint8_t, 32> stubDigest{};
    bool requiresConsentPrompt = false;
};

struct VerifiedBackendModule {
    std::string moduleName;
    bool requiresConsentPrompt = false;
    bool requiresIntentsModule = false;
};

struct ValidatedQ5ViewMeta {
    std::string viewModule;
    std::string resourceDir;
    std::string entry;
    std::string title;   // untrusted app-supplied text ([presentation-profile.md §4])
    std::string icon;    // optional relative PNG path inside resourceDir
};

struct ViewPackageVerifyOptions {
    // Expected `qt_view.config` schema roots (32 bytes each), computed from
    // `lcn-view-kit/share/lcn-view-kit/qt_view_config.cddl` (never hand-typed!).
    std::array<std::uint8_t, 32> qtViewConfigSchemaRoot{};
    std::array<std::uint8_t, 32> qtViewConfigSubtreeRoot{};
    // Optional `consent_prompt` / `intents_module` contract roots (32 bytes each) to detect
    // declared `requires` for per-install CA grants (`B1A-R9`, `GPA-C2`).
    std::optional<std::array<std::uint8_t, 32>> consentPromptRoot;
    std::optional<std::array<std::uint8_t, 32>> intentsModuleRoot;
    // If true, checks `lcn_sc_check` for the host platform stub digest (default true).
    bool checkStubDigest = true;
    // If true, runs `lcn::view_kit::checkPaths` (`ViewResources::checkFolder` + `QmlChecker`, default true).
    bool checkViewResources = true;
};

struct ViewPackageVerificationResult {
    bool ok = false;
    std::string error;
    std::string recordId;
    std::string artifactsDir;
    std::vector<VerifiedViewModule> viewModules;
    std::vector<VerifiedBackendModule> backendModules;
};

class ViewPackageVerifier {
public:
    // Full pre-write verification from the Package Manager's state directory (`pm_state_dir` from
    // `basecamp_shell.config`, `B1-C6`). Verifies `record.cbor`'s `manifest_commitment.value_root`
    // matches `expectedManifestRoot` BEFORE inspecting any file under `install/r/<rid>/a/`.
    static ViewPackageVerificationResult verifyInstalledPackage(
        const std::string& pmStateDir,
        const std::string& packageName,
        const std::string& packageVersion,
        std::span<const std::uint8_t> expectedManifestRoot,
        const ViewPackageVerifyOptions& opts);

    // Direct verification of a package record directory (`recordDir` containing `m/record.<gen>` &
    // `m/manifest.cbor` under the real PM layout, or `record.cbor` & `manifest.cbor` in fixtures,
    // plus `a/`). When `generation > 0`, reads strictly `m/record.<generation>` & `m/manifest.cbor`.
    static ViewPackageVerificationResult verifyRecordDir(
        const std::string& recordDir,
        const std::string& packageName,
        const std::string& packageVersion,
        std::span<const std::uint8_t> expectedManifestRoot,
        const ViewPackageVerifyOptions& opts,
        std::uint64_t generation = 0u);

    // Loads `qt_view.config` schema_root & schema_subtree_root from a `lcn-view-kit config-decl`
    // CBOR file (zero hand-typed constants!).
    static bool loadQtViewConfigRootsFromDeclCbor(
        const std::string& declCborPath,
        std::array<std::uint8_t, 32>& outSchemaRoot,
        std::array<std::uint8_t, 32>& outSubtreeRoot,
        std::string* errorOut = nullptr);

    // [B1A-R10] Validates an installed Q5 view resource folder (`O_NOFOLLOW` `view.cbor` +
    // `lcn_view_kit_core` `checkPaths` / `validateViewResourceFolder`) and returns its parsed
    // metadata (with `title` tagged as untrusted app-supplied text per presentation-profile §4).
    static std::optional<ValidatedQ5ViewMeta> inspectVerifiedViewFolder(
        const std::string& viewModule,
        const std::string& resourceDir,
        std::string* errorOut = nullptr);
};

}  // namespace logos::lcn

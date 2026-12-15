#pragma once

// Basecamp's built-in apps as configured view pairs (Fable's ruling,
// tier5-plans/fable-checks/basecamp-builtin-backends.md; logosd's side and the wire are G984).
// Each built-in app's backend is a configured `hosted_dynamic` module whose library comes with
// Basecamp, and daemon-config `ui_views.builtin_apps` states the pair, so logosd composes the app
// a view instance of its own, as `module create --package` does for an installed app. Nothing here
// is online: the managed config states it at `logosctl init`, and it changes offline, with the
// bundle. These are the pieces that config writes, kept pure for their tests.

#include <logos/sdk/cbor.hpp>

#include <QString>
#include <QStringList>

#include <array>
#include <cstdint>
#include <map>
#include <optional>
#include <span>
#include <string>
#include <vector>

namespace logos::lcn {

struct BuiltInAppSpec {
    QString app;                                   // a row of DefaultApps.h, e.g. "package_manager_ui"
    QString backend;                               // its backend's instance and module, "<app>_backend"
    QString libPath;                               // the bundle's lib<backend>.{so,dylib,dll}
    std::vector<std::uint8_t> libHash;             // BLAKE3-256 of libPath
    std::array<std::uint8_t, 32> contractRoot{};   // primary root of the bundle's ui/<backend>.lcnbd
    std::vector<std::uint8_t> configDecl;          // optional G1048 configuration-declaration.cbor beside libPath
};

// A built-in app as the bundle carries it: its backend `<app>_backend`, the backend's library at
// `libPath` (hashed here), its contract description at `lcnbdPath` (its primary root), and—when
// staged beside `libPath`—its `<backend>.configuration-declaration.cbor` (G1048). Nullopt, with
// `errorOut` saying why, when a required file is missing or unreadable: that app then gets no pair,
// and does not open.
std::optional<BuiltInAppSpec> builtInAppFromBundle(const QString& app, const QString& libPath,
                                                   const QString& lcnbdPath, QString* errorOut = nullptr);

// The backend's `modules` entry: `hosted_dynamic` with the bundle's library and its hash, its
// `primary_contract` the pair's `contract_root` (logosd checks they are equal, G984), placement
// `process` (`sandbox` on Linux and macOS once Track B allows it; Windows stays `process`). When
// `spec.configDecl` is present (G1048), emits `configuration` and `provisioned_configuration`
// pointing `intents` at `intentsInstance`; no `state_assignment` (the backends keep no state). It
// is not in `orchestration.start`: it starts, before its view, when its app opens.
logos::sdk::cbor::Value builtInBackendModule(const BuiltInAppSpec& spec,
                                             const QString& intentsInstance = QStringLiteral("intents"));

// `ui_views.builtin_apps`: one `{app, backend, contract_root}` per built-in app, ordered by app.
logos::sdk::cbor::Value builtInAppsList(std::vector<BuiltInAppSpec> specs);

// The built-in apps managed mode marks to run in Basecamp's process, where there is no view host
// (Q-C (a)): `inProcess`, then each of `apps` that has a pair in `specs`, once. An app the bundle
// did not complete has no pair in `builtin_apps`, so it is not marked: logosd refuses an
// `in_process` name that is no built-in app (G1050).
QStringList markBuiltInsInProcess(const std::vector<BuiltInAppSpec>& specs, const QStringList& apps,
                                  QStringList inProcess);

// `package_manager.readers` when built-in backends are configured: logosd's default pair
// (`lcn_call`, `basecamp_shell`) and the backends, sorted. A given list replaces the default, and
// logosd adds nothing to it.
logos::sdk::cbor::Value packageManagerReaders(const std::vector<BuiltInAppSpec>& specs);

// intents_module's provisioned configuration (G985; its `contracts/intents_config.cddl`,
// `intents_config.config`): the one instance that may register as presenter, `basecamp_shell` (the
// shell reaches the module through that relay instance); the instances that may ask the three
// confirmation intents, the built-in backends, sorted; and, when App Manager is configured,
// `basecamp.apps.launch` restricted to its backend (G985's `restricted_intents`). The module compares
// every name with the caller the Runtime authenticated. Each name is a configured instance (G985's
// condition 3): `basecamp_shell` is logosd's, and each backend has its `modules` entry
// (builtInBackendModule) whenever it is listed here.
logos::sdk::cbor::Value intentsConfiguration(const std::vector<BuiltInAppSpec>& specs);

// intents_module's description as managed mode reads it (G985): its package's `intents_module.lcnbd`
// (a `logos-binding-description` v1, generated; the module's describe-check recomputes every
// declaration's `subtree`), staged beside the library with the package's `intents_module.root`. The
// primary document (`place: "primary"`) gives the contract root, which must equal the root file's,
// and each `method` and `event` declaration's root (its `subtree`), by bare name. No root is typed.
struct IntentsDescription {
    std::array<std::uint8_t, 32> contractRoot{};
    std::map<std::string, std::array<std::uint8_t, 32>> methods;  // "register_presenter" → root
    std::map<std::string, std::array<std::uint8_t, 32>> events;   // "intent_requested_event" → root
};

// Nullopt, with `errorOut` saying why, when the bytes are not such a description, or its contract
// root is not `rootHex` (the package's `intents_module.root`, 64 hex digits): fail closed, so the
// shell gets no intents target and the backends no intents rules.
std::optional<IntentsDescription> readIntentsDescription(std::span<const std::uint8_t> lcnbd,
                                                         const QString& rootHex, QString* errorOut = nullptr);

// basecamp_shell's side (logosd's S17 at the `ui_views.intents` instance): the presenter's methods
// and events (basecamp-fixes' wire, from Fable's table).
inline constexpr std::array<const char*, 3> kPresenterMethods{"register_presenter", "list_pending_intents",
                                                              "respond_intent"};
inline constexpr std::array<const char*, 2> kPresenterEvents{"intent_requested_event", "intent_resolved_event"};
// The shell's own requests (Fable's ruling (D), G1032's `requester_methods`): what the person did in
// the shell's own surface, never a view's request. Never a confirmation method: the presenter does
// not ask confirmations, and intents_module refuses its invoke_intent of one (`unauthorised`).
inline constexpr std::array<const char*, 3> kShellRequesterMethods{"invoke_intent", "get_intent_result",
                                                                   "cancel_intent"};

// A built-in backend's side (Fable's table): every built-in backend asks the three confirmations and
// follows or cancels its own requests; App Manager's also invokes intents (basecamp.apps.launch,
// which the module restricts to it, intentsConfiguration).
inline constexpr std::array<const char*, 5> kRequesterMethods{"confirm_install", "confirm_upgrade",
                                                              "confirm_uninstall", "get_intent_result",
                                                              "cancel_intent"};
inline constexpr const char* kLauncherApp = "app_manager_ui";
inline constexpr const char* kLauncherMethod = "invoke_intent";

// `ui_views.intents`: `{instance, contract_root, presenter_methods, presenter_events, ?
// requester_methods}`, the roots sorted. `requester_methods` (the shell's own requests) only with
// `shellRequests`; without it the Capability Authority refuses the shell's invoke_intent. Nullopt
// when the description lacks one of them.
std::optional<logos::sdk::cbor::Value> uiViewsIntents(const IntentsDescription& d, const QString& instance,
                                                      bool shellRequests, QString* errorOut = nullptr);

// The operator rules managed mode writes for the built-in backends at the intents instance, one
// `allow` per backend: `discover` on the module's contract (no provider), and `call`,
// `establish-route`, `renew-route` at that instance, its `access.methods` the roots above. Nullopt
// when the description lacks one of them. The Package Manager's and the storage fetch's rules are
// logosd's (S22): managed mode lists the backends in `package_manager.readers` and writes no rule.
std::optional<std::vector<logos::sdk::cbor::Value>> builtInIntentsRules(const IntentsDescription& d,
                                                                         const QString& intentsInstance,
                                                                         const std::vector<BuiltInAppSpec>& specs,
                                                                         QString* errorOut = nullptr);

}  // namespace logos::lcn

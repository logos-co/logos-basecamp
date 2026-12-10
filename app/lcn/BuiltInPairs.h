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

#include <array>
#include <cstdint>
#include <optional>
#include <span>
#include <vector>

namespace logos::lcn {

struct BuiltInAppSpec {
    QString app;                                   // a row of DefaultApps.h, e.g. "package_manager_ui"
    QString backend;                               // its backend's instance and module, "<app>_backend"
    QString libPath;                               // the bundle's lib<backend>.{so,dylib,dll}
    std::vector<std::uint8_t> libHash;             // BLAKE3-256 of libPath
    std::array<std::uint8_t, 32> contractRoot{};   // primary root of the bundle's ui/<backend>.lcnbd
};

// A built-in app as the bundle carries it: its backend `<app>_backend`, the backend's library at
// `libPath` (hashed here) and its contract description at `lcnbdPath` (its primary root). Nullopt,
// with `errorOut` saying why, when either is missing or unreadable: that app then gets no pair, and
// does not open.
std::optional<BuiltInAppSpec> builtInAppFromBundle(const QString& app, const QString& libPath,
                                                   const QString& lcnbdPath, QString* errorOut = nullptr);

// The backend's `modules` entry: `hosted_dynamic` with the bundle's library and its hash, its
// `primary_contract` the pair's `contract_root` (logosd checks they are equal, G984), placement
// `process` (`sandbox` on Linux and macOS once Track B allows it; Windows stays `process`). No
// `configuration` or `state_assignment`: the contracts declare no configuration and the backends
// keep no state. It is not in `orchestration.start`: it starts, before its view, when its app opens.
logos::sdk::cbor::Value builtInBackendModule(const BuiltInAppSpec& spec);

// `ui_views.builtin_apps`: one `{app, backend, contract_root}` per built-in app, ordered by app.
logos::sdk::cbor::Value builtInAppsList(std::vector<BuiltInAppSpec> specs);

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

// The methods basecamp_shell calls on intents_module (main.cpp's presenter: claim and declare_shell
// are register_presenter, next_work is list_pending_intents, answer is respond_intent, shell_request
// is invoke_intent). A method added there needs its name here, or the relay refuses it.
inline constexpr std::array<const char*, 4> kPresenterMethods{
    "register_presenter", "list_pending_intents", "respond_intent", "invoke_intent"};

// basecamp_shell's `intents` target, daemon-config `ui_views.intents` (G985; logosd scopes the shell
// to these methods at that instance, S17, and keeps `logosctl` off the module's settings, S21): the
// instance of the `modules` entry managed mode writes for intents_module, the module's primary
// contract root and the declaration roots of kPresenterMethods. Each root is read from the module's
// own description (its package's `intents_module.lcnbd`, generated, every `subtree` checked by the
// module's describe-check), never typed. No events: the shell asks for its work.
struct IntentsTargetSpec {
    QString instance;
    std::array<std::uint8_t, 32> contractRoot{};
    std::vector<std::array<std::uint8_t, 32>> methodRoots;  // one per kPresenterMethods, sorted
};

// The target from the module's description (a `logos-binding-description`, lcnbd v1): its primary
// document's `root`, and the `subtree` of each `method` declaration named `<namespace>.<method>`.
// Nullopt, with `errorOut` saying why, when the bytes are not such a description or a method is
// missing: then the shell has no intents target, as before.
std::optional<IntentsTargetSpec> intentsTargetFromDescription(const QString& instance,
                                                              std::span<const std::uint8_t> lcnbd,
                                                              QString* errorOut = nullptr);

// `ui_views.intents`: `{instance, contract_root, presenter_methods}`.
logos::sdk::cbor::Value uiViewsIntents(const IntentsTargetSpec& target);

}  // namespace logos::lcn

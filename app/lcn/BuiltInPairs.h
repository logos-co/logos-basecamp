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

}  // namespace logos::lcn

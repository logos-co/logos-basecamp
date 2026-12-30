# Mock Backend (`mock/`)

Run the Basecamp shell UI against a JSON fixture with no live `logosd` daemon or backend module subprocesses. Module
lists, dependency edges, and resource telemetry come from a fixture file.

```bash
nix build .#app-mock && ./result/bin/LogosBasecamp
```

A portable directory bundle is also available via `nix build .#bin-bundle-dir-mock`.

The sidebar displays `Development build (Mocked)` in the warning color so a fixture build is never mistaken for a live node.

## How it works

Basecamp's `CoreModuleManager` codes against `app/interfaces/ICoreRuntime.h`. Two implementations exist:

| Implementation | Role | Compiled when |
|---|---|---|
| `app/lcn/LcnCoreRuntime.cpp` | Production runtime backed by `logosd` | `LOGOS_USE_MOCK_BACKEND=OFF` |
| `mock/src/FixtureCoreRuntime.cpp` | Fixture-backed mock runtime | `LOGOS_USE_MOCK_BACKEND=ON` |

`MockBackendFixture` (`mock/src/MockBackendFixture.{h,cpp}`) expands fixture placeholders (`{PLUGINS_DIR}`,
`{MODULES_DIR}`, `{APP_DIR}`, `{LIB_EXT}`), writes the resolved JSON under the user data directory, and exports
`LOGOS_MOCK_FIXTURE`. `FixtureCoreRuntime` answers `knownModules()`, `loadedModules()`, `loadModule()`,
`unloadModule()`, `refreshModules()`, and `allStats()` directly from that resolved JSON without spawning any daemon
or module processes.

## Fixture file

The default fixture lives at `mock/fixtures/mock-backend.json` (compiled in as a Qt resource). Set
`LOGOS_MOCK_FIXTURE=/path/to/custom.json` to override it without rebuilding.

### Scope

- **Mocked:** `ICoreRuntime` module discovery, load/unload dependency resolution, and per-module stats.
- **Not mocked:** live `logosd` store operations (`StoreOrder` / `UninstallOrder`), `consent_prompt` rounds, and
  multi-process Q5 view hosting — use `.#app` / `.#app-form-b` and `.#b2-e2e-test` / `.#b2-form-b-e2e-test` to
  exercise the full `logosd` stack.

## Tests

```bash
nix build .#mock-tests -L
# Or run standalone:
./mock/tests/run-standalone.sh
```

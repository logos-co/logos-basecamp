# shell-preview

A standalone CMake harness (`shell-preview/CMakeLists.txt`) that renders the real `main_ui` Qt plugin against an
in-memory `FixtureBackend` over `IShellHost`, with **zero Logos runtime dependencies** in the process.

Because `main_ui` exports zero Logos runtime symbols (enforced by `symbol-gate`), `shell-preview` lets UI developers
iterate on `main_ui`'s sidebar, Welcome screen, Settings views, and dialogs without building or running `logosd`,
`logos-core-nim`, or `logos-qt-host`.

> **Note:** `shell-preview` is a standalone CMake target (`shell-preview/CMakeLists.txt`), not a top-level `flake.nix`
> package output. For a Nix-built fixture shell, use `nix build .#app-mock` (see [../mock/README.md](../mock/README.md)).

## What it renders vs. `.#app-mock`

| Capability | `.#app-mock` | `shell-preview` |
|---|---|---|
| Module runtime (`ICoreRuntime`) | `FixtureCoreRuntime` (JSON fixture) | Absent (`FixtureBackend` implements `IShellHost` directly) |
| Logos SDK / contracts linked | Yes | None (Qt + `app/interfaces/` only) |
| `main_ui` shell QML | Renders | Renders |
| Q5 app views | Not hosted via `logosd` | Do not load |

## Fixture & CLI options

`shell-preview` loads `main_ui` via `QPluginLoader` and feeds it `shell-preview/fixtures/shell-fixture.json` (or an
external JSON file):

```text
-s, --shell    <path>   Path to the compiled main_ui plugin library
-f, --fixture  <path>   Path to a custom fixture JSON (defaults to the compiled-in fixture)
```

`FixtureBackend` exposes the `Q_PROPERTY`, `Q_INVOKABLE`, and signal surface that `src/Basecamp/Shell/ContentViews.qml`
and `src/Basecamp/Sidebar/SidebarPanel.qml` bind to. When adding new shell QML bindings to `MainUIBackend`, update
`FixtureBackend` if you use `shell-preview` to preview them.

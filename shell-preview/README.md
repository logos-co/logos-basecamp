# shell-preview

The Basecamp UI shell, running against a fixture, with **no Logos code in the
process**.

It loads the real, shipped `main_ui.so` — the same artifact the real host loads,
unmodified — and drives it through `IShellHost`. It links Qt and
`app/interfaces/` and nothing else: not liblogos, not logos-protocol, not
logos-qt-host, not logos-view-module-runtime.

That is the whole point. `main_ui.so` exports **zero** Logos symbols (check with
`nm -DC`), so the UI can be built and iterated on while the core is being
rewritten underneath, and a core change cannot reach this binary.

## Why this exists (and why it is the mobile starting point)

`.#app-mock` replaces the module *runtime* with a fixture, but keeps the entire
protocol/SDK layer: it ships `liblogos_protocol` and `liblogos_qt_host`, spawns
`ui-host`, `dlopen`s plugins, and runs the SDK code generator at build time. It
is the right tool for developing Basecamp on desktop without a working core.

`shell-preview` cuts lower. Nothing from the core is compiled, linked or shipped.
For a first mobile bring-up that matters, because it reduces "port Basecamp" to
"cross-compile Qt, the QML modules, and one small host you own".

| | `.#app-mock` | `shell-preview` |
|---|---|---|
| Module runtime | fixture | absent |
| logos-protocol / qt-host | **shipped** | absent |
| `ui-host` subprocess | **spawned** | absent |
| UI plugins (e.g. PMUI) | load and run | **do not load** |
| SDK code generation at build | **yes** | no |

## What renders

Everything in `main_ui`: the sidebar, App Manager, and Settings (Dashboard, Apps
Inspector, Module Inspector, Repositories, Plugin Interface) — 33 QML files.

What does **not** render: any UI plugin. Package Manager is
`plugins/package_manager_ui/`, loaded through `PluginLoader`, which is host-side
and pulls in `LogosAPI` and `ui-host`. Have the fixture report no installed UI
plugins and the sidebar simply shows no app icons.

## Build and run

```bash
nix run .#shell-preview
# or: nix build '.#shell-preview' && ./result/bin/basecamp-shell-preview
```

The wrapper defaults `--shell` to the `main_ui` built alongside it, so it works
with no arguments. Both defaults can be overridden:

```
-s, --shell    <path>   the main_ui plugin to load
-f, --fixture  <path>   fixture JSON (otherwise the compiled-in copy)
```

`fixtures/shell-fixture.json` supplies the backend data; its keys map to the
QML-bound members of `FixtureBackend`, its `FixtureSettings` and its `FixtureHome`
(which also reads `packageCatalog`, `recentApps` and `recentlyClosedApps` when
present). Editing it and passing `--fixture` avoids a rebuild.

Verified of the built output: **zero** logos-protocol / liblogos / logos-qt-host
/ logos-view-module-runtime paths in its nix closure, and no Logos symbols in the
binary.

## Scope of the fixture

`FixtureBackend` implements what the shell's QML uses of `MainUIBackend`, with
`FixtureSettings` in place of `SettingsService` (`backend.settings`), which
`Settings/SettingsPage.qml` uses, and `FixtureHome` in place of `HomeService`
(`backend.home`), which `Home/WelcomePage.qml` uses: its search filters the
fixture's `apps` by name and description, and Discover, Manage and "show all"
switch to the App Manager and Package Manager sections. The rest is used mostly in
`Shell/ContentViews.qml` and Legacy's `Legacy/SidebarPanel.qml`. Adding a
view usually means adding a property here.

## For mobile

The host is a desktop one — `QApplication`, `QMainWindow`, `QQuickWidget`. A
mobile variant is a second `IShellHost` implementation over `QGuiApplication` +
`QQuickWindow`, reusing this fixture backend unchanged. That file is the port;
the UI beneath it is not.

See `../MOBILE-HANDOFF.md`.

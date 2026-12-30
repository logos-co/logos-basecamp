# Making a shell

A shell is how Basecamp looks: its layout and its navigation. Two ship: Legacy,
the sidebar shell and the default, and Basecampium, the tabbed shell.
Everything else is the same in every shell and is not the shell's to build:
what is open, what is in front and which section is shown (Basecamp's frame
service), the dialogs, onboarding, notices, a stopped app's panel, the theme,
the shortcuts and Settings (the shell core, `shell-common/`).

The test shell in `tests/test-shell/shell/` is a whole shell in a few small
files: its entry, its frame, one QML file, its `CMakeLists.txt` and
`metadata.json`. Read it beside this page.

## What a shell may use

- **`shell-common/`**: the core (`ShellCore`), what a layout implements
  (`ShellFrame`), the typed client of Basecamp's frame service (`FrameClient`),
  the views the core hands the frame (`ShellViews`), and helpers for the theme
  and hot reload (`ThemeColours`, `ViewPlacement`, `ShellPicture`,
  `ShellDevQml`). Its QML modules come with it: `Basecamp.Settings`, `.Home`,
  `.Shell`, `.Common`, `.Installer`, `.Icons` and `.Backend`.
- **`app/interfaces/`**: the contract headers (`IShellView`, `IShellHost`,
  `ShellSections`, `DefaultApps`, …).
- **Basecamp's services**, in QML: `frame` (`basecamp.api.frame.v1`), and
  `backend.home` for a home screen; Settings gets `backend.settings` from the
  core.

Nothing else. A shell's CMake sees only those two folders, and
`tests/shell_core_boundary_test.cpp` fails if a shell includes or imports
anything else, or if `shell-common/` names a shell.

## The folder

```
shells/<name>/
├── CMakeLists.txt         links shell-common, builds the plugin
├── <Name>ShellView.h/.cpp  the plugin entry (any name)
├── <Name>Frame.h/.cpp      the layout (its name ends in Frame)
├── Basecamp/<Name>/*.qml   its QML (module Basecamp.<Name>)
└── metadata.json
```

Legacy's are `LegacyShellView`, `LegacyFrame` and `Basecamp.Legacy`; the
test shell's `TestShellView`, `TestShellFrame` and `Basecamp.TestShell`.

## The pieces

1. **The plugin entry** implements `IShellView` (`Q_PLUGIN_METADATA(IID
   IShellView_iid FILE "metadata.json")`). `createShell(host)` builds a
   `ShellCore` with a factory that makes the frame; `destroyShell` detaches the
   core from the host before deleting it; `hostAbiVersion()` returns
   `IShellHost_abi`, which Basecamp checks before using the plugin. Before its
   first view, it sets Qt Quick Controls' style to `Basic`
   (`QQuickStyle::setStyle`), as Legacy does: the design system's controls
   are drawn on it.
2. **The frame** is a `ShellFrame`. It shows what Basecamp's frame service
   holds, through `api()`:
   - each open app's view, `views().view(name)`, placed when its row arrives
     (`rowsInserted`) and taken out, its stopped panel too, when the row goes
     (`rowsAboutToBeRemoved`), before the host deletes the view and the core
     its panel;
   - Settings, `views().settings()`, and the section shown, `api()->section()`
     (`sectionChanged`);
   - the app in front, `api()->front()` (`frontChanged`); one on its way has
     no view yet, so what shows stays until it comes or fails;
   - a stopped app's panel, `views().stoppedPanel(name)`, in its view's place
     (the row's `dataChanged`).

   Before taking out the widget that shows, make its replacement current (the
   panel, the home, the section's empty page): a `QStackedWidget` that loses
   its current widget shows the next one, maybe another app, if only for a
   moment.

   It asks Basecamp through `api()` (`open`, `close`, `bringToFront`, `go`) and
   never calls the host. It says which QML view is in front, for the shortcuts
   (`viewInFront()`, `viewInFrontChanged`), and where notices float
   (`contentArea()`); `layoutHelp()` may put help for its layout under
   Settings → Appearance. Name it `<Name>Frame`: the boundary test checks every
   `*Frame.h/.cpp` of a shell for the core's parts, the host and the backend,
   and fails for a shell with none.
3. **Its QML** is a `qt_add_qml_module` named `Basecamp.<Name>`. Each view the
   frame makes gets `frame` (`api()->service()`) as a context property, and
   loads through `ShellDevQml::load`, so `DEV_QML_PATH` hot reload works.
   Call `follow(view)` for every view the frame shows, once its QML is loaded:
   its own in `ShellDevQml::load`'s callback, so again after a hot reload, and
   each app's as it is placed. It tells the design system the view's width and
   its place in the window; without it a view keeps the desktop layout and
   sizes on a window as narrow as a phone. `quickViewOf(widget)` is an app's
   QML view, for `viewInFront()`: an app run from its sources is in a
   container.
   Colours and sizes come from the design system's `Theme`, and a page paints
   with `LogosSurface { slot: "background" }`; `ShellPicture::current()->show`
   gives a view the theme's picture. The UI suites evaluate `backend.*` in a
   frame's QML contexts (Legacy hands them `backend()`): a shell they drive
   does the same.
4. **`CMakeLists.txt`** follows `shells/legacy/CMakeLists.txt`:
   `add_subdirectory` of `shell-common/`, the plugin library, the QML module
   (with `IMPORT_PATH` set to shell-common's build folder),
   `qt_import_qml_plugins`, and `shell_common` plus the module's plugin linked
   `WHOLE_ARCHIVE`.

## Trying it

`nix build .#test-shell` builds the test shell and runs its two tests:

- `tests/test-shell/test_shell_test.cpp` loads it as Basecamp loads a shell,
  on shell-preview's fixture host, and checks that a click on its bar shows
  Settings, that Settings shows its Repositories page when asked and that a
  theme picked through Settings' theme manager repaints it.
- `tests/test-shell/test_frame_test.cpp` drives its frame over Basecamp's
  real frame service on a fake host, as `tests/legacy_frame_test.cpp` drives
  Legacy's: apps opening, on their way, in front, stopped and closing, the
  sections, and what was open before the frame was built.

The same fixture host runs any shell by hand, given the plugin's absolute
path (Qt looks a relative one up in its library paths, not the current
folder). After that build, the test shell:

```
nix run .#shell-preview -- --shell "$PWD/result/plugins/test_shell.so"
```

(`test_shell.dylib` on macOS).

## Shipping it

Basecampium (`shells/basecampium/`) is the second shell shipped; each of
these names it beside Legacy, and a third shell needs each:

- **The build**: `nix/main-ui.nix` builds `shells/legacy` into
  `plugins/main_ui/` and `shells/basecampium` into `plugins/basecampium/`,
  which `nix/app.nix` copies into the bundle.
- **The list of shells**: `ShellChoice::shipped()` in
  `app/utils/ShellChoice.h` (its id, its name, its plugin under `plugins/`).
  Basecamp loads only a shell on that list, and `BASECAMP_SHELL=<id>` starts
  one. Settings' service has the list and the choice (`shells`,
  `chooseShell`), but no screen shows them yet.
- **Hot reload**: `mkUiDev` in `flake.nix` sets `DEV_QML_PATH` to
  `shell-common` and each shell's folder; add the shell's.
- **The symbol gate**: `nix/symbol-gate.nix` checks the images that share
  Basecamp's process, the shells' plugins among them, by their file names
  (`main_ui.*`, `basecampium.*`); a shell's plugin under another name needs
  adding.
- **Its tests**: as the test shell's, a folder in `tests/` with its own
  `CMakeLists.txt`, a derivation in `nix/` and a check in `flake.nix` that CI
  builds (`tests/basecampium/`, `nix/basecampium-test.nix`).

Every shell ships inside Basecamp and is built with it, so the plugin
interface's version, `IShellHost_abi`, is the only one a shell carries.

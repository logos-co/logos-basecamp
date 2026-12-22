# logos-basecamp

## Download

Prebuilt binaries for Linux (AppImage) and macOS (DMG):

- **Stable release** — [latest release](https://github.com/logos-co/logos-basecamp/releases/latest)
- **Latest RC / development build** — [all releases](https://github.com/logos-co/logos-basecamp/releases)

Release candidates are marked as pre-release, so `/releases/latest` skips them. If the stable release is significantly older than the RCs on the releases page, you probably want an RC.

To check a download, compare its SHA-256 with the one GitHub shows beside the file on the release page: `shasum -a 256 <file>` (macOS) or `sha256sum <file>` (Linux). CI's pre-releases also carry a `SHA256SUMS.txt`: with it in the same folder, `sha256sum -c SHA256SUMS.txt --ignore-missing` checks every file you downloaded.

## How to Build

### Using Nix (Recommended)

#### Local Build

The local build produces a standard Nix derivation whose dependencies live in `/nix/store`. It is the fastest way to iterate during development but is **not portable** — it only runs on the machine that built it.

```bash
nix run .
# or: nix build '.#app' && ./result/bin/LogosBasecamp
```

Local builds require **local** `.lgx` packages, generated with:

```bash
nix bundle --bundler github:logos-co/nix-bundle-lgx github:your-user/your-module#lib
```

#### Portable Builds

Portable builds are fully self-contained — no `/nix/store` references at runtime. They work with **portable** `.lgx` packages. That is, releases from [logos-modules](https://github.com/logos-co/logos-modules), downloads from the Package Manager UI, or generated with:
```bash
nix bundle --bundler github:logos-co/nix-bundle-lgx#portable github:your-user/your-module#lib
```

| Output | Platform | Format |
|---|---|---|
| `bin-bundle-dir` | Linux, macOS | Flat directory with `bin/` and `lib/` |
| `bin-appimage` | Linux | Single-file `.AppImage` executable |
| `bin-macos-app` | macOS | `.app` bundle (ad-hoc signed, unsigned for distribution) |
| `bin-bundle-dir-dev-portable` | Linux, macOS | `bin-bundle-dir`, as a developer's own build (below) |

These are the builds Logos publishes, built as it builds them: a package under a
name in Logos's catalogue installs only if Logos signed it, wherever it comes
from, even when you build one yourself. `bin-bundle-dir-dev-portable` is the
one that doesn't, for trying your own build of such a package; it keeps its data
in `…/Logos/LogosBasecampDevPortable` (see "Hot reloading Basecamp's own QML").

##### Self-contained directory bundle (all platforms)
```bash
nix run .#bin-bundle-dir
# or: nix build '.#bin-bundle-dir' && ./result/bin/LogosBasecamp
```

##### Linux AppImage (Linux only)
```bash
nix build '.#bin-appimage'
./result/logos-basecamp.AppImage
```

##### MacOS App bundle (macOS only)

```bash
nix build '.#bin-macos-app'
open result/LogosBasecamp.app
```


#### Mock Backend (no Logos runtime)

Runs Basecamp against a JSON fixture instead of a live module runtime: no `liblogos_core`, no `logos_host`, no module subprocesses. Useful for working on the UI while the core is unavailable, and as a starting point on platforms the runtime has not been ported to.

```bash
nix build '.#app-mock' && ./result/bin/LogosBasecamp
```

The sidebar reads `Dev build (Mocked)` in the warning colour, so a fixture build is never mistaken for a working one. Module lists, packages, the catalog and stats all come from `mock/fixtures/mock-backend.json`.

| Output | What it is |
|---|---|
| `app-mock` | Local mock build |
| `bin-bundle-dir-mock` | Portable mock bundle |
| `mock-tests` | Fixture and placeholder-resolution tests |

UI plugins still load and run their **real** backends — only the module calls those backends make are answered from the fixture. `ui-host` is still spawned and plugins are still `dlopen`ed; the mock replaces the core, not the plugin machinery. Install, uninstall and upgrade complete no round trip, and module events never fire.

Two things to know before changing anything: every image that talks to a module carries its own copy of the mode flag, so all of them must be built from a logos-protocol that reads `LOGOS_MOCK_FIXTURE`; and `ui-host`'s output is hidden unless you run with `QT_LOGGING_RULES='logos.viewhost.debug=true'`. Both are covered in [`mock/README.md`](mock/README.md), along with the fixture invariants.

#### UI-only Preview (no Logos code at all)

If you only want the shell UI — to work on layout, or as a first bring-up on a new platform — [`shell-preview/`](shell-preview/README.md) loads the real `main_ui.so` through `IShellHost` with fixture data and links no Logos library whatsoever.

```bash
nix run .#shell-preview
```

Unlike the mock build it ships no `liblogos_protocol`, spawns no `ui-host` and loads no plugins — its nix closure contains no Logos library at all, so a core rework cannot reach it. For mobile, see [`MOBILE-HANDOFF.md`](MOBILE-HANDOFF.md).

#### Hot reloading Basecamp's own QML (`DEV_QML_PATH`)

From the repo root:

```bash
nix run .#ui-dev-portable           # the dev portable build: the catalogue's apps install
nix run .#ui-dev                    # the dev build
# arguments pass through: nix run .#ui-dev-portable -- --user-dir /tmp/bc
```

Both run Basecamp with `DEV_QML_PATH=$PWD/shell-common:$PWD/shells/legacy`
(folders, separated as in `PATH`; a file comes from the first that has it) and
refuse to start outside a checkout. Pick by what you need from the package manager: the published
catalogue ships only portable variants (`darwin-arm64`, `linux-amd64`, …), so a
dev build lists it but can install nothing from it.

| | Build | Installs | Data dir |
|---|---|---|---|
| `ui-dev-portable` | `.#bin-bundle-dir-dev-portable` | portable variants (the catalogue, `#install-portable`) | its own (`…/Logos/LogosBasecampDevPortable`) |
| `ui-dev` | `.#app` | `-dev` variants (`#install`) | `…/Logos/LogosBasecampDev` |

Both are builds you make yourself, so they install a package under a name in
Logos's catalogue whoever signed it: your own build of one of its apps, say.
Every build Logos publishes installs those only if Logos signed them, and so
does `.#bin-bundle-dir-inspector`, the published build with the inspector that
the doc-tests drive. Settings → Dashboard says which kind of build is running.
The dev portable build keeps its own data, so what it installs never runs in the
published app. `LOGOS_RESERVE_CATALOG_NAMES=1` holds either build to those
names as a published one is held; nothing turns that off. Set it if you point a
build at your real Basecamp data (`--user-dir` with its folder,
`…/Logos/LogosBasecamp`): the published app runs what is installed there
without judging it again.

Setting `DEV_QML_PATH` by hand works on any build,
`.#bin-bundle-dir` included. It is never on by default: the shell's QML runs
outside the sandbox, so a default would run whatever folders the app was started
from.

Every shell QML file under `shell-common/Basecamp/` and
`shells/legacy/Basecamp/` then loads from your checkout, and saving one reloads the shell in place: no rebuild, no restart. Loaded apps and
backends keep running; the shell's QML state (scroll positions, open dialogs)
resets. A save that does not compile is logged and the next good one recovers.

Still needs a restart: the singleton `BasecampIcons`. Still needs a build: a
new QML file (add it to `shell-common/CMakeLists.txt` or
`shells/legacy/CMakeLists.txt`), C++ changes, and the design system
(`Logos.Theme`, `Logos.Controls`), which is compiled in.
`LOGOS_QML_HOT_RELOAD=0` loads from the checkout without watching. For an
app's QML rather than the shell's, see `--qml-source` below.

#### Standalone Mode (`--module`) — developing an app

`--module` turns Basecamp into a host for exactly the apps you pass, one tab
each, for developing and testing them in the real runtime (sandbox, ui-host,
intents):

```bash
nix run .#app-standalone -- \
  --module ../my-app/result-install \
  --modules-dir ../my-dependency/result-install \
  --qml-source my_app=../my-app/src/qml
```

- `--module <root>` (repeatable) — an install root: a dir with `modules/`
  and/or `plugins/`, as `nix build .#install` produces, or an lgpm install with
  `--modules-dir <root>/modules --ui-plugins-dir <root>/plugins`. Each UI app in
  it opens as a tab and is listed in the sidebar. A single module dir is
  refused: it could only be scanned through its parent, which would expose
  every module next to it — and let one satisfy a dependency your app does not
  ship.
- `--modules-dir <dir>` (repeatable) — dependencies and other apps (e.g. intent
  providers) that are available but not opened. A provider opens on demand,
  as in normal Basecamp.
- `--qml-source <app>=<dir>` — load the app's view from its source tree (the
  dir holding the view entry file) and rebuild it on every save of a `.qml`,
  `.js` or `.mjs` under it. The backend keeps running; QML state resets. A
  view that does not compile is logged and comes back on the next good save,
  including at launch. `LOGOS_QML_HOT_RELOAD=0` loads from the source tree
  without watching.
- `--width` / `--height` — initial window size.

Only `package_manager` is loaded — no downloader, Package Manager, App Manager
or catalogue — and the sidebar shows the standalone apps plus Settings. The
exception is `package_manager_ui` itself: passed with `--module`, it gets the
Package Manager section back and is hosted there, where it lives in Basecamp —
the build you passed, not a bundled one.
Modules installed in the user directory are ignored, so they cannot shadow the
ones you pass, and a `--module`/`--modules-dir` module takes precedence over a
copy bundled with Basecamp. Data goes to `./.logos-basecamp-dev` unless
`--user-dir` is given, and `--new-instance` is implied. QML `Settings` are
stored as `LogosBasecampStandalone`, apart from the real Basecamp's.

`LogosBasecamp --module` installs nothing itself: every dependency in the
app's `metadata.json` must come in through `--modules-dir`. The `dev` command
(below) does that for you, and is what a module's `nix run .` / `.#ui-dev`
launch. Launched by hand, pass each one yourself, e.g. its
`nix build .#install`.

A missing dependency still blocks the app. One outside its declared version
range does not: it is logged (`… requires >=0.3.0, found 0.0.999 — loading
anyway`) and loaded, since a dependency built from source reports a placeholder
version. The real Basecamp still refuses it.

`--module` builds a host profile (`app/utils/HostProfile.h`) — module roots,
apps to open, and which capabilities this host offers. The rest of Basecamp
reads those capabilities and never checks for "standalone".

`--module` works on any build; the build only decides what is bundled. An
app must match the build: a dev build loads its `#install` output (`-dev`
variants), a portable one its `#install-portable` output.

| Build | Kind | Bundles |
|---|---|---|
| `.#app` | dev | everything Basecamp ships |
| `.#bin-bundle-dir` | portable | everything Basecamp ships |
| `.#app-standalone` | dev | only what `--module` loads (package_manager, capability_module, modules_state) |
| `.#app-standalone-portable` | portable, QML inspector on | the same three |

The two standalone builds exist for a faster cold build: they skip the Package
Manager UI and storage. On a binary-cache hit there is no difference, and what
`--module` shows is the same on all four.

##### `dev`: dependencies resolved for you (`nix/dev.nix`)

```bash
nix run .#dev -- --module <install root> [--dep-package <name>=<dir>] [--dep <name>=<flake ref>] [--app <name>=<flake ref>] [LogosBasecamp flags]
```

- `--dep-package <name>=<dir>` (repeatable) — a dependency ready-built as an
  `.lgx` package, installed as it is. A module's launcher passes every
  dependency this way, built by the module's own flake, so its `follows` and
  `--override-input` (nested ones included) hold — a rebuild here from the
  dependency's own lock would drop them.
- `--dep <name>=<flake ref>` (repeatable) — a dependency's source. An `--app`
  is built against it. Without a `--dep-package` of the same name it is also
  built from it, and its own dependencies resolved through its flake inputs —
  for running `dev` by hand.
- `--app <name>=<flake ref>` (repeatable) — another app to open next to it,
  e.g. `blockchain_ui=path:../logos-blockchain-ui`, or a `github:` ref (no
  revision = latest master). It is built against the `--dep` revisions it
  shares, and its other dependencies are added. A bare `--app <name>` (latest
  release from the catalogue) is not supported yet.
- `--test <file.mjs>` (repeatable) — run a logos-qt-mcp test file instead of
  opening a window: headless, a fresh user dir per file, as `mkPluginTest`
  does, exiting non-zero on a failure (`LOGOS_TEST_TIMEOUT` seconds per file,
  default 120). A module's `nix run .#ui-tests` passes its `tests/*.mjs`.

One copy of each module: the first reached wins — the app's own dependencies,
then each `--app`'s. Basecamp loads the newest of two copies, so a second one
would silently replace the version under test. Dependencies are installed by
`nix/devDeps.nix`: `--dep-package`s with lgpm, the rest from each one's
`packages.<system>.install`.

`nix run .#dev-portable` is the same command around the portable build — what
users run — with the portable lgpm. A portable Basecamp loads only portable
variants, so it expects an `#install-portable` for `--module` and portable
`.lgx` packages, and builds `--dep` / `--app` as `#install-portable`.

##### From a module's repo

logos-module-builder's `nix run .` and `.#ui-dev` launch `dev` with the module,
every dependency as the package its flake builds (`--dep-package`), each
direct one's source (`--dep`, for `--app`), and for ui-dev the QML source dir. Basecamp is not an input of the
module: the launcher runs `nix run github:logos-co/logos-basecamp#dev`, or the
flake named by `LOGOS_BASECAMP`; `LOGOS_BASECAMP_DEV` names a prebuilt one.

```bash
nix run .                                              # published Basecamp
LOGOS_BASECAMP=path:../logos-basecamp nix run .        # a local checkout
nix build .#ui-dev && ./result/bin/run-logos-standalone-ui   # + QML hot reload
nix build .#ui-dev-portable && ./result/bin/run-logos-standalone-ui-portable   # the portable build (dev-portable)
nix run . -- --app blockchain_ui=path:../logos-blockchain-ui   # + another app
nix run .#ui-tests                                     # tests/*.mjs, headless
```

`lib.<system>.mkPluginTest` (`nix/mkPluginTest.nix`) runs a module's
`tests/*.mjs` against it headless, each file with a fresh user dir, with
dependencies from `deps` (as for `dev`) or `modulesDir` — as a hermetic check,
for a flake that has Basecamp as an input. Modules use `nix run .#ui-tests`
instead. Basecamp's own checks use it: `standalone-test` (a QML-only app
calling a core dependency through the bridge), `standalone-backend-test` (the
module builder's `ui-qml-backend` template, backend in ui-host),
`standalone-module-backend-test` (the same `.rep` backend as a core module:
module context, no core access for the view, closed to other apps before it
starts, another app refused, left out of the Module Inspector, an app cannot
take over or unload an installed module, the stopped panel and Reopen after a
crash, unloaded on close) and `standalone-rejects-module-dir`.

##### Moving from `logos-standalone-app`

| `logos-standalone` | Basecamp |
|---|---|
| `<plugin-path>`, `-p/--plugin` (a plugin dir, `result/lib`, or a `.so`/`.dylib`) | `--module <install root>` — build it with `nix build .#install`. Raw library paths are dropped: Basecamp loads modules by manifest, which is what resolves dependencies and variants. |
| `-m/--modules-dir` (replaces `../modules`) | `--modules-dir` (adds to Basecamp's bundled modules) |
| `-l/--load <module>` | Dropped. List the module in `metadata.json` `dependencies`; Basecamp loads dependencies before the app. |
| `-t/--title` | Dropped. The window is Basecamp's; each app's tab shows its `display_name`. |
| `--width` / `--height` | Same. |
| `-u/--user-dir` | Same; defaults to `./.logos-basecamp-dev` instead of the platform data dir. |
| `DEV_QML_PATH` (hot reload) | `--qml-source <app>=<dir>`; `LOGOS_QML_HOT_RELOAD=0` still turns watching off. |
| QML `Settings` under `LogosStandalone` | Under `LogosBasecampStandalone`. |

#### Basecamp's own apps (Package Manager)

Package Manager comes with Basecamp and updates only with it. Nothing installs
under its names (`package_manager_ui`, `package_manager_ui_backend`), signed by
Logos or not, and only the copy inside Basecamp runs. A copy in the base
directory's `plugins/` or `modules/` that Basecamp would pick instead of its own
is moved to its `set-aside/`, and Basecamp says so; whatever was running under
that name is stopped first. One that cannot be moved is never started. An older
copy, which is never picked, stays where it is.

In standalone mode (`--module`, `--modules-dir`) the folders you pass count as
Basecamp's own: your Package Manager build runs there, and nothing is moved. To
work on Package Manager itself, use that, or build Basecamp with your checkout:

```bash
nix run .#app --override-input logos-package-manager-ui path:../logos-package-manager-ui
```

#### Parallel Instances (`--user-dir`, `--new-instance`)

**One Basecamp per data directory.** Start a second one against a directory
that is already in use and it will not open a window: it hands over any
`basecamp://` URL it was launched with, asks the running window to come
forward, and exits 0. From a terminal that looks like nothing happened, so it
says so on stderr:

```
Basecamp is already running for /Users/you/Library/Application Support/Logos/LogosBasecampDev; asked it to come forward.
Use --new-instance to start a second one anyway, or --user-dir <path> for an isolated instance.
```

If you see that and no window appears, the first instance is probably on
another desktop or minimised — or it is wedged, in which case check for a
leftover process (`ps aux | grep LogosBasecamp`).

This guard exists for deep links. On Linux and Windows the OS answers a
`basecamp://` click by launching the registered handler as a **new process**
with the URL in argv, whether or not Basecamp is running; without the guard
every click would start another runtime against the same `plugins/` and
`module_data/`. macOS delivers to the live process instead and does not need
it, but it runs there too so a terminal launch behaves the same everywhere.

There are two ways to get a second instance.

**`--user-dir <path>` (or `-u`) — isolated.** Sets the base directory, giving
the instance its own `plugins/`, `modules/`, `module_data/` and `logs/`. The
guard's socket name is derived from the resolved path, so a different directory
is a different guard. The path is used verbatim; equivalent to setting the
`LOGOS_USER_DIR` env var.

```bash
# Two instances with isolated state
./result/bin/LogosBasecamp --user-dir /tmp/basecamp-a &
./result/bin/LogosBasecamp --user-dir /tmp/basecamp-b &
```

A fresh directory starts with no apps installed. For a second instance that
looks like your real one, copy the session directory first and point
`--user-dir` at the copy.

**`--new-instance` — shares the directory, and gives up the guarantee.** Skips
the guard entirely and runs against the directory already in use. Two runtimes
then load the same plugins and can both install packages into the same
`module_data/` — exactly what the guard prevents — so this is a development
escape hatch, not a normal way to run.

```bash
./result/bin/LogosBasecamp --new-instance
```

The first instance keeps the socket, so a `--new-instance` process is
**link-deaf** on Linux and Windows: clicked `basecamp://` links keep going to
whichever instance started first.

#### Starting in Dark (`--dark-theme`)

If a theme makes Basecamp hard to read, or keeps it from starting, start it in
Dark:

```bash
./result/bin/LogosBasecamp --dark-theme   # or LOGOS_DARK_THEME=1
```

The saved theme stays as it is: Settings → Appearance says it was set aside
and offers it again. Basecamp does the same by itself after a start with a
theme that didn't get 15 seconds in (a crash, or it was killed): until then it
leaves `theme-starting` in its user directory. An instance that may share
its user directory with another (`--new-instance`, or a `--module` host)
neither reads nor leaves that file, as it would read the other one's: only
`--dark-theme` starts it in Dark.

#### Choosing the shell (`BASECAMP_SHELL`)

The shell is the frame around the apps: today's sidebar and docks are the
Legacy shell, the only one Basecamp ships for now. At start Basecamp loads
`BASECAMP_SHELL` if it is set, else the shell chosen in Settings (saved in
`shell.ini` in its user directory), else the default, Legacy. Only a shell
that ships inside this Basecamp loads, from its own `plugins/` folder: any
other name starts Legacy, and nothing in the user directory can name a
library.

Basecamp goes back to Legacy by itself when a shell fails to load, and after
a start with a shell other than Legacy that didn't get 15 seconds in (until
then it leaves `shell-starting` in its user directory): at once for a shell
someone chose, at the second such start in a row for the default. Legacy is
then the choice until another is made. Like `theme-starting`, an instance
that may share its user directory (`--new-instance`, a `--module` host)
neither reads nor leaves that file. To start Legacy by hand:

```bash
BASECAMP_SHELL=legacy ./result/bin/LogosBasecamp
```

#### Session logging (`config.yaml`)

Everything Basecamp and its module hosts write to stdout/stderr goes to a
rotating file under `logs/` in the session directory. Nothing needs configuring
for that to happen; a `config.yaml` in the root of the session directory changes
how it behaves:

```
~/Library/Application Support/Logos/LogosBasecamp/     # macOS ("…Dev" for a dev build)
~/.local/share/Logos/LogosBasecamp/                    # Linux
├── config.yaml
├── logs/
├── modules/
├── module_data/
└── plugins/
```

```yaml
logging:
  enabled: true          # false -> no log file at all
  file: basecamp.log     # the log's name, inside dir
  dir: logs              # relative -> inside the session; also ~/x or /var/log/x
  max_size_mb: 10        # rotate past this; 0 = never rotate
  max_files: 5           # keep this many in total, oldest dropped
  console: true          # also mirror to the terminal that launched the app
```

`--user-dir` moves the session, and the document with it, so parallel instances
configure their logging independently.

Each launch writes a **new, timestamped file**, and the name in `file` survives
as a symlink to whichever one is current — so `tail -F logs/basecamp.log` follows
across restarts without anyone working out a stamp:

```
logs/
├── basecamp.log -> basecamp_20260909_180411.log   # always the current session
├── basecamp_20260909_180404.log
└── basecamp_20260909_180411.log
```

`max_files` bounds the **directory**, not just one launch's rotations: the oldest
files are pruned at each start, so an app started a hundred times does not leave
a hundred logs behind. Earlier builds kept every file forever, so the first
launch after upgrading prunes whatever those left behind — raise `max_files`
first if you want to keep them.

Capture is pipe-based rather than a file redirect, which is what lets a module
host's output land in the log: those are separate processes holding inherited
descriptors, and renaming a file out from under a child that still has it open
just keeps filling the old inode.

A document that cannot be read is reported and then **ignored entirely** —
logging falls back to the defaults rather than to some half-applied mixture of
the two. The reason is written into the log file itself as well as to the
terminal, so `logging.max_size_mb: expected a whole number, but got a string.`
is there to find either way. Unknown keys are named too, since a `max_size` that
was silently dropped looks exactly like one that was honoured.

This is the same mechanism, spelling and file layout as `logosctl`'s daemon
logging; see that tool's `docs/logosctl.md` for the daemon-side view.

#### Inter-module access enforcement (`--access-policy`)

**Default: off.** Without this flag, any loaded module may call any other —
unchanged behaviour — with one exception: Basecamp always restricts
`package_manager` and `package_downloader`, which hold the trusted keys and
install packages, to itself and the Package Manager's backend
(`package_manager_ui_backend`), before they load. An app that calls them
directly is refused (`access policy denies '<app>' -> 'package_manager'`). If
capability_module won't take that rule, neither module is started. An enforce
policy (below) gets the same rule for each of them it doesn't name itself.

`--access-policy enforce` turns on **deny-by-default**: a module may only call
the modules it declares as dependencies in its `metadata.json`, and any other
call is refused before it can proceed.

```bash
./result/bin/LogosBasecamp --access-policy enforce
```

The startup log states which side it landed on, so a policy that failed to arm
is visible rather than silently permissive:

```
Installing inter-module access policy: {"version":1,"mode":"enforce","restrictions":{}}
Inter-module access enforcement is ON (mode=enforce): deny-by-default — ...
```

and a refusal names **both** modules, so a denial never presents as a
mysteriously empty result:

```
[capability_module] access policy denies 'caller_module' -> 'target_module'
```

> **Known limitation — read before enabling.** UI plugins (`ui_qml`) load
> out-of-process and are **not** tracked as dependents in the core module
> registry, so the derived allow-list never contains them and their calls to
> their own backend module get denied (e.g. `accounts_ui -> accounts_module`).
> That is why this is off by default. Until the derivation accounts for
> `ui_qml` callers, name them explicitly with a policy document.
> The same applies to an app whose backend runs as a core module
> (`"backend": "module"`): the derived rule for `<app>_backend` drops the
> app's view. Basecamp restores the view-only rule when the view connects,
> but a module declaring `<app>_backend` as a dependency is let in after that.

`--access-policy` also accepts a path to a JSON policy file, or inline JSON,
where a `restrictions` entry **replaces** the derived allow-list for that
target:

```bash
./result/bin/LogosBasecamp --access-policy ./policy.json

./result/bin/LogosBasecamp --access-policy \
  '{"version":1,"mode":"enforce","restrictions":{"accounts_module":{"allowedCallers":["accounts_ui"]}}}'
```

`mode` is the switch — only `"enforce"` activates gating, and `enforce` is
shorthand for exactly `{"version":1,"mode":"enforce","restrictions":{}}`. An
unreadable file or malformed JSON aborts startup rather than booting wide open.
Equivalent to setting the `LOGOS_ACCESS_POLICY` env var (the flag wins), which
is the way in for a launch with no argv — a double-clicked bundle or a desktop
entry. The same flag and spellings work on the `logoscore` CLI.

#### Development Shell

```bash
nix develop
```

**Note:** In zsh, quote the target (e.g., `'.#app'`) to prevent glob expansion.

If you don't have flakes enabled globally:

```bash
nix build --extra-experimental-features 'nix-command flakes'
```

#### Nix Organization

The nix build system is organized into modular files in the `/nix` directory:
- `nix/default.nix` - Common configuration shared by every derivation
- `nix/app.nix` - The application build
- `nix/main-ui.nix` - The `main_ui` UI shell plugin

## App-to-app intents

Apps ask for a *capability*, not for each other. A chat app can offer "send funds" the day a wallet is installed — no release, no dependency, no agreement between the two teams beyond the name `wallet.send`:

```js
logos.request("wallet.send", { to: "0xabc", amount: 12.5 }, function (res) {
    if (res.ok) console.log("sent", res.data.txHash)
    else        console.log("did not happen:", res.error)
})
```

Basecamp resolves the capability to an app that declared it, asks you which one, brings it forward, and routes the answer back to the caller alone. The calling app never names a provider and never learns what you have installed.

Declare capabilities in your app's `metadata.json` — `provides` for what it can service, `uses` for what it may request.

**Nothing is signed yet**, so a provider's name and label are claims rather than identity. Read `docs/app-to-app-intents.md` before depending on this.

## Modules

### Blockchain

The *Blockchain App* lets you run your own blockchain node.

The app currently supports:
1. Joining the Logos Testnet
2. Participating in consensus (chain-following and proposing blocks)
3. Making and receiving transfers

You can run the Blockchain App through the Logos Basecamp, or standalone by building and running the app from source, instructions [here](https://github.com/logos-blockchain/logos-blockchain-ui?tab=readme-ov-file#how-to-build).

### LEZ Wallet

The *Logos Execution Zone Wallet App* lets you interact with the Logos Execution Zone (LEZ). It is currently limited to basic account operations. This showcases both private and public execution through RISCV emulation and ZK Proofs.

The wallet currently supports:
1. Initializing private/public accounts
2. Inspecting private/public account balances
3. Public to Public transfers
4. Private to Private transfers

You can run the LEZ Wallet through Logos Basecamp, or standalone by building and running from source, see instructions [here](https://github.com/logos-blockchain/logos-execution-zone-wallet-ui?tab=readme-ov-file#how-to-build).

### Storage

The Logos Storage App allows you to publish, download, and share files with other Logos users. You can run it both in standalone mode, or as part of the main Logos Basecamp.

Sharing files requires direct connection across nodes, so you will need to set up your router to allow NAT traversal either via UPnP, or manual port forwarding. The app will help you figure out if your NAT traversal is working with a reachability check.

Check [the app's README file](https://github.com/logos-co/logos-storage-ui) for more information on how to build, run, and troubleshoot it.

### Chat

The Logos Chat App lets you send and receive private 1:1 messages, where messages are transferred over Logos Delivery, the decentralised transport layer. You can run it both in standalone mode, or as part of the main Logos Basecamp.

In the current testnet demo, the app supports:
- Creating and sharing your intro bundle (a contact identifier others can use to reach you)
- Starting private conversations by pasting a counterparty's intro bundle
- Sending and receiving messages in real time

To start a conversation, share your bundle with another user (via the "Share Bundle" button), and paste theirs into the new conversation dialog.

Check [the app's README](https://github.com/logos-co/logos-chatsdk-ui) for instructions on how to build and run it in standalone mode.

### Mix Demo Chat

You can use the Mix Demo Chat app to send anonymous chat messages over the mixnet.
This demonstrates two core primitives working end-to-end:
- Decentralised discovery with capability filtering
- Anonymous message routing over the mixnet

Your chat client will first discover the necessary addresses and keys for a pool of mix nodes (using the [capability discovery API](https://lip.logos.co/ift-ts/raw/extended-kad-disco.html#api-specification)) and then proceed to route every published message through this libp2p [mix overlay network](https://lip.logos.co/ift-ts/raw/mix.html).

You can run Mix Demo Chat inside the Logos Basecamp.
On loading, the UI will show the following:
- Status is shown as *Ready*
- LP Peer count increasing over time before stabilising
- Mix peer count increasing over time before stabilising
- Warning message `Waiting for network peers...` disappears once 3 mix nodes are discovered

Once the warning message disappears, you can send messages, which will be receivable by others running the app.
Sent messages appear in the `Messages` section of the UI once they have been successfully delivered over the mix layer.

Mix Demo Chat can also be run as a standalone app.
To do so, or for more information, refer to the module repo and instructions [here](https://github.com/logos-co/logos-chat-legacy-ui/tree/logos-testnet-mix-demo).

## Testing

### Smoke Test

Validates the app starts without QML errors or crashes:

```bash
nix build .#smoke-test -L
cat result/smoke-test.log
```

### Mock Fixture Tests

Covers the fixture's invariants and the startup placeholder resolution. Not part of `nix flake check` — run it explicitly in CI:

```bash
nix build .#mock-tests -L
```

### UI Integration Tests

End-to-end tests that open apps, click buttons, and verify visible text using the [QML Inspector](https://github.com/logos-co/logos-qt-mcp).

**Run via Nix** (fully hermetic, suitable for CI — no Node.js or npm required):

```bash
nix build .#integration-test -L
cat result/integration-test.log
```

**Run with Node.js** (requires Node.js and a built app):

```bash
# Build the app and test framework (one-time):
nix build
nix build .#logos-qt-mcp -o result-mcp

# Run headless (launches the app, runs tests, kills the app):
node tests/ui-tests.mjs --ci ./result/bin/LogosBasecamp

# Or run against an already-running app:
node tests/ui-tests.mjs

# Run a subset:
node tests/ui-tests.mjs modules
```

Tests are defined in [`tests/ui-tests.mjs`](./tests/ui-tests.mjs) using the test framework from [logos-qt-mcp](https://github.com/logos-co/logos-qt-mcp). See the [logos-qt-mcp README](https://github.com/logos-co/logos-qt-mcp#readme) for the full test API.

### AI Agent Interaction (MCP)

An MCP server allows AI assistants (Claude, etc.) to interact with a running instance of the app — inspecting the UI, clicking elements, reading properties, and taking screenshots.

Build the logos-qt-mcp package (one-time, includes the MCP server, test framework, and Qt plugin):

```bash
nix build .#logos-qt-mcp -o result-mcp
```

The `.mcp.json` in this repo is pre-configured to use the MCP server from `result-mcp/mcp-server/`. Start the app (inspector is enabled by default in debug/dev builds), and the agent can use tools like `qml_find_and_click`, `qml_screenshot`, `qml_list_interactive`, etc. See the [logos-qt-mcp README](https://github.com/logos-co/logos-qt-mcp#readme) for the full list of available tools.

## Cutting a release

- **The Logos signing key.** Basecamp trusts Logos's packages by the keys in `logosKeys()` (basecamp-installer-common's `src/Trust.cpp`; its README, "Logos's keys", has the same steps for the apps). Before every release, check that the first one is the key Logos signs with now: the "Official Logos signing key" in [logos-modules-release's README](https://github.com/logos-co/logos-modules-release#official-logos-signing-key). `lgx verify` on a freshly signed official package prints the same DID.
  - **A new key:** put it first, and keep the old one while what it signed should still install without asking. The release must be out before Logos signs anything with the new key: logos-modules-release re-signs every current package in the same change as a rotation, and a Basecamp that doesn't know the key shows all of them as impostors. Agree the date with whoever runs that rotation.
  - **A leaked key:** move it to `revoked`, and put its replacement first in the same change. Basecamp then installs nothing it signed.
  - Never just delete a key from the list, and never leave it without a current key (the unit tests check). Users do nothing either way: a keyring holding any Logos key, old or revoked, stands for Logos and the keys it signs with now.

## Requirements

### Build Tools
- CMake (3.16 or later)
- Ninja build system
- pkg-config

### Dependencies
- Qt6 (qtbase)
- Qt6 Widgets (included in qtbase)
- Qt6 Remote Objects (qtremoteobjects)
- logos-liblogos
- logos-cpp-sdk (for header generation)
- logos-capability-module
- logos-package-manager
- zstd
- krb5
- abseil-cpp

## Disclaimer
This repository forms part of an experimental development environment and is not intended for production use.

See the Logos Core repository for additional information about the experimental development environment: https://github.com/logos-co/logos-liblogos

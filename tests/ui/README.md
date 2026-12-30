# UI tests

Live tests against a running Basecamp, driven through the QML inspector. One file per screen, one `register(test)` per file. [`tests/ui-tests.mjs`](../ui-tests.mjs) is the entry point; import order there is not a contract, and test names are the stable identifiers.

Helpers used by two or more screens live in [`support.mjs`](./support.mjs). A helper that only one screen uses stays in that screen's file.

## Independence

A case does not read what another case left behind, and it can be moved to another file. Two mechanisms, depending on whether the effect can be undone:

**Shared session.** `prepare(app)` runs before every test body (inside `makeTest`, so a file cannot forget it). It closes a dialog a previous case left open, steps Apps Inspector and Module Inspector back to their tables, closes every dock, returns to the workspace section, clears the welcome search (text and filter chip) and the Settings search field, revokes what the intent chooser remembered for the fixtures' `test.*` intents, and unloads `depsvc` if a previous test left it loaded. The test then opens whatever it needs itself.

**Own process.** Some effects cannot be rewound: the catalog stays fetched once a view has asked for it, Recently Closed stays populated once a dock has closed, and removing the default repository cannot be undone in CI without a network fetch. Putting it back fetches it, and a failed fetch leaves it gone. Those cases run in [`boot.mjs`](./boot.mjs), [`repositories-remove.mjs`](./repositories-remove.mjs) and [`repositories-restore.mjs`](./repositories-restore.mjs). Offscreen does not start the re-add process: there is no network, so that case would only skip. When a binary is configured (`--ci`, `--app`, or `local.mjs`), the runner starts a separate Basecamp on its own inspector port. `--ci` copies `LOGOS_USER_DIR`. A local launch copies `userDir` when one was set, and otherwise starts from an empty directory, not from an inherited `LOGOS_USER_DIR`. They are not registered on the shared session. With no binary, there is nothing to spawn, so they are skipped: removing the default repository cannot be undone on the app that is already up, and the boot cases only describe a process that just started.

A group that needs something in the profile before Basecamp starts exports `seed(userDir)`, which writes it there.

A test that writes session state and does not put it back does not belong on the shared session. Add it to an isolated group instead of extending `prepare` into a second cold start.

## Running

```bash
# Headless, the way Nix calls it. Does not read local.mjs.
node tests/ui-tests.mjs --ci ./result/bin/LogosBasecamp

# Local launch parameters live in a gitignored copy of the template.
cp tests/ui/local.default.mjs tests/ui/local.mjs
node tests/ui-tests.mjs

# The same flags override the file. A name substring filters both groups.
node tests/ui-tests.mjs --app ./result/logos-basecamp.AppImage --platform native modules

# Against an app that is already running (no app in the file and no --app).
node tests/ui-tests.mjs

# Hermetic CI. Timeout stays 120s unless a run shows the two extra starts do not fit.
nix build .#integration-test -L
```

Build the app and the inspector first (`nix build`, then `nix build .#logos-qt-mcp -o result-mcp`). `LOGOS_QT_MCP` overrides the framework path. The test API comes from [logos-qt-mcp](https://github.com/logos-co/logos-qt-mcp); its [README](https://github.com/logos-co/logos-qt-mcp#readme) documents the framework. `node tests/ui/launch-config.test.mjs` checks path resolution and flag precedence without starting the app.

## Launch config

[`local.default.mjs`](./local.default.mjs) is the template. Copy it to `tests/ui/local.mjs` (gitignored) and set `app`. The runner reads that file whenever the command is not `--ci`. `--config <file>` reads another file instead. A missing file is the same as an empty one: with no binary anywhere, the suite attaches to an app that is already up and leaves `QML_INSPECTOR_PORT` alone.

`app` is a LogosBasecamp binary, a Linux `.AppImage`, or a macOS `.app`. An AppImage is the executable. A `.app` starts `Contents/MacOS/LogosBasecamp`. Paths are resolved from the working directory, so run from the repo root.

| Field | Meaning |
| --- | --- |
| `platform` | `offscreen` draws nowhere. `xcb` needs a display. `native` uses the machine's real window, so the clicks are visible. On Linux, `xcb` and a native X11 session need `xwininfo` and `xprop` (`x11-utils`); the window tests use them to see that a minimize actually landed. Offscreen and Wayland do not. |
| `xvfb` | Starts one `xvfb-run -a` display, points this process and the app at it, and uses `xcb`. The window probes then see the app's screen. Refused together with `offscreen`. |
| `port` | Inspector port of the shared session. The default is 3768. Isolated groups add a fixed offset. |
| `userDir` | Passed as `--user-dir`. `null` starts a fresh directory, so a local launch does not write the app's own profile. |
| `appArgs` | Extra arguments, after `-platform`, `--user-dir`, and `--new-instance`. |
| `env` | Extra environment for the app. Port and platform are applied after it, so they win. |
| `verbose` | Prints the app's stdout and stderr. |

CLI flags override the file: `--app`, `--platform`, `--port`, `--user-dir`, `--xvfb`, `--verbose`. Anything after `--` is appended to `appArgs`. One positional word is a substring of the test name and applies to both the isolated cases and the shared session.

`--ci <app> [filter]` does not read `local.mjs`, so a developer's copy cannot change CI. It launches offscreen unless `--platform` or `--xvfb` says otherwise. With a binary configured, by `--ci`, `--app`, or `app` in the file, the irreversible cases each get their own process and a copy of the user dir. The shared session uses `--user-dir` or `userDir` when one of those is set. Otherwise a `--ci` run keeps the seeded `LOGOS_USER_DIR`, and any other launch gets a new directory.

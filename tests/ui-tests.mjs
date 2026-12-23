#!/usr/bin/env node
// ---------------------------------------------------------------------------
// logos-basecamp UI integration tests
//
// Usage:
//   node tests/ui-tests.mjs                         # app already running, or tests/ui/local.mjs
//   node tests/ui-tests.mjs modules                 # name substring
//   node tests/ui-tests.mjs --ci <app>              # Nix: launch offscreen, test, kill
//   node tests/ui-tests.mjs --app <app> --platform native
//   node tests/ui-tests.mjs -- --extra-app-arg
//
// <app> is a LogosBasecamp binary, a Linux .AppImage, or a macOS .app bundle.
// --ci does not read tests/ui/local.mjs. Without --ci, that file (see
// local.default.mjs) supplies the binary and launch parameters, and CLI flags
// override it. With no binary, the suite attaches to an app that is already up.
//
// Cases live in tests/ui/, one register() per screen. Under a launch, boot
// observations, the remove-default case and the remove-then-re-add case each
// get their own process (tests/ui/run-isolated.mjs); every other case shares
// one app, and prepare() runs inside makeTest before each of them. The
// re-add process is not started offscreen: that case only skips there.
//
// Set LOGOS_QT_MCP to override the framework path (nix builds set this).
// Default: ./result-mcp (built via: nix build .#logos-qt-mcp -o result-mcp)
// ---------------------------------------------------------------------------

import { spawn } from "node:child_process";
import { writeSync } from "node:fs";
import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { makeTest } from "./fixtures/harness.mjs";
import {
  frameworkArgv,
  launchAndWait,
  loadLaunchConfig,
  sharedSessionUserDir,
} from "./ui/launch.mjs";
import { prepare, skip } from "./ui/support.mjs";
import * as appManager from "./ui/app-manager.mjs";
import * as appsInspector from "./ui/apps-inspector.mjs";
import * as boot from "./ui/boot.mjs";
import * as intents from "./ui/intents.mjs";
import * as loadFailure from "./ui/load-failure.mjs";
import * as moduleInspector from "./ui/module-inspector.mjs";
import * as openApp from "./ui/open-app.mjs";
import * as packageManager from "./ui/package-manager.mjs";
import * as repositoriesRemove from "./ui/repositories-remove.mjs";
import * as repositoriesRestore from "./ui/repositories-restore.mjs";
import * as repositories from "./ui/repositories.mjs";
import * as settings from "./ui/settings.mjs";
import * as shell from "./ui/shell.mjs";
import * as shortcuts from "./ui/shortcuts.mjs";
import * as sidebar from "./ui/sidebar.mjs";
import * as welcome from "./ui/welcome.mjs";
import * as windowTests from "./ui/window.mjs";
import * as workspace from "./ui/workspace.mjs";

const __dirname = dirname(fileURLToPath(import.meta.url));
const projectRoot = resolve(__dirname, "..");
const qtMcpRoot = process.env.LOGOS_QT_MCP || resolve(projectRoot, "result-mcp");

const suiteStart = Date.now();
process.on("exit", () => {
  const elapsed = `Total elapsed: ${((Date.now() - suiteStart) / 1000).toFixed(1)}s\n`;
  try {
    writeSync(1, elapsed);
  } catch {
    try {
      writeSync(2, elapsed);
    } catch {
      // Best-effort shutdown logging only; never fail the suite on exit.
    }
  }
});

const launch = await loadLaunchConfig();

function selected(names) {
  if (!launch.filter) return true;
  const needle = launch.filter.toLowerCase();
  return names.some((name) => name.toLowerCase().includes(needle));
}

const ISOLATED = [
  ["boot", boot],
  ["repositories-remove", repositoriesRemove],
  ["repositories-restore", repositoriesRestore],
];

// Putting the default repository back fetches it. Offscreen has no network,
// so that case only skips; starting a process for the skip does not fit CI.
function isolatedRuns(group) {
  return !(group === "repositories-restore" && launch.platform === "offscreen");
}

if (launch.app) {
  for (const [group, suite] of ISOLATED) {
    if (!selected(suite.names)) continue;
    if (!isolatedRuns(group)) {
      console.log(`\n--- ${group}: skipped in ${launch.platform} mode ---\n`);
      for (const name of suite.names) {
        if (!selected([name])) continue;
        console.log(`  ○ ${name} (skipped in ${launch.platform} mode)`);
      }
      continue;
    }
    console.log(`\n--- ${group}: own process ---\n`);
    const child = spawn(
      process.execPath,
      [resolve(__dirname, "ui/run-isolated.mjs"), group, ...process.argv.slice(2)],
      { stdio: "inherit" },
    );
    const code = await new Promise((resolveExit) => {
      child.on("error", (err) => {
        console.error(err.message);
        resolveExit(1);
      });
      child.on("exit", (status, signal) => {
        resolveExit(signal ? 1 : (status ?? 1));
      });
    });
    if (code !== 0) process.exit(code);
  }
}

const shared = [
  welcome,
  workspace,
  sidebar,
  openApp,
  settings,
  appsInspector,
  packageManager,
  moduleInspector,
  shell,
  appManager,
  repositories,
  shortcuts,
  windowTests,
  intents,
  loadFailure,
];

if (launch.app && launch.filter && !shared.some((suite) => selected(suite.names))) {
  process.exit(0);
}

// The framework reads the inspector port when it is imported, and `--ci` in
// argv would make it launch a second app. It only sees the test-name filter.
if (launch.app) {
  const userDir = sharedSessionUserDir(launch);
  await launchAndWait(launch, userDir ? { userDir } : {});
} else if (launch.portSource !== "default") {
  process.env.QML_INSPECTOR_PORT = String(launch.port);
}
process.argv = frameworkArgv(launch.filter, launch.verbose);

const { test: frameworkTest, run } = await import(
  resolve(qtMcpRoot, "test-framework/framework.mjs")
);

if (!launch.app) {
  // No binary to spawn, so the irreversible cases cannot have their own
  // process. Running them here would remove the default repository from the
  // app that is already up, and the boot cases only describe a process that
  // just started.
  for (const [, suite] of ISOLATED) {
    for (const name of suite.names) {
      if (!selected([name])) continue;
      skip(name, "needs its own process, and no app binary was given");
    }
  }
}

const test = makeTest(frameworkTest, { before: prepare });
// Before any dialog has opened. Once the overlay has been shown it stays sized,
// and the launch check would be reading that instead of the startup state.
shell.registerAtLaunch(test);
for (const suite of shared) suite.register(test);

await run();

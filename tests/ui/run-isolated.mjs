#!/usr/bin/env node
// One fresh Basecamp for a group whose cases cannot share the suite's app.
// The parent (tests/ui-tests.mjs) spawns this when a binary is configured.
// argv[2] is the group id; everything after it is the same CLI the parent parsed.

import { dirname, resolve } from "node:path";
import { fileURLToPath } from "node:url";
import { makeTest } from "../fixtures/harness.mjs";
import { ISOLATED_PORT_OFFSET } from "./constants.mjs";
import {
  frameworkArgv,
  freshUserDir,
  isolatedUserDirSource,
  launchAndWait,
  loadLaunchConfig,
} from "./launch.mjs";

const __dirname = dirname(fileURLToPath(import.meta.url));
const projectRoot = resolve(__dirname, "../..");
const GROUPS = {
  boot: "./boot.mjs",
  "repositories-remove": "./repositories-remove.mjs",
  "repositories-restore": "./repositories-restore.mjs",
};

function fail(message) {
  console.error(message);
  process.exit(1);
}

const [group, ...parentArgs] = process.argv.slice(2);
if (!GROUPS[group]) fail(`unknown isolated group "${group}"`);
if (ISOLATED_PORT_OFFSET[group] === undefined) fail(`no port offset for "${group}"`);

const launch = await loadLaunchConfig(parentArgs);
if (!launch.app) fail(`isolated group "${group}" needs an app binary (--ci, --app, or tests/ui/local.mjs)`);

const port = launch.port + ISOLATED_PORT_OFFSET[group];
const userDir = freshUserDir(group, isolatedUserDirSource(launch));
const suite = await import(GROUPS[group]);
suite.seed?.(userDir);
await launchAndWait(launch, { port, userDir });

const qtMcpRoot = process.env.LOGOS_QT_MCP || resolve(projectRoot, "result-mcp");
const { test: frameworkTest, run } = await import(
  resolve(qtMcpRoot, "test-framework/framework.mjs")
);

// support.mjs captured CI_MODE from the original argv (--ci still present).
// run() must not see --ci: it would launch a second app on the default port.
process.argv = frameworkArgv(launch.filter, launch.verbose);

suite.register(makeTest(frameworkTest));
await run();

#!/usr/bin/env node
// ---------------------------------------------------------------------------
// logos-basecamp lifecycle tests — the nightly suite of the MCP test plan
// (L1–L31: install gates, failure paths, uninstall cascades, module IPC,
// restart).
//
// Every test gets a fresh app on its own --user-dir, so a test may install,
// uninstall, break or restart whatever it likes without touching the next
// one. The shared-instance model of ui-tests.mjs does not fit, and unlike
// shutdown-tests.mjs the tests act AFTER startup, so the epilogue scans the
// whole captured log for QML errors, not only the startup part.
//
// Per test, in order:
//   1. a fresh user dir, a fresh app (offscreen, --new-instance), stdout and
//      stderr captured, the inspector awaited;
//   2. first-run onboarding dismissed with "Let's go" (a test that seeds a
//      plugin before boot never sees it, so either state is accepted);
//   3. the body, with { app, child, userDir, log, note };
//   4. G-ERR  — no QML error anywhere in the captured output;
//      G-ALIVE — the inspector still answers within 5 s;
//      G-EXIT  — SIGTERM, exit code 0 within 25 s (SIGKILL as the fallback).
// The user dir is kept under $TMPDIR for post-mortem.
//
// Usage:
//   node tests/lifecycle-tests.mjs <app-binary> [name filter]
//
// Set LOGOS_QT_MCP to override the framework path (nix builds set this
// automatically). Default: ./result-mcp. LGX_CLI names the lgx CLI the
// fixtures are built with; LGX_VARIANT their variant (a dev build accepts
// only "<platform>-dev"). QML_INSPECTOR_PORT is passed through (default 3768):
// tests run one at a time, and the next app is spawned only after the
// previous one has exited.
// ---------------------------------------------------------------------------

import { fileURLToPath } from "node:url";
import { dirname, join, resolve } from "node:path";
import { existsSync, mkdirSync, mkdtempSync, readdirSync, readFileSync, realpathSync, rmSync, statSync, writeFileSync } from "node:fs";
import { tmpdir } from "node:os";
import { connect as tcpConnect } from "node:net";
import {
  assertNoNewPartialFiles,
  assertResponsive,
  expectAbsent,
  findByObjectName,
  installViaPmu,
  makeUserDir,
  pollProperty,
  scanForQmlErrors,
  sleep,
  snapshotPartialFiles,
  spawnBasecamp,
  waitForExit,
  waitForPort,
} from "./fixtures/harness.mjs";
import { makeBadManifestLgx, makeLgx, makeLifecycleFixtures, makeNoManifestLgx, makeNoViewLgx, makeSigningKey, makeTruncatedLgx, seedRelease, signLgx, writeCorruptInstalledPlugin, writeInstalledPlugin } from "./fixtures/lgx.mjs";
import { serveRepository } from "./fixtures/https-repo.mjs";

const __dirname = dirname(fileURLToPath(import.meta.url));
const projectRoot = resolve(__dirname, "..");
const qtMcpRoot = process.env.LOGOS_QT_MCP || resolve(projectRoot, "result-mcp");
const { Inspector } = await import(resolve(qtMcpRoot, "test-framework/framework.mjs"));

const APP_BIN = process.argv[2];
const FILTER = process.argv[3] || "";
if (!APP_BIN) {
  console.error("Usage: node tests/lifecycle-tests.mjs <app-binary> [name filter]");
  process.exit(1);
}

const HOST = process.env.QML_INSPECTOR_HOST || "localhost";
const PORT = parseInt(process.env.QML_INSPECTOR_PORT || "3768", 10);
const INSPECTOR_WAIT_MS = 30000;
// Onboarding and the welcome page come up after the core has started.
const FIRST_RUN_WAIT_MS = 30000;
// The Package Manager spawns a ui-host and waits on its ready handshake
// (PluginLoader gives that 30 s) before its QML compiles.
const PMUI_WAIT_MS = 45000;
// App Manager the same, and then its catalog.
const APP_MANAGER_WAIT_MS = 60000;
// Above the longest bounded teardown a single module can cost (see
// shutdown-tests.mjs).
const SHUTDOWN_WAIT_MS = 25000;

// ---------------------------------------------------------------------------
// Fixtures: built once per run, named in one place (tests/fixtures/lgx.mjs).
// ---------------------------------------------------------------------------
const fixtureDir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-lgx-"));
const FIXTURES = makeLifecycleFixtures(fixtureDir);
// trunc.lgx: the first 200 bytes of the valid fixture A (test L16).
const TRUNC_LGX = makeTruncatedLgx(FIXTURES.A_0_1_1, fixtureDir);
// no_manifest.lgx: fixture A's payload in an archive with no manifest.json
// (test L17).
const NO_MANIFEST_LGX = makeNoManifestLgx(fixtureDir);
// empty_version.lgx and no_name.lgx: fixture A, sound but for its manifest,
// which has `"version": ""` in the first and no `name` key in the second
// (test L18). Each says which way it was built.
const EMPTY_VERSION_LGX = makeBadManifestLgx(fixtureDir, {
  fileName: "empty_version.lgx", edit: (manifest) => { manifest.version = ""; } });
const NO_NAME_LGX = makeBadManifestLgx(fixtureDir, {
  fileName: "no_name.lgx", edit: (manifest) => { delete manifest.name; } });
// no_view_app.lgx: a ui_qml package that names Main.qml as its view and
// ships none (test L19). It says which way it was built.
const NO_VIEW_LGX = makeNoViewLgx(fixtureDir);

// ---------------------------------------------------------------------------
// The app as a test body sees it: a thin layer over the inspector protocol.
//
// Clicks are signal-level (callMethod "clicked", the same chain a real click
// runs), as in ui-tests.mjs: the QML lives in offscreen QQuickWindows where
// coordinate hit-testing is unreliable. evaluate round-trips primitives only:
// one property per call, JSON for anything structured.
// ---------------------------------------------------------------------------
class App {
  constructor(inspector) {
    this.inspector = inspector;
  }

  async send(command, params) {
    const res = await this.inspector.send(command, params);
    if (res && res.error) throw new Error(`${command} failed: ${res.error}`);
    return res;
  }

  findByObjectName(name) {
    return findByObjectName(this.inspector, name);
  }

  async findByProperty(property, value) {
    return (await this.send("findByProperty", { property, value })).matches ?? [];
  }

  async findByType(typeName) {
    return (await this.send("findByType", { typeName })).matches ?? [];
  }

  getTree({ depth = 50 } = {}) {
    return this.send("getTree", { depth });
  }

  // Waits for an objectName to appear; returns the match.
  async requireObject(objectName, timeout = 10000) {
    let obj = null;
    await this.waitFor(async () => {
      obj = await this.findByObjectName(objectName);
      if (!obj) throw new Error(`${objectName} not in the QML tree`);
    }, { timeout, interval: 500, description: `${objectName} to exist` });
    return obj;
  }

  // `target`: a match ({ id }), an objectName, or a raw object id.
  async evalOn(target, expression) {
    let objectId = target;
    let unnamed = false;
    if (target && typeof target === "object") {
      objectId = target.id;
    } else if (typeof target === "string") {
      const obj = await this.findByObjectName(target);
      if (obj) objectId = obj.id;
      else unnamed = true;
    }
    const res = await this.inspector.send("evaluate", { objectId, expression });
    if (res.error) {
      // A string that named nothing went through as a raw id; say so, or the
      // failure reads as a bad expression.
      const hint = unnamed ? ` (no object named "${target}" in the QML tree)` : "";
      throw new Error(`evaluate("${expression}") failed: ${res.error}${hint}`);
    }
    return res.result;
  }

  // click(objectName) emits the object's clicked(); click(text, { type,
  // exact }) picks the instance of `type` whose text matches (exact, or a
  // case-insensitive substring) — how the sidebar SECTION buttons are
  // addressed, since a bare text search would land on MainContainer's
  // "Loading Package Manager…" placeholder first (ui-tests.mjs,
  // sidebarSection).
  async click(name, opts = {}) {
    const { type = null, exact = false } = opts;
    let target = null;
    if (type) {
      const wanted = name.toLowerCase();
      for (const m of await this.findByType(type)) {
        const text = await this.evalOn(m, "text");
        if (typeof text !== "string") continue;
        if (exact ? text === name : text.toLowerCase().includes(wanted)) {
          target = m;
          break;
        }
      }
      if (!target) throw new Error(`no ${type} with text "${name}"`);
    } else {
      target = await this.findByObjectName(name);
      if (!target) throw new Error(`${name} not in the QML tree`);
    }
    await this.send("callMethod", { objectId: target.id, method: "clicked" });
  }

  async waitFor(fn, opts = {}) {
    const { timeout = 10000, interval = 500, description = "condition" } = opts;
    const deadline = Date.now() + timeout;
    let last = null;
    for (;;) {
      try {
        return await fn();
      } catch (e) {
        last = e;
      }
      if (Date.now() >= deadline) {
        throw new Error(`timed out after ${timeout}ms waiting for ${description}` +
                        (last ? ` (${last.message})` : ""));
      }
      await sleep(interval);
    }
  }

  // Every text must render somewhere: as a whole `text` property, or as a
  // substring of one in the tree dump.
  async expectTexts(texts) {
    const missing = [];
    let treeStr = null;
    for (const text of texts) {
      if ((await this.findByProperty("text", text)).length > 0) continue;
      if (treeStr === null) treeStr = JSON.stringify(await this.getTree({ depth: 60 }));
      if (treeStr.includes(JSON.stringify(text).slice(1, -1))) continue;
      missing.push(text);
    }
    if (missing.length > 0) {
      throw new Error(`text(s) not rendered: ${missing.map((t) => JSON.stringify(t)).join(", ")}`);
    }
  }
}

// A fresh user dir boots into first-run onboarding (app/OnboardingState.cpp:
// skipped only when plugins/ or modules/ has an entry, an earlier session's
// log exists, or a repositories.json was saved). A test that seeds a plugin
// before boot therefore lands on the welcome page directly.
async function passOnboarding(app) {
  let onboarding = false;
  await app.waitFor(async () => {
    if (await app.findByObjectName("onboardingView")) { onboarding = true; return; }
    if (await app.findByObjectName("welcomePage.greeting")) return;
    throw new Error("neither onboardingView nor welcomePage.greeting is in the QML tree");
  }, { timeout: FIRST_RUN_WAIT_MS, interval: 500, description: "onboarding or the welcome page" });
  if (!onboarding) return;
  await app.requireObject("onboardingQuickSetupButton");
  await app.click("onboardingQuickSetupButton");
  await app.waitFor(async () => {
    if (await app.findByObjectName("onboardingView")) throw new Error("onboardingView still present");
    if (!(await app.findByObjectName("welcomePage.greeting"))) throw new Error("welcomePage.greeting absent");
  }, { timeout: 20000, interval: 500, description: "onboarding to close" });
}

// ---------------------------------------------------------------------------
// Runner. Body-return protocol: throw = FAIL; return skipTest(reason) = SKIP;
// else PASS. opts: { xfail } — loud on unexpected pass; { skip } — not run;
// { env } — for the app; { keepOnboarding } — onboarding left open;
// { expectedQmlError } — a predicate over one line of the app's output: a
// line it accepts is left out of G-ERR, for a test whose subject is a load
// that fails. Every other line is still scanned.
// ---------------------------------------------------------------------------
class SkipTest {
  constructor(reason) { this.reason = reason; }
}
function skipTest(reason) { return new SkipTest(reason); }

// SIGTERM, then the orderly exit; SIGKILL if it does not come.
async function shutDown(child) {
  if (child.exitCode !== null || child.signalCode !== null) {
    return { code: child.exitCode, signal: child.signalCode };
  }
  child.kill("SIGTERM");
  const exit = await waitForExit(child, SHUTDOWN_WAIT_MS);
  if (exit) return exit;
  child.kill("SIGKILL");
  await waitForExit(child, 2000);
  return null;
}

async function runTest(name, body, opts = {}) {
  if (FILTER && !name.includes(FILTER)) return null;
  process.stdout.write(`  ${name} ... `);
  if (opts.skip) {
    console.log(`\x1b[33mSKIP\x1b[0m — ${opts.skip}`);
    return "skip";
  }

  const userDir = makeUserDir("basecamp-lifecycle");
  if (opts.seed) opts.seed(userDir);
  const child = spawnBasecamp(APP_BIN, userDir, { env: opts.env ?? {} });
  const logChunks = [];
  child.stdout.on("data", (d) => logChunks.push(d));
  child.stderr.on("data", (d) => logChunks.push(d));
  const log = () => Buffer.concat(logChunks).toString("utf-8");
  const notes = [];
  const note = (text) => notes.push(text);

  let outcome = "pass";
  let err = null;
  let skipReason = null;
  const inspector = new Inspector();
  let connected = false;
  try {
    await waitForPort(HOST, PORT, INSPECTOR_WAIT_MS, child);
    await inspector.connect();
    connected = true;
    const app = new App(inspector);
    if (!opts.keepOnboarding) await passOnboarding(app);
    const ret = await body({ app, child, userDir, log, note });
    if (ret instanceof SkipTest) {
      outcome = "skip";
      skipReason = ret.reason;
    } else {
      // G-ERR over the whole run: lifecycle tests act after startup.
      const qmlErrors = scanForQmlErrors(log())
        .filter((line) => !(opts.expectedQmlError && opts.expectedQmlError(line)));
      if (qmlErrors.length > 0) {
        throw new Error(`G-ERR: QML error(s):\n  ${qmlErrors.join("\n  ")}`);
      }
      await assertResponsive(app); // G-ALIVE
    }
  } catch (e) {
    outcome = "fail";
    err = e;
  }

  if (connected) {
    try { inspector.disconnect?.(); } catch { /* already gone */ }
  }
  // G-EXIT: every test ends with the app exited with code 0.
  const exit = await shutDown(child);
  if (outcome === "pass") {
    if (!exit) {
      outcome = "fail";
      err = new Error(`G-EXIT: did not exit within ${SHUTDOWN_WAIT_MS}ms of SIGTERM (killed)`);
    } else if (exit.signal) {
      outcome = "fail";
      err = new Error(`G-EXIT: terminated by signal ${exit.signal} instead of orderly exit`);
    } else if (exit.code !== 0) {
      outcome = "fail";
      err = new Error(`G-EXIT: exit code ${exit.code}, want 0`);
    }
  }

  if (outcome === "pass" && opts.xfail) {
    outcome = "fail";
    err = new Error(
      `XPASS: test passed but is marked xfail (${opts.xfail}) — the fix ` +
      `landed, remove the xfail marker`);
  } else if (outcome === "fail" && opts.xfail) {
    console.log(`\x1b[33mXFAIL\x1b[0m (${opts.xfail}) — ${err.message}`);
    for (const n of notes) console.log(`    ${n}`);
    return "pass";
  }

  if (outcome === "pass") {
    console.log("\x1b[32mOK\x1b[0m");
  } else if (outcome === "skip") {
    console.log(`\x1b[33mSKIP\x1b[0m — ${skipReason}`);
  } else {
    console.log(`\x1b[31mFAIL\x1b[0m — ${err.message}`);
  }
  for (const n of notes) console.log(`    ${n}`);
  if (outcome === "fail") {
    console.log(`    user dir kept for post-mortem: ${userDir}`);
    process.stderr.write("--- app output ---\n");
    process.stderr.write(log());
    process.stderr.write("--- end app output ---\n");
  }
  return outcome;
}

// ---------------------------------------------------------------------------
// Shared steps
// ---------------------------------------------------------------------------
function assertEq(actual, expected, what) {
  if (actual !== expected) {
    throw new Error(`${what}=${JSON.stringify(actual)} (expected ${JSON.stringify(expected)})`);
  }
}

// Pins a click to a sidebar SECTION button (ui-tests.mjs, sidebarSection).
const sidebarSection = { exact: true, type: "SidebarCircleButton" };

// Opens the Package Manager section and waits for PMUI's own header text —
// the one string basecamp's QML never renders — and for pmui.BackendStore,
// which is created lazily on first activation and is what installs go through.
async function openPackageManager(app) {
  await app.click("Package Manager", sidebarSection);
  await app.waitFor(async () => { await app.expectTexts(["Manage your plugins and packages."]); },
    { timeout: PMUI_WAIT_MS, interval: 500, description: "the Package Manager view to load" });
  await app.requireObject("pmui.BackendStore", PMUI_WAIT_MS);
}

// The dialog instances are always in the tree (OverlayDialogs.qml) and only
// `visible` flips; a closed one keeps the texts it last rendered.
const INSTALL_GATE = "confirmationDialog.installGate";
const INSTALL_ERROR = "confirmationDialog.installError";

// What PackageCoordinator::beginPackageConfirmation logs when it refuses a
// confirm_* intent because a dialog already owns the screen. The queue
// (ConfirmationQueue) shows one at a time, so a waiting request never gets it.
const REFUSAL_LOG = "confirmation in flight, refusing";
// What UIPluginManager::onPmuiInstallProgress logs when PMUI reports a failed
// install over its progress signal (the same report opens INSTALL_ERROR).
const PMUI_FAILURE_LOG = "package_manager_ui install failure for";

async function waitGateHidden(app, timeout = 5000) {
  const gate = await app.requireObject(INSTALL_GATE);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible`);
  }, { timeout, interval: 100, description: "the install gate to close" });
}

// Title and body of an OPEN gate: its title, and the texts its header and
// content render, the body being the LogosText named confirmationDialog.body.
async function gateTexts(app, gate) {
  const nodes = JSON.parse(await app.evalOn(gate, `(() => {
    const out = [];
    const walk = (node) => {
      if (!node) return;
      if (typeof node.text === "string")
        out.push({ text: node.text, objectName: node.objectName || "" });
      const kids = node.children;
      if (!kids || typeof kids.length !== "number") return;
      for (let i = 0; i < kids.length; i += 1) walk(kids[i]);
    };
    walk(header);
    walk(contentItem);
    return JSON.stringify(out);
  })()`));
  const body = nodes.find((n) => n.objectName === "confirmationDialog.body");
  const title = await app.evalOn(gate, "title");
  return { title: typeof title === "string" ? title : "", body: body ? body.text : "", texts: nodes.map((n) => n.text) };
}

// PMU's installLocalPackage with nothing waited on: for a test that fires
// more than one, or expects the gate to stay open. Returns the moment the
// call had been made on the Qt side.
async function installLocalPackage(app, store, lgxPath) {
  await app.send("callMethod", {
    objectId: store.id, method: "installLocalPackage", args: [`file://${resolve(lgxPath)}`],
  });
  return Date.now();
}

// Where PMUI's refusal of a request can be read from here, best first. The
// plan names PMUI's own notice `pmui.messageNotice`; package_manager_ui is a
// flake input (not in this tree), so whether its notice carries that
// objectName could not be checked at the pinned revision from this checkout.
// It is probed at run time instead: a shown message there wins; otherwise
// the next two witnesses stand in — Basecamp's own "Install Failed" notice,
// raised when PMUI reports the failed install over its progress signal
// (UIPluginManager::onPmuiInstallProgress), and the log line that same
// report leaves. Returns null when none has anything yet; `hook: true` when
// the PMUI object exists but shows nothing and no other witness has anything
// either (the hook exists, so a silent refusal is a failure, not a gap).
async function pmuiErrorReport(app, log) {
  const notice = await app.findByObjectName("pmui.messageNotice");
  if (notice) {
    const state = JSON.parse(await app.evalOn(notice, `JSON.stringify({
      visible: typeof visible === "boolean" ? visible : null,
      shown: typeof shown === "boolean" ? shown : null,
      title: typeof title === "string" ? title : "",
      text: typeof text === "string" ? text : "",
      message: typeof message === "string" ? message : "",
    })`));
    const words = [state.title, state.text, state.message].filter((s) => s.length > 0);
    const hidden = state.visible === false || state.shown === false;
    if (words.length > 0 && !hidden) return { via: "pmui.messageNotice", text: words.join(" — ") };
  }
  const dialog = await app.findByObjectName(INSTALL_ERROR);
  if (dialog && (await app.evalOn(dialog, "visible")) === true) {
    const name = await app.evalOn(dialog, "moduleName");
    const message = await app.evalOn(dialog, "errorMessage");
    return { via: INSTALL_ERROR, text: `${name}: ${message}` };
  }
  const line = log().split("\n").find((l) => l.includes(PMUI_FAILURE_LOG));
  if (line) return { via: "app log", text: line.trim() };
  return notice ? { via: "pmui.messageNotice", text: "", hook: true } : null;
}

// The witnesses that only a FAILED install leaves: Basecamp's "Install Failed"
// notice and the log line behind it. Not pmui.messageNotice, whose text could
// as well be a status ("Installing…") or a success as an error. For a test
// that must not mistake a successful install for a reported failure.
async function installFailureWitness(app, log) {
  const dialog = await app.findByObjectName(INSTALL_ERROR);
  if (dialog && (await app.evalOn(dialog, "visible")) === true) {
    const name = await app.evalOn(dialog, "moduleName");
    const message = await app.evalOn(dialog, "errorMessage");
    return { via: INSTALL_ERROR, text: `${name}: ${message}` };
  }
  const line = log().split("\n").find((l) => l.includes(PMUI_FAILURE_LOG));
  if (line) return { via: "app log", text: line.trim() };
  return null;
}

// OK on Basecamp's "Install Failed" notice, and the notice gone within 5 s.
async function dismissInstallError(app) {
  const dialog = await app.requireObject(INSTALL_ERROR);
  await app.click(`${INSTALL_ERROR}.confirm`);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(dialog, "visible"), false, `${INSTALL_ERROR} visible`);
  }, { timeout: 5000, interval: 100, description: "the Install Failed notice to close" });
}

// What UIPluginManager::onPmuiInstallProgress puts in the notice when PMUI
// reports a failure with no error text. The notice's message is therefore
// never empty: a reason was given only when it reads something else.
const UNSPECIFIED_INSTALL_FAILURE = "The package manager reported an unspecified installation failure.";

// A local file the product cannot install, asked for through Package Manager:
// Basecamp's "Install Failed" notice opens within 10 s, names the file by one
// of `labels` and carries the package manager's own reason; no install gate
// opens, before the notice or in the 3 s after OK closed it; and none of the
// packages in `absent` has a sidebar tile or an entry under <userDir>/plugins
// (a partial extraction would leave "<name>" or "<name>.something"). Returns
// the reason. The caller proves the pending slot free with its next install.
// A caller whose file the product may ask about instead passes `ifGate`: an
// install gate that opens before the notice is then handed to it, open, to
// judge and close; nothing may be installed after it either, and null is
// returned. Without it any install gate fails the test.
async function expectLocalInstallRejected(app, lgxPath, labels, { userDir, log, note, absent = [], ifGate = null }) {
  const accepted = [].concat(labels);
  // Nothing installed, nothing half-extracted.
  const nothingInstalled = async () => {
    const pluginsDir = join(userDir, "plugins");
    for (const name of absent) {
      await expectAbsent(app, `sidebar.app.${name}`, 2000);
      const left = existsSync(pluginsDir)
        ? readdirSync(pluginsDir).filter((entry) => entry.startsWith(name)) : [];
      if (left.length > 0) {
        throw new Error(`${pluginsDir} has ${JSON.stringify(left)} after the file was rejected`);
      }
    }
  };
  await openPackageManager(app);
  const store = await app.requireObject("pmui.BackendStore");
  const gate = await app.requireObject(INSTALL_GATE);
  const notice = await app.requireObject(INSTALL_ERROR);
  assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before the request`);
  assertEq(await app.evalOn(notice, "visible"), false, `${INSTALL_ERROR} visible before the request`);
  const gateStaysShut = async (when) => {
    if ((await app.evalOn(gate, "visible")) === true) {
      const { body } = await gateTexts(app, gate);
      throw new Error(`${INSTALL_GATE} opened ${when}: ${JSON.stringify(body)}`);
    }
  };

  const requested = await installLocalPackage(app, store, lgxPath);
  for (;;) {
    if (ifGate && (await app.evalOn(gate, "visible")) === true) {
      note(`${INSTALL_GATE} opened ${Date.now() - requested} ms after the request`);
      await ifGate(gate);
      await nothingInstalled();
      return null;
    }
    await gateStaysShut("for a file that cannot be installed");
    if ((await app.evalOn(notice, "visible")) === true) break;
    if (Date.now() - requested >= 10000) {
      const report = await pmuiErrorReport(app, log);
      throw new Error(`${INSTALL_ERROR} did not open within 10 s of installLocalPackage (` +
                      (report && report.text ? `the refusal was reported via ${report.via}: ${report.text}`
                                             : "no refusal was reported anywhere") + ")");
    }
    await sleep(100);
  }
  note(`${INSTALL_ERROR} opened ${Date.now() - requested} ms after the request`);

  // Read while open: a closed instance keeps stale text.
  const { title, body } = await gateTexts(app, notice);
  const message = await app.evalOn(notice, "errorMessage");
  note(`Install Failed notice: body=${JSON.stringify(body)} errorMessage=${JSON.stringify(message)}`);
  assertEq(title, "Install Failed", `${INSTALL_ERROR} title`);
  const wanted = accepted.map((label) => `'${label}' could not be installed. The package manager reported:`);
  const shown = wanted.findIndex((start) => body.startsWith(start));
  if (shown < 0) {
    throw new Error(`${INSTALL_ERROR} body ${JSON.stringify(body)} does not start ` +
                    wanted.map((w) => JSON.stringify(w)).join(" or "));
  }
  if (accepted.length > 1) note(`the notice names it '${accepted[shown]}'`);
  if (typeof message !== "string" || message.trim().length === 0) {
    throw new Error(`${INSTALL_ERROR} errorMessage is empty: ${JSON.stringify(message)}`);
  }
  if (message.trim() === UNSPECIFIED_INSTALL_FAILURE) {
    throw new Error(`${INSTALL_ERROR} carries the shell's placeholder, not a reason from the package manager: ` +
                    JSON.stringify(message));
  }
  const box = await app.requireObject(`${INSTALL_ERROR}.message`);
  assertEq(await app.evalOn(box, "visible"), true, `${INSTALL_ERROR}.message visible`);
  await gateStaysShut("alongside the Install Failed notice");

  await dismissInstallError(app);
  const closed = Date.now();
  while (Date.now() - closed < 3000) {
    await gateStaysShut("after the Install Failed notice was closed");
    await sleep(100);
  }
  await gateStaysShut("after the Install Failed notice was closed");

  await nothingInstalled();
  return message;
}

// ---------------------------------------------------------------------------
// Tests
// ---------------------------------------------------------------------------
console.log(`\nlogos-basecamp lifecycle tests (${process.platform})\n`);
const suiteStart = Date.now();
const results = [];

// L1. Cancelling the install gate: no files, no tile, no row, and the pending
// install slot (PackageCoordinator::cancelInstallGate clears
// m_pendingInstallRequestId) is free for the next request.
results.push(await runTest("install: cancelling the install gate leaves nothing behind",
  async ({ app, userDir, note }) => {
    await openPackageManager(app);
    const greeting = await app.requireObject("welcomePage.greeting");
    const rowCount = () => app.evalOn(greeting, "backend.settings.apps.rowCount()");
    const rowsBefore = await rowCount();
    if (typeof rowsBefore !== "number") {
      throw new Error(`settings.apps.rowCount() read as ${JSON.stringify(rowsBefore)}`);
    }
    const pluginDir = join(userDir, "plugins", "test_qml_only");
    const gate = await app.requireObject(INSTALL_GATE);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before any install`);

    // The gate: its title, and a body that leads with the package and the
    // version. The package is named by its display name when one is known,
    // by its raw name otherwise; the clause after the version says who
    // signed it once the check has run (this fixture: nobody).
    const BODY_RE = /^Install '(Test QML Only|test_qml_only)' v0\.1\.1([^.]*)\.(?: |$)/;
    await installViaPmu(app, FIXTURES.A_0_1_1, {
      confirm: false,
      whileOpen: async (open) => {
        const { title, body, texts } = await gateTexts(app, open);
        if (!texts.includes("Install Package?")) {
          throw new Error(`open gate renders no "Install Package?" (texts: ${JSON.stringify(texts)})`);
        }
        assertEq(title, "Install Package?", "install gate title");
        if (!BODY_RE.test(body)) {
          throw new Error(`install gate body ${JSON.stringify(body)} does not start ` +
                          `"Install 'Test QML Only' v0.1.1."`);
        }
        note(`gate body: ${body}`);
      },
    });
    await waitGateHidden(app, 5000);

    await expectAbsent(app, "sidebar.app.test_qml_only", 10000);
    if (existsSync(pluginDir)) throw new Error(`${pluginDir} exists after cancel`);
    assertEq(await rowCount(), rowsBefore, "settings.apps.rowCount() after cancel");

    // A second request opens a NEW gate: the first cancel released the
    // pending slot, or this one would be refused as "confirmation in flight".
    await installViaPmu(app, FIXTURES.A_0_1_1, {
      confirm: false,
      whileOpen: async (open) => {
        assertEq(await app.evalOn(open, "visible"), true, `${INSTALL_GATE} visible on the second request`);
        const { title } = await gateTexts(app, open);
        assertEq(title, "Install Package?", "second install gate title");
      },
    });
    await waitGateHidden(app, 5000);
    await expectAbsent(app, "sidebar.app.test_qml_only", 3000);
    if (existsSync(pluginDir)) throw new Error(`${pluginDir} exists after the second cancel`);
    assertEq(await rowCount(), rowsBefore, "settings.apps.rowCount() after the second cancel");
  }));

// L2. Two local installs asked for back-to-back. Only one dialog may own the
// screen, and each is the person's to answer, so the second waits its turn:
// Package Manager holds a local file behind the one before it and asks
// Basecamp only once that one is through. Nothing is refused (before the
// queue, a second confirmation was answered errFailed, "confirmation in
// flight, refusing"), the open gate is never repointed at the newcomer (the
// person would be consenting to a package they never read about), and the
// second is not dropped: its own gate opens, unasked, once the first is
// installed, and confirming it installs it.
results.push(await runTest("install: two local installs back-to-back — the second waits its turn, never refused, clobbered or dropped",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore");
    const gate = await app.requireObject(INSTALL_GATE);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before any install`);
    const pluginDirA = join(userDir, "plugins", "test_qml_only");
    const pluginDirB = join(userDir, "plugins", "test_qml_only_b");
    const B_NAMED = /test_qml_only_b|Test QML Only B/;
    const gateNames = async () => ({
      name: await app.evalOn(gate, "moduleName"),
      ...(await gateTexts(app, gate)),
    });
    const assertNothingRefused = async (when) => {
      for (const line of [REFUSAL_LOG, PMUI_FAILURE_LOG]) {
        if (log().includes(line)) throw new Error(`app log has "${line}" ${when}`);
      }
      const failure = await app.findByObjectName(INSTALL_ERROR);
      if (failure && (await app.evalOn(failure, "visible")) === true) {
        throw new Error(`"Install Failed" is shown ${when}: ` +
                        `${await app.evalOn(failure, "moduleName")}: ${await app.evalOn(failure, "errorMessage")}`);
      }
    };

    // Two raw requests, A then B, back-to-back: installViaPmu cannot fire the
    // second, it blocks on the gate the first one opens.
    await installLocalPackage(app, store, FIXTURES.A_0_1_1);
    await installLocalPackage(app, store, FIXTURES.B_0_1_1);

    // Exactly one gate, and it is A's: moduleName (what confirm answers for)
    // and the body (what the person reads) agree on test_qml_only.
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
    }, { timeout: 30000, interval: 200, description: "the install gate to open" });
    const A_BODY_RE = /^Install '(Test QML Only|test_qml_only)' v0\.1\.1\b/;
    const assertGateIsA = async (when) => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible ${when}`);
      const { name, title, body } = await gateNames();
      assertEq(title, "Install Package?", `install gate title ${when}`);
      assertEq(name, "test_qml_only", `install gate moduleName ${when}`);
      if (!A_BODY_RE.test(body) || B_NAMED.test(body)) {
        throw new Error(`install gate body ${when} does not name A alone: ${JSON.stringify(body)}`);
      }
      return body;
    };
    note(`gate body: ${await assertGateIsA("on open")}`);
    const visibleGates = [];
    for (const m of await app.findByProperty("objectName", INSTALL_GATE)) {
      if ((await app.evalOn(m, "visible")) === true) visibleGates.push(m);
    }
    assertEq(visibleGates.length, 1, "visible install gates");
    const upgradeGate = await app.requireObject("confirmationDialog.upgradeCascade");
    assertEq(await app.evalOn(upgradeGate, "visible"), false, "confirmationDialog.upgradeCascade visible");

    // While A's gate is unanswered, B waits: 5 s in which the gate stays A's,
    // nothing is refused or reported failed, and nothing of either is on disk.
    const waitEnd = Date.now() + 5000;
    while (Date.now() < waitEnd) {
      await assertGateIsA("while B waits");
      await assertNothingRefused("while B waits");
      for (const dir of [pluginDirA, pluginDirB]) {
        if (existsSync(dir)) throw new Error(`${dir} exists before A's gate is answered`);
      }
      await sleep(400);
    }

    // Confirm A's gate — once the signer check has enabled the button — and
    // look one last time at what is being answered.
    const confirmButton = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirmButton, "enabled"), true, `${INSTALL_GATE}.confirm enabled`);
    }, { timeout: 30000, interval: 300, description: "the install gate's confirm to enable" });
    await assertGateIsA("when confirmed");
    await app.send("callMethod", { objectId: confirmButton.id, method: "clicked" });

    // B's turn comes with no new request: the same gate opens again, for B.
    // It is asked about only once A is through, so A is on disk by then and
    // nothing of B is.
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "test_qml_only_b", "the install gate");
    }, { timeout: 60000, interval: 200, description: "the install gate to open for B at its turn" });
    if (!existsSync(join(pluginDirA, "manifest.json"))) {
      throw new Error(`${pluginDirA}/manifest.json missing when B is asked about`);
    }
    if (existsSync(pluginDirB)) throw new Error(`${pluginDirB} exists before B's gate is answered`);
    const B_BODY_RE = /^Install '(Test QML Only B|test_qml_only_b)' v0\.1\.1\b/;
    const { title: titleB, body: bodyB } = await gateNames();
    assertEq(titleB, "Install Package?", "install gate title for B");
    if (!B_BODY_RE.test(bodyB)) {
      throw new Error(`install gate body for B ${JSON.stringify(bodyB)} does not start ` +
                      `"Install 'test_qml_only_b' v0.1.1"`);
    }
    note(`B's gate body: ${bodyB}`);
    await app.requireObject("sidebar.app.test_qml_only", 60000);
    await assertNothingRefused("when B is asked about");

    // Confirming B's gate installs B, beside A.
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirmButton, "enabled"), true, `${INSTALL_GATE}.confirm enabled`);
    }, { timeout: 30000, interval: 300, description: "B's gate's confirm to enable" });
    assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "test_qml_only_b", "the install gate when confirmed");
    await app.send("callMethod", { objectId: confirmButton.id, method: "clicked" });
    await waitGateHidden(app, 15000);
    await app.requireObject("sidebar.app.test_qml_only_b", 60000);
    if (!existsSync(join(pluginDirB, "manifest.json"))) {
      throw new Error(`${pluginDirB}/manifest.json missing after confirming B`);
    }
    if (!(await app.findByObjectName("sidebar.app.test_qml_only"))) {
      throw new Error("sidebar.app.test_qml_only vanished while B installed");
    }
    await assertNothingRefused("after both installed");
  }));

// L3. An install gate nobody answers. PMUI's confirm_install is an intent the
// shell itself provides, dispatched with no chooser, so the broker's
// Dispatched phase bounds it: 20 s (m_responseTimeoutMs) when the provider
// had no handler, the 10-minute leak backstop (kChooserBackstopMs) when it
// had one. MainUIBackend's shell endpoint reports one receiver whenever
// PackageCoordinator::beginPackageConfirmation takes the request, so a gate
// that opened is under the backstop: 30 s of silence — past the 20 s deadline
// on purpose — must leave it open, and the late answer still installs. Were
// the gate gone at 30 s, the message says whether PMUI was told (the 20 s
// deadline applied: a product finding, and this test would then assert that)
// or nothing was (a silent drop, a failure either way). A gate still open
// over a request the broker has already ended would fail the same way: PMUI
// reports the failure before the gate is answered, and that is checked at
// the 30 s mark too, so it does not surface as a bare "A never installed".
results.push(await runTest("install: gate left unanswered stays open and still works when answered",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore");
    const gate = await app.requireObject(INSTALL_GATE);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before any install`);
    const pluginDir = join(userDir, "plugins", "test_qml_only");

    const requested = await installLocalPackage(app, store, FIXTURES.A_0_1_1);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
    }, { timeout: 30000, interval: 200, description: "the install gate to open" });
    const openedAfterMs = Date.now() - requested;
    assertEq(await app.evalOn(gate, "moduleName"), "test_qml_only", "install gate moduleName");
    note(`gate opened ${openedAfterMs} ms after installLocalPackage`);

    // The observation window: a fixed 30 s with no click, `visible` sampled
    // throughout so a gate that closed and reopened would show as well.
    const UNANSWERED_MS = 30000;
    const samples = await pollProperty(app, gate.id, "visible", UNANSWERED_MS, { intervalMs: 500 });
    const stillOpen = await app.evalOn(gate, "visible");
    const flips = samples.slice(1);
    if (stillOpen !== true || flips.length > 0) {
      const report = await pmuiErrorReport(app, log);
      const told = report && report.text.length > 0;
      const timedOut = told && /timed?[ _-]?out/i.test(report.text);
      const history = samples.map((s) => `${s.t}ms:${s.value}`).join(" ");
      throw new Error(
        `${INSTALL_GATE} did not stay open for ${UNANSWERED_MS} ms unanswered ` +
        `(visible=${JSON.stringify(stillOpen)} at the end, samples: ${history}); ` +
        (told
          ? `PMUI reported via ${report.via}: ${report.text}` +
            (timedOut ? " — the 20 s response deadline applied to the shell's own gate"
                      : "")
          : "no error reached PMUI (no pmui.messageNotice text, no Install Failed " +
            "notice, no install-failure log line): a silent drop"));
    }
    // Open, and still a live request: the broker ending the dispatch under
    // the gate (PMUI told of a failure before anyone answered) would make the
    // confirm below answer nothing.
    const early = await installFailureWitness(app, log);
    if (early) {
      throw new Error(`${INSTALL_GATE} is still open after ${UNANSWERED_MS} ms but PMUI ` +
                      `was already told the install failed, via ${early.via}: ${early.text} ` +
                      "— the request ended under the open gate (the 20 s response deadline)");
    }
    note(`gate still visible ${UNANSWERED_MS / 1000} s in with no click (${samples.length} distinct sample(s))`);

    // The late answer. Confirm is enabled once the signer check has run —
    // long since, after 30 s.
    const confirmButton = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirmButton, "enabled"), true, `${INSTALL_GATE}.confirm enabled`);
    }, { timeout: 5000, interval: 200, description: "the install gate's confirm to be enabled" });
    if (existsSync(join(pluginDir, "manifest.json")) ||
        (await app.findByObjectName("sidebar.app.test_qml_only"))) {
      throw new Error("A installed before the unanswered gate was confirmed");
    }
    await app.send("callMethod", { objectId: confirmButton.id, method: "clicked" });
    await waitGateHidden(app, 5000);

    // The answer was delivered and acted on: A installs within 60 s.
    await app.requireObject("sidebar.app.test_qml_only", 60000);
    if (!existsSync(join(pluginDir, "manifest.json"))) {
      throw new Error(`${pluginDir}/manifest.json missing after confirming the late gate`);
    }
    note(`A installed ${Date.now() - requested} ms after the request`);
    // And nothing reported it as failed along the way.
    const late = await installFailureWitness(app, log);
    if (late) {
      throw new Error(`a failure was reported via ${late.via} although A installed: ${late.text}`);
    }
  }));

// L4. The same file a second time. PMUI inspects it, finds the package
// installed at that very version, and raises confirm_upgrade with mode 2
// (PackageTypes/UpgradeMode: Sidegrade), never confirm_install — so the shell
// draws the upgradeCascade dialog in its reinstall wording
// (ConfirmationDialog.qml: "Reinstall Package?", the body leading "Reinstall
// '<label>' to v…", the button "Reinstall"), and the install gate stays
// closed. Confirming hands PMUI the go-ahead: it removes the installed copy
// and extracts the file again (the body says so), which is why the
// manifest's mtime is recorded and reported but not held still. "No-op" is
// the end state: one plugins/test_qml_only directory, one sidebar tile, and
// the app opens and renders its v0.1.1 payload.
const UPGRADE_CASCADE = "confirmationDialog.upgradeCascade";
const LOAD_FAILED = "confirmationDialog.loadFailed";
// What PackageCoordinator logs on package_manager's uiPluginUninstalled /
// uiPluginFileInstalled events: the two halves of a reinstall, in that order.
const UI_PLUGIN_UNINSTALLED_LOG = "UI plugin uninstalled:";
const UI_PLUGIN_INSTALLED_LOG = "UI plugin file installed:";

results.push(await runTest("install: reinstalling the same version — wording and no-op on disk",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore");
    const gate = await app.requireObject(INSTALL_GATE);
    const cascade = await app.requireObject(UPGRADE_CASCADE);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before any install`);
    assertEq(await app.evalOn(cascade, "visible"), false, `${UPGRADE_CASCADE} visible before any install`);
    const TILE = "sidebar.app.test_qml_only";
    const pluginsDir = join(userDir, "plugins");
    const pluginDir = join(pluginsDir, "test_qml_only");
    const manifestPath = join(pluginDir, "manifest.json");
    const countLines = (needle) => log().split("\n").filter((l) => l.includes(needle)).length;
    const fixtureDirs = () => readdirSync(pluginsDir, { withFileTypes: true })
      .filter((e) => e.isDirectory() && e.name.startsWith("test_qml_only"))
      .map((e) => e.name).sort();
    const tileCount = async () => (await app.findByProperty("objectName", TILE)).length;

    // The first install: the plain gate, confirmed.
    await installViaPmu(app, FIXTURES.A_0_1_1, { confirm: true });
    await waitGateHidden(app, 5000);
    await app.requireObject(TILE, 60000);
    await app.waitFor(async () => {
      if (!existsSync(manifestPath)) throw new Error(`${manifestPath} missing`);
    }, { timeout: 10000, interval: 250, description: "the installed manifest.json" });
    const before = statSync(manifestPath);
    note(`manifest.json after the first install: mtime ${before.mtime.toISOString()}, inode ${before.ino}`);
    // The first install's own event line, so the baseline below is taken
    // after it (a run with debug logging off never logs it: bounded, not fatal).
    await app.waitFor(async () => {
      if (countLines(UI_PLUGIN_INSTALLED_LOG) < 1) throw new Error(`no "${UI_PLUGIN_INSTALLED_LOG}" yet`);
    }, { timeout: 10000, interval: 250, description: "the first install's event line" }).catch(() => {});
    const uninstalledBefore = countLines(UI_PLUGIN_UNINSTALLED_LOG);
    const installedBefore = countLines(UI_PLUGIN_INSTALLED_LOG);

    // The same file again. Whichever dialog opens first decides: the install
    // gate showing up for a package already installed at this version is the
    // failure this test exists to catch, so it is sampled on every turn.
    const requested = await installLocalPackage(app, store, FIXTURES.A_0_1_1);
    const openDeadline = Date.now() + 30000;
    for (;;) {
      if ((await app.evalOn(gate, "visible")) === true) {
        const { title, body } = await gateTexts(app, gate);
        throw new Error(`${INSTALL_GATE} opened for the second request (title=${JSON.stringify(title)} ` +
                        `body=${JSON.stringify(body)}); want ${UPGRADE_CASCADE} in reinstall mode`);
      }
      if ((await app.evalOn(cascade, "visible")) === true) break;
      if (Date.now() >= openDeadline) {
        throw new Error(`${UPGRADE_CASCADE} did not open within 30 s of the second installLocalPackage`);
      }
      await sleep(200);
    }
    note(`upgradeCascade opened ${Date.now() - requested} ms after the second installLocalPackage`);

    // The wording, read while the dialog is open (a closed instance keeps
    // stale text). The label is the display name once the package is
    // installed, the raw name otherwise; either is accepted and the one seen
    // is noted. The clause after the version says who signed the file (this
    // fixture: nobody), as on the install gate.
    assertEq(await app.evalOn(cascade, "moduleName"), "test_qml_only", `${UPGRADE_CASCADE} moduleName`);
    assertEq(await app.evalOn(cascade, "upgradeModeKind"), 2, `${UPGRADE_CASCADE} upgradeModeKind (2 = reinstall)`);
    assertEq(await app.evalOn(cascade, "upgradeTargetVersion"), "0.1.1", `${UPGRADE_CASCADE} upgradeTargetVersion`);
    const { title, body, texts } = await gateTexts(app, cascade);
    if (!texts.includes("Reinstall Package?")) {
      throw new Error(`open upgradeCascade renders no "Reinstall Package?" (texts: ${JSON.stringify(texts)})`);
    }
    assertEq(title, "Reinstall Package?", "upgradeCascade title");
    const BODY_RE = /^Reinstall '(Test QML Only|test_qml_only)' to v0\.1\.1([^.]*)\. The current version will be removed first, then the new one downloaded and installed\./;
    const bodyMatch = BODY_RE.exec(body);
    if (!bodyMatch) {
      throw new Error(`upgradeCascade body ${JSON.stringify(body)} does not start ` +
                      `"Reinstall 'Test QML Only' to v0.1.1. The current version will be removed first, …"`);
    }
    note(`dialog body: ${body}`);
    note(`label rendered as ${JSON.stringify(bodyMatch[1])} (${bodyMatch[1] === "Test QML Only" ? "display name" : "raw name"})`);

    // The button says "Reinstall" — with " anyway" appended when the signer
    // check asks the user to go ahead with an unsigned package, the same
    // suffix the install gate's "Install" carries. Never "Upgrade",
    // "Downgrade" or "Install". Enabled once the signer check has run.
    const confirmButton = await app.requireObject(`${UPGRADE_CASCADE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirmButton, "enabled"), true, `${UPGRADE_CASCADE}.confirm enabled`);
    }, { timeout: 30000, interval: 300, description: "the reinstall dialog's confirm to enable" });
    const buttonText = await app.evalOn(confirmButton, "text");
    if (!/^Reinstall( anyway)?$/.test(buttonText)) {
      throw new Error(`${UPGRADE_CASCADE}.confirm reads ${JSON.stringify(buttonText)}, want "Reinstall"`);
    }
    note(`confirm button: ${JSON.stringify(buttonText)}`);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible while the reinstall dialog is open`);
    await app.send("callMethod", { objectId: confirmButton.id, method: "clicked" });
    await app.waitFor(async () => {
      assertEq(await app.evalOn(cascade, "visible"), false, `${UPGRADE_CASCADE} visible`);
    }, { timeout: 5000, interval: 100, description: "the reinstall dialog to close" });

    // PMUI now removes the installed copy and extracts the file again. Wait
    // for the install half to be reported (package_manager's
    // uiPluginFileInstalled event, which also triggers the metadata rescan),
    // watching for a failure report meanwhile; then let the end state settle
    // — manifest, directory listing and tile count unchanged for 3 s — before
    // judging it. A run without the event line (debug logging off) falls
    // through to the settle alone and says so.
    const SETTLE_MS = 60000;
    const settleDeadline = Date.now() + SETTLE_MS;
    let witnessed = false;
    while (Date.now() < settleDeadline) {
      const failure = await installFailureWitness(app, log);
      if (failure) throw new Error(`the reinstall was reported as failed via ${failure.via}: ${failure.text}`);
      if (countLines(UI_PLUGIN_INSTALLED_LOG) > installedBefore) { witnessed = true; break; }
      await sleep(300);
    }
    if (witnessed) {
      note(`reinstall witnessed in the log ${Date.now() - requested} ms after the request ` +
           `(uninstall event: ${countLines(UI_PLUGIN_UNINSTALLED_LOG) > uninstalledBefore ? "yes" : "no"})`);
    } else {
      note(`no "${UI_PLUGIN_INSTALLED_LOG}" line within ${SETTLE_MS / 1000} s; judging the settled end state`);
    }
    const snapshot = async () => {
      const st = existsSync(manifestPath) ? statSync(manifestPath) : null;
      return JSON.stringify({
        manifest: st ? [st.mtimeMs, st.ino, st.size] : null,
        dirs: fixtureDirs(),
        tiles: await tileCount(),
      });
    };
    const snapshotDeadline = Date.now() + SETTLE_MS;
    let last = await snapshot();
    let stableSince = Date.now();
    for (;;) {
      const failure = await installFailureWitness(app, log);
      if (failure) throw new Error(`the reinstall was reported as failed via ${failure.via}: ${failure.text}`);
      const now = await snapshot();
      if (now !== last) { last = now; stableSince = Date.now(); }
      const state = JSON.parse(now);
      const settled = state.manifest !== null && state.tiles >= 1 && Date.now() - stableSince >= 3000;
      if (settled) break;
      if (Date.now() >= snapshotDeadline) {
        throw new Error(`the reinstalled package did not settle within ${SETTLE_MS / 1000} s ` +
                        `of starting the end-state check (last state: ${now})`);
      }
      await sleep(500);
    }

    // On disk: exactly one directory for the package, carrying v0.1.1.
    const dirs = fixtureDirs();
    if (dirs.length !== 1 || dirs[0] !== "test_qml_only") {
      throw new Error(`plugins/test_qml_only* after the reinstall: ${JSON.stringify(dirs)}, want ["test_qml_only"]`);
    }
    const manifest = JSON.parse(readFileSync(manifestPath, "utf-8"));
    assertEq(manifest.name, "test_qml_only", "installed manifest.json name");
    assertEq(manifest.version, "0.1.1", "installed manifest.json version");
    const after = statSync(manifestPath);
    const moved = after.mtimeMs !== before.mtimeMs || after.ino !== before.ino;
    note(`manifest.json after the reinstall: mtime ${after.mtime.toISOString()}, inode ${after.ino} ` +
         `— ${moved ? "rewritten (removed and extracted again)" : "unchanged"}`);
    // A failure reported late is still a failure.
    const late = await installFailureWitness(app, log);
    if (late) throw new Error(`a failure was reported via ${late.via} after the reinstall: ${late.text}`);

    // In the sidebar: exactly one tile, and it opens the app.
    assertEq(await tileCount(), 1, `${TILE} instances after the reinstall`);
    const workspace = await app.requireObject("workspace");
    // The evaluate anchor with `backend` in scope that survives dock churn
    // (ui-tests.mjs, waitForVisibleApp); the workspace itself is a C++ widget
    // and only its scalar dockCount is read there.
    const greeting = await app.requireObject("welcomePage.greeting");
    const visibleApp = () => app.evalOn(greeting, "backend.currentVisibleApp");
    assertEq(await app.evalOn(workspace, "dockCount"), 0, "workspace.dockCount before opening the app");
    await app.click(TILE);
    const dockDeadline = Date.now() + 30000;
    for (;;) {
      const loadFailed = await app.findByObjectName(LOAD_FAILED);
      if (loadFailed && (await app.evalOn(loadFailed, "visible")) === true) {
        throw new Error(`the reinstalled app failed to load: ${await app.evalOn(loadFailed, "errorMessage")}`);
      }
      if ((await app.evalOn(workspace, "dockCount")) === 1) break;
      if (Date.now() >= dockDeadline) {
        throw new Error(`workspace.dockCount did not reach 1 within 30 s of clicking ${TILE} ` +
                        `(currentVisibleApp=${JSON.stringify(await visibleApp())})`);
      }
      await sleep(250);
    }
    await app.waitFor(async () => {
      assertEq(await visibleApp(), "test_qml_only", "backend.currentVisibleApp");
    }, { timeout: 10000, interval: 500, description: "the reinstalled app to become front-most" });
    const PAYLOAD_TEXT = "Test QML Only (test_qml_only) v0.1.1";
    await app.waitFor(async () => { await app.expectTexts([PAYLOAD_TEXT]); },
      { timeout: 20000, interval: 500, description: "the reinstalled app's payload text to render" });
    // Launching moves the tile between Repeaters (same name, new object): still one.
    assertEq(await tileCount(), 1, `${TILE} instances with the app open`);
  }));

// L5. A lower version over a higher one, with the app open. PMUI finds the
// package installed at 0.2.1, sees the file carries 0.1.1, and raises
// confirm_upgrade with mode 1 (PackageTypes/UpgradeMode: Downgrade), never
// confirm_install — so the shell draws the upgradeCascade dialog in its
// downgrade wording (ConfirmationDialog.qml: "Downgrade Package?", the body
// leading "Downgrade '<label>' to v0.1.1.", the button "Downgrade"), and the
// install gate stays closed. The "downgrade" chip in the warning colour sits
// only on dependency-change rows, which this plan has none of, so it is not
// looked for. Confirming is the go-ahead: the running app is unloaded for the
// swap, the installed copy removed, the file extracted, and the package is
// then 0.1.1 on disk — and, reopened, renders its 0.1.1 payload, not the
// 0.2.1 one it rendered before.
results.push(await runTest("install: downgrade gate leads with warning wording",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore");
    const gate = await app.requireObject(INSTALL_GATE);
    const cascade = await app.requireObject(UPGRADE_CASCADE);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before any install`);
    assertEq(await app.evalOn(cascade, "visible"), false, `${UPGRADE_CASCADE} visible before any install`);
    const TILE = "sidebar.app.test_qml_only";
    const manifestPath = join(userDir, "plugins", "test_qml_only", "manifest.json");
    const TEXT_0_2_1 = "Test QML Only (test_qml_only) v0.2.1";
    const TEXT_0_1_1 = "Test QML Only (test_qml_only) v0.1.1";
    const countLines = (needle) => log().split("\n").filter((l) => l.includes(needle)).length;
    // The manifest is removed and extracted again during the swap: absent or
    // half-written reads as "not there yet", never as a failure.
    const manifestVersion = () => {
      if (!existsSync(manifestPath)) return null;
      try { return JSON.parse(readFileSync(manifestPath, "utf-8")).version ?? null; }
      catch { return null; }
    };
    const workspace = await app.requireObject("workspace");
    // The evaluate anchor with `backend` in scope that survives dock churn
    // (ui-tests.mjs, waitForVisibleApp).
    const greeting = await app.requireObject("welcomePage.greeting");
    const visibleApp = () => app.evalOn(greeting, "backend.currentVisibleApp");
    const dockCount = () => app.evalOn(workspace, "dockCount");
    // Clicks the tile and waits for the app's dock to be front-most and its
    // payload text to render. A load failure is reported as one. The
    // metadata rescans that follow an install rebuild the sidebar's tiles
    // (launcherApps is a plain list: same name, new object), so a click
    // whose tile was rebuilt between the find and the invoke fails without
    // firing and is simply made again.
    const openApp = async (payloadText, what) => {
      await app.requireObject(TILE, 60000);
      await app.waitFor(async () => { await app.click(TILE); },
        { timeout: 10000, interval: 250, description: `${TILE} to take the click for ${what}` });
      const dockDeadline = Date.now() + 30000;
      for (;;) {
        const loadFailed = await app.findByObjectName(LOAD_FAILED);
        if (loadFailed && (await app.evalOn(loadFailed, "visible")) === true) {
          throw new Error(`${what} failed to load: ${await app.evalOn(loadFailed, "errorMessage")}`);
        }
        if ((await dockCount()) === 1) break;
        if (Date.now() >= dockDeadline) {
          throw new Error(`workspace.dockCount did not reach 1 within 30 s of clicking ${TILE} for ${what} ` +
                          `(currentVisibleApp=${JSON.stringify(await visibleApp())})`);
        }
        await sleep(250);
      }
      await app.waitFor(async () => {
        assertEq(await visibleApp(), "test_qml_only", "backend.currentVisibleApp");
      }, { timeout: 10000, interval: 500, description: `${what} to become front-most` });
      await app.waitFor(async () => { await app.expectTexts([payloadText]); },
        { timeout: 20000, interval: 500, description: `${what} to render ${JSON.stringify(payloadText)}` });
    };
    // Whether `text` renders anywhere: the inverse of expectTexts, the same
    // two probes (a whole `text` property, a substring of the tree dump).
    const textRendered = async (text) => {
      if ((await app.findByProperty("text", text)).length > 0) return true;
      const treeStr = JSON.stringify(await app.getTree({ depth: 60 }));
      return treeStr.includes(JSON.stringify(text).slice(1, -1));
    };

    // The higher version first: the plain gate, confirmed; the app installed,
    // opened and rendering its 0.2.1 payload.
    await installViaPmu(app, FIXTURES.A_0_2_1, { confirm: true });
    await waitGateHidden(app, 5000);
    await app.requireObject(TILE, 60000);
    await app.waitFor(async () => {
      assertEq(manifestVersion(), "0.2.1", "installed manifest.json version");
    }, { timeout: 10000, interval: 250, description: "the installed manifest.json at 0.2.1" });
    await app.waitFor(async () => {
      if (countLines(UI_PLUGIN_INSTALLED_LOG) < 1) throw new Error(`no "${UI_PLUGIN_INSTALLED_LOG}" yet`);
    }, { timeout: 10000, interval: 250, description: "the first install's event line" }).catch(() => {});
    const installedBefore = countLines(UI_PLUGIN_INSTALLED_LOG);
    assertEq(await dockCount(), 0, "workspace.dockCount before opening the app");
    await openApp(TEXT_0_2_1, "the 0.2.1 app");
    note(`0.2.1 open and rendering ${JSON.stringify(TEXT_0_2_1)}`);

    // The lower version. Whichever dialog opens first decides: the install
    // gate showing up for a package already installed is the failure this
    // test exists to catch, so it is sampled on every turn.
    const requested = await installLocalPackage(app, store, FIXTURES.A_0_1_1);
    const openDeadline = Date.now() + 30000;
    for (;;) {
      if ((await app.evalOn(gate, "visible")) === true) {
        const { title, body } = await gateTexts(app, gate);
        throw new Error(`${INSTALL_GATE} opened for the downgrade (title=${JSON.stringify(title)} ` +
                        `body=${JSON.stringify(body)}); want ${UPGRADE_CASCADE} in downgrade mode`);
      }
      if ((await app.evalOn(cascade, "visible")) === true) break;
      if (Date.now() >= openDeadline) {
        throw new Error(`${UPGRADE_CASCADE} did not open within 30 s of installLocalPackage(0.1.1)`);
      }
      await sleep(200);
    }
    note(`upgradeCascade opened ${Date.now() - requested} ms after installLocalPackage(0.1.1)`);

    // The wording, read while the dialog is open (a closed instance keeps
    // stale text). The label is the display name once the package is
    // installed, the raw name otherwise; either is accepted and the one seen
    // is noted. The clause after the version says who signed the file (this
    // fixture: nobody). The sentence about running modules follows only when
    // a loaded DEPENDENT is named (loadedItems); A has none, so the head
    // sentence pair may stand alone.
    assertEq(await app.evalOn(cascade, "moduleName"), "test_qml_only", `${UPGRADE_CASCADE} moduleName`);
    assertEq(await app.evalOn(cascade, "upgradeModeKind"), 1, `${UPGRADE_CASCADE} upgradeModeKind (1 = downgrade)`);
    assertEq(await app.evalOn(cascade, "upgradeTargetVersion"), "0.1.1", `${UPGRADE_CASCADE} upgradeTargetVersion`);
    const { title, body, texts } = await gateTexts(app, cascade);
    if (!texts.includes("Downgrade Package?")) {
      throw new Error(`open upgradeCascade renders no "Downgrade Package?" (texts: ${JSON.stringify(texts)})`);
    }
    assertEq(title, "Downgrade Package?", "upgradeCascade title");
    const BODY_RE = /^Downgrade '(Test QML Only|test_qml_only)' to v0\.1\.1([^.]*)\. The current version will be removed first, then the new one downloaded and installed\./;
    const bodyMatch = BODY_RE.exec(body);
    if (!bodyMatch) {
      throw new Error(`upgradeCascade body ${JSON.stringify(body)} does not start ` +
                      `"Downgrade 'Test QML Only' to v0.1.1. The current version will be removed first, …"`);
    }
    note(`dialog body: ${body}`);
    note(`label rendered as ${JSON.stringify(bodyMatch[1])} (${bodyMatch[1] === "Test QML Only" ? "display name" : "raw name"})`);

    // The button says "Downgrade" — with " anyway" appended when the signer
    // check asks the user to go ahead with an unsigned package, the same
    // suffix the install gate's "Install" carries. Never "Upgrade",
    // "Reinstall" or "Install". Enabled once the signer check has run.
    const confirmButton = await app.requireObject(`${UPGRADE_CASCADE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirmButton, "enabled"), true, `${UPGRADE_CASCADE}.confirm enabled`);
    }, { timeout: 30000, interval: 300, description: "the downgrade dialog's confirm to enable" });
    const buttonText = await app.evalOn(confirmButton, "text");
    if (!/^Downgrade( anyway)?$/.test(buttonText)) {
      throw new Error(`${UPGRADE_CASCADE}.confirm reads ${JSON.stringify(buttonText)}, want "Downgrade"`);
    }
    note(`confirm button: ${JSON.stringify(buttonText)}`);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible while the downgrade dialog is open`);
    await app.send("callMethod", { objectId: confirmButton.id, method: "clicked" });
    await app.waitFor(async () => {
      assertEq(await app.evalOn(cascade, "visible"), false, `${UPGRADE_CASCADE} visible`);
    }, { timeout: 5000, interval: 100, description: "the downgrade dialog to close" });

    // The swap: within 60 s the manifest on disk says 0.1.1, with no failure
    // reported meanwhile.
    const SWAP_MS = 60000;
    const swapDeadline = Date.now() + SWAP_MS;
    for (;;) {
      const failure = await installFailureWitness(app, log);
      if (failure) throw new Error(`the downgrade was reported as failed via ${failure.via}: ${failure.text}`);
      const version = manifestVersion();
      if (version === "0.1.1") break;
      if (Date.now() >= swapDeadline) {
        throw new Error(`${manifestPath} does not say 0.1.1 within ${SWAP_MS / 1000} s of confirming ` +
                        `(version=${JSON.stringify(version)})`);
      }
      await sleep(300);
    }
    note(`manifest.json at 0.1.1 ${Date.now() - requested} ms after the request`);
    // The install half's event line (the metadata rescan follows it); a run
    // with debug logging off never logs it: bounded, not fatal.
    await app.waitFor(async () => {
      if (countLines(UI_PLUGIN_INSTALLED_LOG) <= installedBefore) throw new Error(`no new "${UI_PLUGIN_INSTALLED_LOG}" yet`);
    }, { timeout: 10000, interval: 250, description: "the downgrade's install event line" }).catch(() => {});

    // Reopen. The cascade unloads the running app for the swap, so its dock
    // is normally gone by now; one still there is closed by hand (closeDock
    // takes a string, so it goes through evaluate), as a fresh load is what
    // is being judged.
    if ((await dockCount()) > 0) {
      note(`dock still open after the swap (dockOrder=${JSON.stringify(await app.evalOn(workspace, "dockOrder"))}); closing it`);
      await app.evalOn(workspace, `closeDock(${JSON.stringify("test_qml_only")})`);
      await app.waitFor(async () => {
        assertEq(await dockCount(), 0, "workspace.dockCount");
      }, { timeout: 10000, interval: 250, description: "the 0.2.1 dock to close" });
    } else {
      note("dock unloaded by the swap");
    }
    await openApp(TEXT_0_1_1, "the 0.1.1 app");
    if (await textRendered(TEXT_0_2_1)) {
      throw new Error(`${JSON.stringify(TEXT_0_2_1)} still renders after the downgrade to 0.1.1`);
    }
    assertEq(manifestVersion(), "0.1.1", "installed manifest.json version with the app open");
    // A failure reported late is still a failure.
    const late = await installFailureWitness(app, log);
    if (late) throw new Error(`a failure was reported via ${late.via} after the downgrade: ${late.text}`);
  }));

// L6. Cancelling the upgrade gate, with the old version open. PMUI finds the
// package installed at 0.1.1, sees the file carries 0.2.1, and raises
// confirm_upgrade with mode 0 (PackageTypes/UpgradeMode: Upgrade): the shell
// draws upgradeCascade in its upgrade wording ("Upgrade Package?"). Cancel
// routes to PackageCoordinator::cancelPendingAction (OverlayDialogs.qml),
// which clears the pending slot and answers PMUI errCancelled — and nothing
// else: no unload (the dock stays), no removal (manifest.json keeps its
// version AND its mtime: PMUI removes the installed copy only once the
// answer is a yes), no second dialog of any mode afterwards (a cancellation
// is not a failure to report), and the slot is free again, so asking once
// more opens a fresh upgrade gate.
results.push(await runTest("install: cancelling the upgrade gate keeps the old version",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore");
    const gate = await app.requireObject(INSTALL_GATE);
    const cascade = await app.requireObject(UPGRADE_CASCADE);
    const installError = await app.requireObject(INSTALL_ERROR);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before any install`);
    assertEq(await app.evalOn(cascade, "visible"), false, `${UPGRADE_CASCADE} visible before any install`);
    const TILE = "sidebar.app.test_qml_only";
    const manifestPath = join(userDir, "plugins", "test_qml_only", "manifest.json");
    const TEXT_0_1_1 = "Test QML Only (test_qml_only) v0.1.1";
    const countLines = (needle) => log().split("\n").filter((l) => l.includes(needle)).length;
    const manifestVersion = () => {
      if (!existsSync(manifestPath)) return null;
      try { return JSON.parse(readFileSync(manifestPath, "utf-8")).version ?? null; }
      catch { return null; }
    };
    const workspace = await app.requireObject("workspace");
    // The evaluate anchor with `backend` in scope that survives dock churn
    // (ui-tests.mjs, waitForVisibleApp).
    const greeting = await app.requireObject("welcomePage.greeting");
    const visibleApp = () => app.evalOn(greeting, "backend.currentVisibleApp");
    const dockCount = () => app.evalOn(workspace, "dockCount");
    // The three dialogs a cancelled upgrade must not raise, by name, for the
    // watches below.
    const DIALOGS = [
      [INSTALL_GATE, gate], [UPGRADE_CASCADE, cascade], [INSTALL_ERROR, installError],
    ];
    const visibleDialogs = async () => {
      const open = [];
      for (const [name, obj] of DIALOGS) {
        if ((await app.evalOn(obj, "visible")) === true) open.push(name);
      }
      return open;
    };
    // Whether `text` renders anywhere: the inverse of expectTexts, the same
    // two probes (a whole `text` property, a substring of the tree dump).
    const textRendered = async (text) => {
      if ((await app.findByProperty("text", text)).length > 0) return true;
      const treeStr = JSON.stringify(await app.getTree({ depth: 60 }));
      return treeStr.includes(JSON.stringify(text).slice(1, -1));
    };
    // Raw installLocalPackage(0.2.1), then whichever dialog opens first
    // decides: the install gate showing up for a package already installed
    // is a failure, the upgrade gate is what is wanted. Returns the moment
    // of the request.
    const requestUpgradeGate = async (what) => {
      const requested = await installLocalPackage(app, store, FIXTURES.A_0_2_1);
      const openDeadline = Date.now() + 30000;
      for (;;) {
        if ((await app.evalOn(gate, "visible")) === true) {
          const { title, body } = await gateTexts(app, gate);
          throw new Error(`${INSTALL_GATE} opened for ${what} (title=${JSON.stringify(title)} ` +
                          `body=${JSON.stringify(body)}); want ${UPGRADE_CASCADE} in upgrade mode`);
        }
        if ((await app.evalOn(cascade, "visible")) === true) break;
        if (Date.now() >= openDeadline) {
          throw new Error(`${UPGRADE_CASCADE} did not open within 30 s of installLocalPackage(0.2.1) for ${what}`);
        }
        await sleep(200);
      }
      note(`upgradeCascade opened ${Date.now() - requested} ms after installLocalPackage(0.2.1) for ${what}`);
      // Read while open: a closed instance keeps stale text.
      assertEq(await app.evalOn(cascade, "moduleName"), "test_qml_only", `${UPGRADE_CASCADE} moduleName for ${what}`);
      assertEq(await app.evalOn(cascade, "upgradeModeKind"), 0, `${UPGRADE_CASCADE} upgradeModeKind for ${what} (0 = upgrade)`);
      assertEq(await app.evalOn(cascade, "upgradeTargetVersion"), "0.2.1", `${UPGRADE_CASCADE} upgradeTargetVersion for ${what}`);
      const { title, body, texts } = await gateTexts(app, cascade);
      if (!texts.includes("Upgrade Package?")) {
        throw new Error(`open upgradeCascade renders no "Upgrade Package?" for ${what} (texts: ${JSON.stringify(texts)})`);
      }
      assertEq(title, "Upgrade Package?", `upgradeCascade title for ${what}`);
      note(`dialog body for ${what}: ${body}`);
      return requested;
    };
    // Cancel, and the dialog is gone within 5 s.
    const cancelUpgradeGate = async (what) => {
      await app.click(`${UPGRADE_CASCADE}.cancel`);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(cascade, "visible"), false, `${UPGRADE_CASCADE} visible`);
      }, { timeout: 5000, interval: 100, description: `the upgrade dialog to close after cancelling ${what}` });
    };

    // 0.1.1 first: the plain gate, confirmed; the app installed, opened and
    // rendering its 0.1.1 payload.
    await installViaPmu(app, FIXTURES.A_0_1_1, { confirm: true });
    await waitGateHidden(app, 5000);
    await app.requireObject(TILE, 60000);
    await app.waitFor(async () => {
      assertEq(manifestVersion(), "0.1.1", "installed manifest.json version");
    }, { timeout: 10000, interval: 250, description: "the installed manifest.json at 0.1.1" });
    // The install's own event line (the metadata rescan follows it); a run
    // with debug logging off never logs it: bounded, not fatal.
    await app.waitFor(async () => {
      if (countLines(UI_PLUGIN_INSTALLED_LOG) < 1) throw new Error(`no "${UI_PLUGIN_INSTALLED_LOG}" yet`);
    }, { timeout: 10000, interval: 250, description: "the install's event line" }).catch(() => {});
    assertEq(await dockCount(), 0, "workspace.dockCount before opening the app");
    // The metadata rescans that follow an install rebuild the sidebar's
    // tiles (same name, new object), so a click whose tile was rebuilt
    // between the find and the invoke fails without firing and is made again.
    await app.waitFor(async () => { await app.click(TILE); },
      { timeout: 10000, interval: 250, description: `${TILE} to take the click` });
    const dockDeadline = Date.now() + 30000;
    for (;;) {
      const loadFailed = await app.findByObjectName(LOAD_FAILED);
      if (loadFailed && (await app.evalOn(loadFailed, "visible")) === true) {
        throw new Error(`the 0.1.1 app failed to load: ${await app.evalOn(loadFailed, "errorMessage")}`);
      }
      if ((await dockCount()) === 1) break;
      if (Date.now() >= dockDeadline) {
        throw new Error(`workspace.dockCount did not reach 1 within 30 s of clicking ${TILE} ` +
                        `(currentVisibleApp=${JSON.stringify(await visibleApp())})`);
      }
      await sleep(250);
    }
    await app.waitFor(async () => {
      assertEq(await visibleApp(), "test_qml_only", "backend.currentVisibleApp");
    }, { timeout: 10000, interval: 500, description: "the 0.1.1 app to become front-most" });
    await app.waitFor(async () => { await app.expectTexts([TEXT_0_1_1]); },
      { timeout: 20000, interval: 500, description: `the 0.1.1 app to render ${JSON.stringify(TEXT_0_1_1)}` });
    note(`0.1.1 open and rendering ${JSON.stringify(TEXT_0_1_1)}`);
    // The manifest as installed: what a cancel must leave untouched, down to
    // the mtime and the inode (a removal and re-extraction would move both).
    const before = statSync(manifestPath);
    note(`manifest.json before the upgrade request: mtime ${before.mtime.toISOString()}, inode ${before.ino}`);
    const assertManifestUntouched = async (when) => {
      assertEq(manifestVersion(), "0.1.1", `installed manifest.json version ${when}`);
      const now = statSync(manifestPath);
      if (now.mtimeMs !== before.mtimeMs || now.ino !== before.ino) {
        throw new Error(`manifest.json was rewritten ${when}: mtime ${before.mtime.toISOString()} → ` +
                        `${now.mtime.toISOString()}, inode ${before.ino} → ${now.ino}`);
      }
    };

    // The upgrade request, and the cancel.
    await requestUpgradeGate("the first request");
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible while the upgrade dialog is open`);
    await cancelUpgradeGate("the first request");

    // Nothing moved: the dock is still the one 0.1.1 app, still rendering
    // its payload; the manifest is as installed.
    assertEq(await dockCount(), 1, "workspace.dockCount after the cancel");
    assertEq(await visibleApp(), "test_qml_only", "backend.currentVisibleApp after the cancel");
    if (!(await textRendered(TEXT_0_1_1))) {
      throw new Error(`${JSON.stringify(TEXT_0_1_1)} no longer renders after cancelling the upgrade`);
    }
    await assertManifestUntouched("after the cancel");

    // And nothing follows: 10 s in which no dialog of any mode opens — the
    // install gate, the upgrade gate again, or an "Install Failed" notice
    // for a cancellation — the dock stays, and the manifest stays.
    const QUIET_MS = 10000;
    const quietEnd = Date.now() + QUIET_MS;
    while (Date.now() < quietEnd) {
      const open = await visibleDialogs();
      if (open.length > 0) {
        const details = [];
        for (const name of open) {
          const obj = DIALOGS.find(([n]) => n === name)[1];
          const { title, body } = await gateTexts(app, obj);
          details.push(`${name} (moduleName=${JSON.stringify(await app.evalOn(obj, "moduleName"))} ` +
                       `title=${JSON.stringify(title)} body=${JSON.stringify(body)})`);
        }
        throw new Error(`a dialog opened after the upgrade was cancelled: ${details.join(", ")}`);
      }
      assertEq(await dockCount(), 1, "workspace.dockCount while watching after the cancel");
      await assertManifestUntouched("while watching after the cancel");
      await sleep(400);
    }
    const failure = await installFailureWitness(app, log);
    if (failure) throw new Error(`the cancelled upgrade was reported as failed via ${failure.via}: ${failure.text}`);
    if (!(await textRendered(TEXT_0_1_1))) {
      throw new Error(`${JSON.stringify(TEXT_0_1_1)} no longer renders ${QUIET_MS / 1000} s after the cancel`);
    }
    note(`no dialog, no unload, no rewrite within ${QUIET_MS / 1000} s of the cancel`);

    // The slot was released with the answer: asking again opens a fresh
    // upgrade gate. Cancelled too, so the epilogue finds a quiet app.
    await requestUpgradeGate("the second request");
    await cancelUpgradeGate("the second request");
    assertEq(await dockCount(), 1, "workspace.dockCount after the second cancel");
    await assertManifestUntouched("after the second cancel");
    const late = await installFailureWitness(app, log);
    if (late) throw new Error(`a failure was reported via ${late.via} after the second cancel: ${late.text}`);
  }));

// L7. A package whose dependency no repository carries: fixture A declaring
// `no_such_module`. The problem must end up in front of the user, one of
// three ways, and whichever the product takes is asserted in full:
//   (a) the catalog path — AddApplicationDialog's resolution banner ("Some
//       required packages could not be resolved.") with a Required Packages
//       row for no_such_module. The Add Application dialog is the catalog's,
//       so a local file is not expected to land here.
//   (b) the local-file path — the install gate (whose body says the
//       dependencies could not be determined: there is no repository to
//       resolve a local file against) confirmed, the package installed, and
//       the dependency resolver (PackageCoordinator::refreshDependencyInfo,
//       one resolveFlatDependencies round trip per installed package) then
//       flags the tile: sidebar.app.test_qml_only carries hasMissingDeps, and
//       a click on it raises the Missing Dependencies dialog naming
//       no_such_module (UIPluginManager::loadUiModule's gate) instead of a
//       load.
//   (c) the product refuses the package before installing it: Basecamp's
//       "Install Failed" notice names it, OK closes it, and nothing is on
//       disk. The plan's gate does not list this outcome, so a run that takes
//       it reports a finding; it is still asserted as a surfaced refusal,
//       never a silent drop.
// On every branch the app is never loaded: the settings.apps row (when
// there is one) reads isLoaded false and the workspace has no dock. The
// resolver's warnings about the missing dependency are expected; a QML
// error is not (G-ERR).
const MISSING_DEPS = "confirmationDialog.missingDeps";
const RESOLUTION_BANNER = "addApplicationDialog.resolutionBanner";
const RESOLUTION_BANNER_TEXT = "Some required packages could not be resolved.";
const MISSING_DEP_NAME = "no_such_module";
// backend.settings.apps' roles (ModuleInstanceRoles in
// app/interfaces/BasecampModelRoles.h; ui-tests.mjs reads them the same way).
const UI_MODULE_ROLE = { name: "Qt.UserRole + 1", isLoaded: "Qt.UserRole + 9" };

results.push(await runTest("install: unresolvable dependency is surfaced",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore");
    const gate = await app.requireObject(INSTALL_GATE);
    const installError = await app.requireObject(INSTALL_ERROR);
    const missingDeps = await app.requireObject(MISSING_DEPS);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before any install`);
    assertEq(await app.evalOn(installError, "visible"), false, `${INSTALL_ERROR} visible before any install`);
    assertEq(await app.evalOn(missingDeps, "visible"), false, `${MISSING_DEPS} visible before any install`);
    const TILE = "sidebar.app.test_qml_only";
    const pluginDir = join(userDir, "plugins", "test_qml_only");
    const workspace = await app.requireObject("workspace");
    // The evaluate anchor with `backend` in scope (ui-tests.mjs, moduleModelRow).
    const greeting = await app.requireObject("welcomePage.greeting");
    const dockCount = () => app.evalOn(workspace, "dockCount");
    const uiModuleRow = async () => JSON.parse(await app.evalOn(greeting, `JSON.stringify((() => {
      const m = backend.settings.apps;
      for (let i = 0; i < m.rowCount(); i += 1) {
        const idx = m.index(i, 0);
        if (String(m.data(idx, ${UI_MODULE_ROLE.name})) === "test_qml_only")
          return { isLoaded: m.data(idx, ${UI_MODULE_ROLE.isLoaded}) };
      }
      return null;
    })())`));
    const visible = async (obj) => (await app.evalOn(obj, "visible")) === true;
    // The banner belongs to the Add Application dialog, which is in the tree
    // only while that dialog is open: absent reads as not shown.
    const bannerShown = async () => {
      const banner = await app.findByObjectName(RESOLUTION_BANNER);
      return banner !== null && (await visible(banner));
    };
    // The tile, with its marker read in the same breath: the metadata
    // rescans rebuild the launcher's tiles (same name, new object), so a
    // tile found and then read may be gone in between — that reads as "not
    // yet", never as a failure.
    const tileState = async () => {
      const tile = await app.findByObjectName(TILE);
      if (!tile) return null;
      try {
        return {
          tile,
          hasMissingDeps: await app.evalOn(tile, "hasMissingDeps"),
          depBlockKind: await app.evalOn(tile, "depBlockKind"),
          loaded: await app.evalOn(tile, "loaded"),
        };
      } catch {
        return null;
      }
    };

    // The request, and whichever dialog surfaces first within 30 s.
    const requested = await installLocalPackage(app, store, FIXTURES.A_0_1_1_NO_SUCH_DEP);
    let first = null;
    const openDeadline = Date.now() + 30000;
    for (;;) {
      if (await visible(gate)) { first = "gate"; break; }
      if (await visible(installError)) { first = "error"; break; }
      if (Date.now() >= openDeadline) {
        throw new Error(`neither ${INSTALL_GATE} nor ${INSTALL_ERROR} opened within 30 s of ` +
                        `installLocalPackage (a package with an unresolvable dependency went unanswered)`);
      }
      await sleep(200);
    }
    note(`${first === "gate" ? INSTALL_GATE : INSTALL_ERROR} opened ${Date.now() - requested} ms after the request`);

    if (first === "gate") {
      // Read while open: a closed instance keeps stale text. The body leads
      // with the package and the version; whether it admits the dependencies
      // could not be determined is noted, as that is the sentence that tells
      // the user something unseen may follow.
      assertEq(await app.evalOn(gate, "moduleName"), "test_qml_only", `${INSTALL_GATE} moduleName`);
      const { title, body } = await gateTexts(app, gate);
      assertEq(title, "Install Package?", "install gate title");
      if (!/^Install '(Test QML Only|test_qml_only)' v0\.1\.1\b/.test(body)) {
        throw new Error(`install gate body ${JSON.stringify(body)} does not start "Install 'test_qml_only' v0.1.1"`);
      }
      note(`gate body: ${body}`);
      note(body.includes("could not be determined")
        ? "the gate says the dependencies could not be determined"
        : "the gate does NOT say the dependencies could not be determined");
      const confirmButton = await app.requireObject(`${INSTALL_GATE}.confirm`);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(confirmButton, "enabled"), true, `${INSTALL_GATE}.confirm enabled`);
      }, { timeout: 30000, interval: 300, description: "the install gate's confirm to enable" });
      await app.send("callMethod", { objectId: confirmButton.id, method: "clicked" });
      await waitGateHidden(app, 5000);
    }

    // Dependency resolution: up to 30 s for the first of the three witnesses.
    // The flagged tile is what the local-file path produces; the banner is
    // the catalog's; an "Install Failed" notice is the refusal.
    let outcome = null;
    const resolveDeadline = Date.now() + 30000;
    for (;;) {
      const tile = await tileState();
      if (tile && tile.hasMissingDeps === true) { outcome = "tile"; break; }
      if (await bannerShown()) { outcome = "banner"; break; }
      if (await visible(installError)) { outcome = "error"; break; }
      if (Date.now() >= resolveDeadline) {
        throw new Error(`30 s after the ${first === "gate" ? "gate was confirmed" : "request"}: no ` +
                        `${TILE} with hasMissingDeps, no ${RESOLUTION_BANNER}, no ${INSTALL_ERROR} ` +
                        `(tile: ${tile ? JSON.stringify({ hasMissingDeps: tile.hasMissingDeps, loaded: tile.loaded }) : "absent"}, ` +
                        `plugins/test_qml_only ${existsSync(pluginDir) ? "exists" : "absent"}): ` +
                        "the unresolvable dependency was dropped silently");
      }
      await sleep(300);
    }
    note(`surfaced as ${outcome} ${Date.now() - requested} ms after the request`);

    if (outcome === "banner") {
      // (a) The catalog's banner — not expected for a local file, but a
      // product that routes there must then name the package it could not
      // resolve.
      const banner = await app.findByObjectName(RESOLUTION_BANNER);
      const text = await app.evalOn(banner, "text");
      if (typeof text !== "string" || !text.startsWith(RESOLUTION_BANNER_TEXT)) {
        throw new Error(`${RESOLUTION_BANNER} reads ${JSON.stringify(text)}, want it to start ` +
                        `${JSON.stringify(RESOLUTION_BANNER_TEXT)}`);
      }
      note(`banner: ${text}`);
      const row = await app.findByObjectName(`packageRow.name.${MISSING_DEP_NAME}`);
      if (!row) throw new Error(`no Required Packages row (packageRow.name.${MISSING_DEP_NAME}) under the banner`);
      assertEq(await visible(installError), false, `${INSTALL_ERROR} visible alongside the banner`);
      const tile = await tileState();
      if (tile && tile.hasMissingDeps === true) {
        throw new Error(`${TILE} is flagged hasMissingDeps as well as the banner: two outcomes, want exactly one`);
      }
      note("outcome (a): the catalog resolution banner — not the local-file path the plan expects");
    } else if (outcome === "tile") {
      // (b) The flagged tile. A click on it opens the Missing Dependencies
      // dialog naming no_such_module and loads nothing. The tile may be
      // rebuilt by a rescan between the find and the click: made again.
      const flagged = await app.waitFor(async () => {
        const t = await tileState();
        if (!t) throw new Error(`${TILE} not in the QML tree`);
        return t;
      }, { timeout: 5000, interval: 250, description: `${TILE} to settle after the rescan` });
      note(`tile flagged: hasMissingDeps=${flagged.hasMissingDeps} depBlockKind=${JSON.stringify(flagged.depBlockKind)} loaded=${flagged.loaded}`);
      assertEq(flagged.loaded, false, `${TILE} loaded while flagged`);
      if (!existsSync(join(pluginDir, "manifest.json"))) {
        throw new Error(`${pluginDir}/manifest.json missing although ${TILE} is flagged`);
      }
      await app.waitFor(async () => { await app.click(TILE); },
        { timeout: 10000, interval: 250, description: `${TILE} to take the click` });
      await app.waitFor(async () => {
        assertEq(await visible(missingDeps), true, `${MISSING_DEPS} visible`);
      }, { timeout: 10000, interval: 200, description: "the Missing Dependencies dialog to open" });
      // Read while open. The items are blocker maps ({ name, kind, detail });
      // the rows render as "• <name>" and the body says what the set is.
      assertEq(await app.evalOn(missingDeps, "moduleName"), "test_qml_only", `${MISSING_DEPS} moduleName`);
      const items = JSON.parse(await app.evalOn(missingDeps, "JSON.stringify(items)"));
      const names = items.map((it) => (typeof it === "string" ? it : (it && it.name) || ""));
      if (!names.includes(MISSING_DEP_NAME)) {
        throw new Error(`${MISSING_DEPS} items ${JSON.stringify(items)} do not name ${MISSING_DEP_NAME}`);
      }
      const summary = await app.evalOn(missingDeps, "blockSummary");
      const { title, body, texts } = await gateTexts(app, missingDeps);
      note(`dialog: title=${JSON.stringify(title)} blockSummary=${JSON.stringify(summary)} body=${JSON.stringify(body)}`);
      assertEq(title, "Missing Dependencies", `${MISSING_DEPS} title`);
      if (!/^'(Test QML Only|test_qml_only)' cannot be loaded because the following modules are not installed:$/.test(body)) {
        throw new Error(`${MISSING_DEPS} body ${JSON.stringify(body)} does not read ` +
                        `"'Test QML Only' cannot be loaded because the following modules are not installed:"`);
      }
      // The row as rendered: in the dialog's own subtree, or — the list's
      // delegates may sit under a view item the walk does not descend into —
      // anywhere in the scene (this dialog is open for the first time, so no
      // stale copy of the row can stand in).
      if (!texts.some((t) => t.startsWith(`• ${MISSING_DEP_NAME}`))) {
        await app.expectTexts([`• ${MISSING_DEP_NAME}`]).catch((e) => {
          throw new Error(`${MISSING_DEPS} renders no "• ${MISSING_DEP_NAME}" row (${e.message}; ` +
                          `dialog texts: ${JSON.stringify(texts)})`);
        });
      }
      // OK closes it, and the click loaded nothing.
      await app.click(`${MISSING_DEPS}.confirm`);
      await app.waitFor(async () => {
        assertEq(await visible(missingDeps), false, `${MISSING_DEPS} visible`);
      }, { timeout: 5000, interval: 100, description: "the Missing Dependencies dialog to close" });
      const after = await app.waitFor(async () => {
        const t = await tileState();
        if (!t) throw new Error(`${TILE} not in the QML tree`);
        return t;
      }, { timeout: 5000, interval: 250, description: `${TILE} after the dialog` });
      assertEq(after.hasMissingDeps, true, `${TILE} hasMissingDeps after the dialog`);
      assertEq(after.loaded, false, `${TILE} loaded after the dialog`);
      // Exactly one outcome: no refusal notice, no catalog banner.
      assertEq(await visible(installError), false, `${INSTALL_ERROR} visible alongside the flagged tile`);
      assertEq(await bannerShown(), false, `${RESOLUTION_BANNER} visible alongside the flagged tile`);
      const failure = await installFailureWitness(app, log);
      if (failure) throw new Error(`the install was reported as failed via ${failure.via} although the package is installed and flagged: ${failure.text}`);
      note("outcome (b): installed, tile flagged, Missing Dependencies dialog names no_such_module");
    } else {
      // (c) Refused before anything installed. The plan does not list this
      // outcome: asserted as a refusal the user can see, and reported.
      const name = await app.evalOn(installError, "moduleName");
      const message = await app.evalOn(installError, "errorMessage");
      const { title, body } = await gateTexts(app, installError);
      note(`Install Failed notice: moduleName=${JSON.stringify(name)} title=${JSON.stringify(title)} ` +
           `body=${JSON.stringify(body)} errorMessage=${JSON.stringify(message)}`);
      assertEq(title, "Install Failed", `${INSTALL_ERROR} title`);
      const named = [name, body, message].some((s) => typeof s === "string" && /test_qml_only|Test QML Only/.test(s));
      if (!named) {
        throw new Error(`${INSTALL_ERROR} does not name the package: moduleName=${JSON.stringify(name)} ` +
                        `body=${JSON.stringify(body)} errorMessage=${JSON.stringify(message)}`);
      }
      if (typeof message !== "string" || !message.includes(MISSING_DEP_NAME)) {
        throw new Error(`${INSTALL_ERROR} does not surface the unresolved dependency ${MISSING_DEP_NAME}: ${JSON.stringify(message)}`);
      }
      await dismissInstallError(app);
      // Nothing installed: no tile within 5 s, no directory, no row.
      await expectAbsent(app, TILE, 5000);
      if (existsSync(pluginDir)) throw new Error(`${pluginDir} exists after the package was refused`);
      assertEq(await bannerShown(), false, `${RESOLUTION_BANNER} visible alongside the refusal`);
      note("outcome (c): refused before installing — an outcome the plan's gate does not list (finding)");
    }

    // On every branch: the app is not loaded and nothing is docked.
    const row = await uiModuleRow();
    if (outcome === "error") {
      if (row !== null) throw new Error(`backend.settings.apps has a test_qml_only row after the refusal: ${JSON.stringify(row)}`);
    } else {
      if (row === null) throw new Error("test_qml_only not in backend.settings.apps");
      assertEq(row.isLoaded, false, "settings.apps isLoaded for test_qml_only");
    }
    assertEq(await dockCount(), 0, "workspace.dockCount");
    const loadFailed = await app.findByObjectName(LOAD_FAILED);
    if (loadFailed && (await visible(loadFailed))) {
      throw new Error(`a load was attempted and failed: ${await app.evalOn(loadFailed, "errorMessage")}`);
    }
  }));

// L8. A name Logos's catalogue holds installs only if Logos signed it.
// package_downloader learns the names from that catalogue and keeps them with
// its repositories (its instance's repositories.json, `logosNames`); they are
// seeded there, and LOGOS_RESERVE_CATALOG_NAMES=1 holds this dev build to
// them. The unsigned fixture takes such a name: the gate says why, can't be
// confirmed, and nothing installs.
const holdingLogosNames = (names) => (userDir) => {
  const instance = join(userDir, "module_data", "package_downloader", "seeded");
  mkdirSync(instance, { recursive: true });
  writeFileSync(join(instance, "repositories.json"), JSON.stringify({ logosNames: names }));
};
const OFFICIAL_CLAUSE = "which uses the name of a Logos package but isn't signed by Logos";
const LOGOS_CATALOG_URL =
  "https://raw.githubusercontent.com/logos-co/logos-modules-release/refs/heads/main/logos-repo.json";
// Logos's catalogue out of reach, wherever this runs; the local repository not.
const LOGOS_CATALOG_UNREACHABLE = {
  https_proxy: "http://127.0.0.1:9", HTTPS_PROXY: "http://127.0.0.1:9",
  no_proxy: "127.0.0.1,localhost", NO_PROXY: "127.0.0.1,localhost",
};

// The local file's gate, until it has judged the file: says `clause` (or,
// with `absent`, doesn't) and offers Install or not.
async function localGateSays(app, { clause, absent = false, installEnabled, note }) {
  await openPackageManager(app);
  await installViaPmu(app, FIXTURES.A_0_1_1, {
    confirm: false,
    whileOpen: async (open) => {
      const install = await app.requireObject(`${INSTALL_GATE}.confirm`);
      await app.waitFor(async () => {
        const { body } = await gateTexts(app, open);
        if (body.includes(clause) === absent) throw new Error(`gate body ${JSON.stringify(body)}`);
        assertEq(await app.evalOn(install, "enabled"), installEnabled, "the gate's Install");
      }, { timeout: 60000, interval: 300, description: "the gate's trust check" });
      if (note) note(`gate body: ${(await gateTexts(app, open)).body}`);
    },
  });
  await waitGateHidden(app, 5000);
}

results.push(await runTest("trust: a name in Logos's catalogue installs only if Logos signed it",
  async ({ app, userDir, note }) => {
    await localGateSays(app, { clause: OFFICIAL_CLAUSE, installEnabled: false, note });
    if (existsSync(join(userDir, "plugins", "test_qml_only")))
      throw new Error("test_qml_only was installed");
  }, { env: { LOGOS_RESERVE_CATALOG_NAMES: "1" }, seed: holdingLogosNames(["test_qml_only"]) }));

// L9. A build its developer made (this dev build, as built) installs under
// those names whoever signed them: the same file asks only as any unsigned
// package does.
results.push(await runTest("trust: a build its developer made installs under Logos's names",
  async ({ app }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    if (await app.evalOn(greeting, "backend.settings.reservesCatalogNames") !== false)
      return skipTest("a build Logos publishes reserves the names");
    await localGateSays(app, { clause: OFFICIAL_CLAUSE, absent: true, installEnabled: true });
  }, { env: { LOGOS_RESERVE_CATALOG_NAMES: "" }, seed: holdingLogosNames(["test_qml_only"]) }));

// L10. Until package_downloader has read Logos's catalogue, no name is held:
// with the catalogue out of reach and none saved, the read fails and a
// package Logos didn't sign asks as any unsigned one does.
results.push(await runTest("trust: until Logos's catalogue has been read, no name is held",
  async ({ app, note }) => {
    await localGateSays(app, { clause: OFFICIAL_CLAUSE, absent: true, installEnabled: true, note });
  }, { env: { LOGOS_RESERVE_CATALOG_NAMES: "1", ...LOGOS_CATALOG_UNREACHABLE } }));

// L11. Nothing reads the catalogue before onboarding has chosen where
// downloads come from: a file installed before then is judged at once, by no
// names, not left checking forever.
results.push(await runTest("trust: before onboarding, a package is judged at once",
  async ({ app, note }) => {
    await app.requireObject("onboardingView", FIRST_RUN_WAIT_MS);
    await localGateSays(app, { clause: OFFICIAL_CLAUSE, absent: true, installEnabled: true, note });
  }, { env: { LOGOS_RESERVE_CATALOG_NAMES: "1" }, keepOnboarding: true }));

// L12. Names package_downloader holds stay Logos's with Logos's catalogue
// turned off: turning it off goes ahead though its names can't be read
// first, and the package is still refused.
results.push(await runTest("trust: with Logos's catalogue off, the names held stay Logos's",
  async ({ app, userDir, note }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, "backend.settings.refreshRepositories()");
    await app.evalOn(greeting, `backend.settings.setRepositoryEnabled(${JSON.stringify(LOGOS_CATALOG_URL)}, false)`);
    await app.waitFor(async () => {
      const off = await app.evalOn(greeting, `backend.settings.repositories.some(r =>
        r.url === ${JSON.stringify(LOGOS_CATALOG_URL)} && r.enabled === false)`);
      assertEq(off, true, "Logos's catalogue off");
    }, { timeout: 30000, interval: 300, description: "Logos's catalogue to be off" });
    await localGateSays(app, { clause: OFFICIAL_CLAUSE, installEnabled: false, note });
    if (existsSync(join(userDir, "plugins", "test_qml_only")))
      throw new Error("test_qml_only was installed");
  }, { env: { LOGOS_RESERVE_CATALOG_NAMES: "1", ...LOGOS_CATALOG_UNREACHABLE },
       seed: holdingLogosNames(["test_qml_only"]) }));

// A click on an app that isn't installed shows its details beside the list;
// their Install asks Basecamp. The panel's button is there, hidden, before the
// details come: wait until it offers Install.
//
// With `name`, the app whose tile was clicked, it also waits until the details
// are that app's: they list its own package row. After another app's install
// the details can still be that app's, their action not yet past "Install",
// and a click then asks for that app again.
async function clickDetailsInstall(app, name) {
  const install = await app.requireObject("appManager.details.action", 30000);
  await app.waitFor(async () => {
    if (name) {
      const row = await app.findByObjectName(`appManager.details.package.${name}`);
      assertEq(row ? await app.evalOn(row, "visible") : false, true, `the details' row for ${name}`);
    }
    assertEq(await app.evalOn(install, "visible && enabled ? text : ''"), "Install",
             "the details' Install");
  }, { timeout: 30000, interval: 300,
       description: name ? `${name}'s details to offer Install` : "the app's details to offer Install" });
  await app.send("callMethod", { objectId: install.id, method: "clicked" });
}

// Picks `version` in a details row's version picker (`row`, its
// appManager.details.package.* object), as the person does: by its place in
// the list it shows. What the pick sends is App Manager's to say.
async function pickVersion(app, row, version) {
  const picked = await app.evalOn(row, `(() => {
    const find = (node) => {
      if (!node) return null;
      if (node.objectName === "packageRow.versionPicker") return node;
      const kids = node.children;
      for (let i = 0; kids && i < kids.length; i += 1) {
        const found = find(kids[i]);
        if (found) return found;
      }
      return null;
    };
    let picker = null;
    for (let i = 0; !picker && i < children.length; i += 1) picker = find(children[i]);
    const index = picker ? Array.from(picker.model).indexOf(${JSON.stringify(version)}) : -1;
    if (index < 0) return false;
    picker.activated(index);
    return true;
  })()`);
  if (picked !== true) throw new Error(`the row's version picker has no ${version}`);
}

// B2. The first install from App Manager, end to end: its backend asks
// Basecamp (basecamp.packages.confirm_install, through intents_module), the
// gate names App Manager as the asker, and on Install the backend downloads
// exactly the approved release from the repository and installs it. Then the
// way back: App Manager asks to uninstall it (confirm_uninstall), Basecamp
// plans the app's removal, and the backend removes what the answer names.
let repo = null;
try {
  repo = await serveRepository(mkdtempSync(join(tmpdir(), "basecamp-lifecycle-repo-")),
                               [FIXTURES.A_0_1_1]);
} catch (e) {
  repo = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("install and uninstall: App Manager asks, Basecamp's gate approves, App Manager does it",
  async ({ app, userDir, note }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    // A click shows what installing it brings; Install there asks Basecamp.
    const tile = await app.requireObject("appManager.app.test_qml_only", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app);

    const gate = await app.requireObject(INSTALL_GATE);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
    }, { timeout: 30000, interval: 300, description: "the install gate to open" });
    assertEq(await app.evalOn(gate, "requesterName"), "app_manager_ui", "the gate's requester");
    const { title, body } = await gateTexts(app, gate);
    assertEq(title, "Install App?", "the gate's title, in App Manager's words");
    note(`gate body: ${body}`);

    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
    await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
    await waitGateHidden(app, 5000);

    await app.requireObject("sidebar.app.test_qml_only", 60000);
    if (!existsSync(join(userDir, "plugins", "test_qml_only")))
      throw new Error("test_qml_only is not in the user's plugins after the install");
    await app.waitFor(async () => {
      const installed = await app.findByObjectName("appManager.app.test_qml_only");
      assertEq(installed && await app.evalOn(installed, "appData.isInstalled"), true,
               "App Manager's tile installed");
    }, { timeout: 30000, interval: 500, description: "App Manager's tile to say installed" });

    const installedTile = await app.requireObject("appManager.app.test_qml_only");
    await app.evalOn(installedTile, "detailsRequested(appData.name, appData.repositoryUrl)");
    const uninstall = await app.requireObject("appManager.details.uninstall", 30000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(uninstall, "visible"), true, "the details page's Uninstall");
    }, { timeout: 30000, interval: 300, description: "the details page to offer Uninstall" });
    await app.send("callMethod", { objectId: uninstall.id, method: "clicked" });

    const dialog = await app.requireObject("uninstallDialog");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(dialog, "visible"), true, "uninstallDialog visible");
      assertEq(await app.evalOn(dialog, "plan.loading === true"), false, "the plan, read");
    }, { timeout: 30000, interval: 300, description: "the uninstall confirmation to open" });
    assertEq(await app.evalOn(dialog, "plan.kind"), "app", "the plan removes an app");
    assertEq(await app.evalOn(dialog, "plan.requester"), "app_manager_ui", "the uninstall's requester");
    assertEq(await app.evalOn(dialog, "JSON.stringify(plan.batch)"), JSON.stringify(["test_qml_only"]),
             "what it removes");
    const remove = await app.requireObject("uninstallDialog.confirmButton");
    await app.send("callMethod", { objectId: remove.id, method: "clicked" });

    await app.waitFor(async () => {
      if (existsSync(join(userDir, "plugins", "test_qml_only")))
        throw new Error("test_qml_only is still in the user's plugins");
      if (await app.findByObjectName("sidebar.app.test_qml_only"))
        throw new Error("test_qml_only is still in the sidebar");
    }, { timeout: 60000, interval: 500, description: "test_qml_only to be removed" });
  }, repo.skip ? { skip: repo.skip } : { env: repo.env }));

// L13. From a catalogue too, and as App Manager asks: a name in Logos's
// catalogue (seeded, as in L8) installs from another one only if Logos
// signed it. App Manager's details say so first: Basecamp tells its backend
// it holds the names (BASECAMP_RESERVES_LOGOS_NAMES), which it reads from
// package_downloader too.
const OFFICIAL_LINE = "Uses the name of a Logos package but isn't signed by Logos";
results.push(await runTest("trust: another catalogue's package under a name in Logos's installs only if Logos signed it",
  async ({ app, userDir, note }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    const tile = await app.requireObject("appManager.app.test_qml_only", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await app.requireObject("trust.lineWords"), "text"), OFFICIAL_LINE,
               "App Manager's signer line");
    }, { timeout: 30000, interval: 300, description: "App Manager's details to say the name is Logos's" });
    await clickDetailsInstall(app);

    const gate = await app.requireObject(INSTALL_GATE);
    const install = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
      const { body } = await gateTexts(app, gate);
      if (!body.includes(OFFICIAL_CLAUSE)) throw new Error(`gate body ${JSON.stringify(body)}`);
      assertEq(await app.evalOn(install, "enabled"), false, "the gate's Install");
    }, { timeout: 30000, interval: 300, description: "the gate to say the name is Logos's" });
    note(`gate body: ${(await gateTexts(app, gate)).body}`);
    const cancel = await app.requireObject(`${INSTALL_GATE}.cancel`);
    await app.send("callMethod", { objectId: cancel.id, method: "clicked" });
    await waitGateHidden(app, 5000);
    if (existsSync(join(userDir, "plugins", "test_qml_only")))
      throw new Error("test_qml_only was installed");
  }, repo.skip ? { skip: repo.skip }
               : { env: { ...repo.env, LOGOS_RESERVE_CATALOG_NAMES: "1" },
                   seed: holdingLogosNames(["test_qml_only"]) }));

// L14. A build its developer made holds none of them (L9), and tells App
// Manager none: its details say what they say of any unsigned package, and
// the gate lets it install.
const UNSIGNED_LINE = "Not signed: nobody vouches for it";
results.push(await runTest("trust: App Manager in a build its developer made doesn't hold Logos's names",
  async ({ app, userDir, note }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    if (await app.evalOn(greeting, "backend.settings.reservesCatalogNames") !== false)
      return skipTest("a build Logos publishes reserves the names");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    const tile = await app.requireObject("appManager.app.test_qml_only", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await app.requireObject("trust.lineWords"), "text"), UNSIGNED_LINE,
               "App Manager's signer line");
    }, { timeout: 30000, interval: 300, description: "App Manager's details to say it isn't signed" });
    await clickDetailsInstall(app);

    const gate = await app.requireObject(INSTALL_GATE);
    const install = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
      assertEq(await app.evalOn(install, "enabled"), true, "the gate's Install");
    }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
    const { body } = await gateTexts(app, gate);
    if (body.includes(OFFICIAL_CLAUSE)) throw new Error(`gate body ${JSON.stringify(body)}`);
    note(`gate body: ${body}`);
    const cancel = await app.requireObject(`${INSTALL_GATE}.cancel`);
    await app.send("callMethod", { objectId: cancel.id, method: "clicked" });
    await waitGateHidden(app, 5000);
    if (existsSync(join(userDir, "plugins", "test_qml_only")))
      throw new Error("test_qml_only was installed");
  }, repo.skip ? { skip: repo.skip }
               : { env: { ...repo.env, LOGOS_RESERVE_CATALOG_NAMES: "" },
                   seed: holdingLogosNames(["test_qml_only"]) }));
if (repo.close) await repo.close();

// L16. The plan's number (L15 sits further down, among the App Manager
// tests). The first 200 bytes of a valid package: not an archive any more, so
// there is no manifest to name it by and the notice names the file. It is
// refused with the package manager's reason and no install gate, nothing of
// it reaches the disk, and the valid package installs right afterwards: the
// refusal left no pending slot behind.
results.push(await runTest("install: truncated .lgx is rejected",
  async ({ app, userDir, log, note }) => {
    await expectLocalInstallRejected(app, TRUNC_LGX, "trunc.lgx",
                                     { userDir, log, note, absent: ["test_qml_only"] });
    await installViaPmu(app, FIXTURES.A_0_1_1, { confirm: true });
    await app.requireObject("sidebar.app.test_qml_only", 60000);
  }));

// L17. A sound archive that carries fixture A's payload and no manifest.json:
// nothing in it says what package it is, so the notice names the file. As
// L16: refused with the package manager's reason and no install gate, nothing
// of the payload reaches the disk, and the valid package installs right
// afterwards.
results.push(await runTest("install: .lgx without manifest.json",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    await expectLocalInstallRejected(app, NO_MANIFEST_LGX, "no_manifest.lgx",
                                     { userDir, log, note, absent: ["test_qml_only"] });
    await installViaPmu(app, FIXTURES.A_0_1_1, { confirm: true });
    await app.requireObject("sidebar.app.test_qml_only", 60000);
  }));

// L18. Fixture A's package, sound but for its manifest. One with no `name`
// is nobody's package: refused as L16's file is, and an install gate for it
// fails the test. One with `"version": ""` is expected to be refused the same
// way; should the product ask about it instead, its gate must name the
// package and render no version at all (no `''`, no bare `v.`), and is
// cancelled with nothing installed: that outcome is noted as a finding
// against the plan, which expects the notice. The notice may name the file
// or, where the manifest could be read, the package. The valid package
// installs right afterwards.
results.push(await runTest("install: manifest with invalid/missing version or name",
  async ({ app, userDir, log, note }) => {
    await openPackageManager(app);
    for (const [fixture, fault] of [[EMPTY_VERSION_LGX, "an empty version"], [NO_NAME_LGX, "no name"]]) {
      note(`${fixture.file} (${fault}) was built with ${fixture.built}` +
           (fixture.why ? ` (lgx add: ${fixture.why})` : ""));
    }

    const reason = await expectLocalInstallRejected(app, EMPTY_VERSION_LGX.file,
      ["empty_version.lgx", "test_qml_only"],
      { userDir, log, note, absent: ["test_qml_only", "empty_version"],
        ifGate: async (gate) => {
          const { body } = await gateTexts(app, gate);
          note("FINDING: empty_version.lgx opened an install gate, not the Install Failed notice: " +
               JSON.stringify(body));
          if (!body.startsWith("Install '")) {
            throw new Error(`${INSTALL_GATE} body does not read "Install '<name>'…": ${JSON.stringify(body)}`);
          }
          if (body.includes("''") || /(?<![A-Za-z0-9])v\./.test(body)) {
            throw new Error(`${INSTALL_GATE} renders an empty name or an empty version: ${JSON.stringify(body)}`);
          }
          await app.click(`${INSTALL_GATE}.cancel`);
          await waitGateHidden(app, 5000);
          const notice = await app.requireObject(INSTALL_ERROR);
          assertEq(await app.evalOn(notice, "visible"), false, `${INSTALL_ERROR} visible after Cancel`);
        } });
    note(reason === null ? "empty_version.lgx: install gate, cancelled, nothing installed"
                         : `empty_version.lgx: refused, ${JSON.stringify(reason)}`);

    const noName = await expectLocalInstallRejected(app, NO_NAME_LGX.file,
      ["no_name.lgx", "test_qml_only"],
      { userDir, log, note, absent: ["test_qml_only", "no_name"] });
    note(`no_name.lgx: refused, ${JSON.stringify(noName)}`);

    await installViaPmu(app, FIXTURES.A_0_1_1, { confirm: true });
    await app.requireObject("sidebar.app.test_qml_only", 60000);
  }));

// L19. A ui_qml package whose manifest is sound and names Main.qml as its
// view, and whose payload ships no Main.qml. Expected: it installs through
// the gate like any unsigned package, and opening it says so: the Couldn't
// Load App notice names the app and carries the loader's error, no dock
// opens, OK closes the notice, and the shell still navigates. What the
// product does with the file is known only from a run, so the test reads the
// open gate (title, body, every text, Install's text and state, the trust
// verdict) and asserts the answer the product gave, each of the others noted
// as a finding against the plan:
//  - Install enables within 30 s: the expected path above;
//  - Install stays disabled and the trust check has ended with "blocked" and
//    words that say why: held at the gate. Cancelled, nothing installed;
//  - the Install Failed notice, instead of the gate or after Install: refused
//    with a reason, nothing installed.
// Anything else fails: a gate that never lets Install through and doesn't say
// why, an install that completes with no tile, a dock, no notice, a crash.
// Navigation is checked as B24 opens Settings: the section button, then
// Package Repositories and its Refresh button.
const NO_VIEW_APP = "no_view_app";
results.push(await runTest("install: ui_qml package with no view file fails to load visibly",
  async ({ app, userDir, log, note }) => {
    const TILE = `sidebar.app.${NO_VIEW_APP}`;
    note(`${NO_VIEW_LGX.file} was built with ${NO_VIEW_LGX.built}` +
         (NO_VIEW_LGX.why ? ` (lgx add: ${NO_VIEW_LGX.why})` : ""));
    const settingsOpens = async () => {
      await app.click("Settings", sidebarSection);
      await app.requireObject("settingsPage.view", 10000);
      await app.waitFor(async () => { await app.click("Package Repositories", { exact: true, type: "LogosItemDelegate" }); },
        { timeout: 10000, interval: 500, description: "the Settings sections" });
      await app.requireObject("repositories.refreshButton", 10000);
    };
    const nothingInstalled = async () => {
      await expectAbsent(app, TILE, 2000);
      const pluginsDir = join(userDir, "plugins");
      const left = existsSync(pluginsDir)
        ? readdirSync(pluginsDir).filter((entry) => entry.startsWith(NO_VIEW_APP)) : [];
      if (left.length > 0) throw new Error(`${pluginsDir} has ${JSON.stringify(left)} though nothing was installed`);
    };
    // The lines G-ERR left out for this test (runTest's expectedQmlError).
    const noteExemptLines = () => {
      const exempt = scanForQmlErrors(log()).filter((line) => line.includes(NO_VIEW_APP));
      note(exempt.length > 0 ? `G-ERR left out ${exempt.length} line(s) naming ${NO_VIEW_APP}: ${JSON.stringify(exempt)}`
                             : `the app printed no QML error naming ${NO_VIEW_APP}`);
    };

    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore");
    const gate = await app.requireObject(INSTALL_GATE);
    const installError = await app.requireObject(INSTALL_ERROR);
    assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible before the request`);
    assertEq(await app.evalOn(installError, "visible"), false, `${INSTALL_ERROR} visible before the request`);

    // The raw request, then whichever opens first.
    const requested = await installLocalPackage(app, store, NO_VIEW_LGX.file);
    for (;;) {
      if ((await app.evalOn(gate, "visible")) === true) break;
      if ((await app.evalOn(installError, "visible")) === true) {
        // Refused before any gate. The shape of that refusal is
        // expectLocalInstallRejected's to assert, on a request of its own.
        const message = await app.evalOn(installError, "errorMessage");
        note(`FINDING: ${NO_VIEW_APP}.lgx was refused with the Install Failed notice and no install gate: ` +
             JSON.stringify(message));
        await dismissInstallError(app);
        await expectLocalInstallRejected(app, NO_VIEW_LGX.file, [`${NO_VIEW_APP}.lgx`, NO_VIEW_APP],
                                         { userDir, log, note, absent: [NO_VIEW_APP] });
        await settingsOpens();
        return;
      }
      if (Date.now() - requested >= 30000) {
        const report = await pmuiErrorReport(app, log);
        throw new Error(`neither ${INSTALL_GATE} nor ${INSTALL_ERROR} opened within 30 s of installLocalPackage (` +
                        (report && report.text ? `reported via ${report.via}: ${report.text}` : "nothing was reported") + ")");
      }
      await sleep(200);
    }
    note(`gate opened ${Date.now() - requested} ms after installLocalPackage`);

    // What the open gate says: read while it is open, as a closed instance
    // keeps stale text. `trust` is what PackageCoordinator::installTrustUpdated
    // handed it: {pending} while checking, then the verdict (blocked,
    // needsPrompt, packages); Install is off while it is pending or blocked.
    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    const gateState = async () => {
      const { title, body, texts } = await gateTexts(app, gate);
      const more = JSON.parse(await app.evalOn(gate, `JSON.stringify({
        trust: typeof trust === "object" && trust ? trust : null,
        resolutionPending: typeof resolutionPending === "boolean" ? resolutionPending : null,
        depChangesResolved: typeof depChangesResolved === "boolean" ? depChangesResolved : null,
        changeErrors: (typeof depChanges === "object" && depChanges ? Array.from(depChanges) : [])
          .filter((c) => c && c.error).map((c) => String(c.name) + ": " + String(c.error)),
      })`));
      return {
        title, body, texts,
        confirmText: await app.evalOn(confirm, "text"),
        confirmEnabled: await app.evalOn(confirm, "enabled"),
        ...more,
      };
    };
    let state = await gateState();
    note(`gate on opening: ${JSON.stringify(state)}`);
    const checkDeadline = Date.now() + 30000;
    while (state.confirmEnabled !== true && Date.now() < checkDeadline) {
      await sleep(300);
      state = await gateState();
    }
    note(`gate after the trust check (${state.confirmEnabled === true ? "Install enabled" : "Install still disabled after 30 s"}): ` +
         JSON.stringify(state));
    assertEq(state.title, "Install Package?", `${INSTALL_GATE} title`);
    if (!state.body.startsWith(`Install '`) || !/no_view_app|No View App/.test(state.body)) {
      throw new Error(`${INSTALL_GATE} body does not name the package: ${JSON.stringify(state.body)}`);
    }

    if (state.confirmEnabled !== true) {
      // Held at the gate only if the check ended, the verdict is "blocked",
      // and the gate's words say why. A check that never ends, or an Install
      // that is off for a reason the gate does not give, is a failure.
      const words = state.texts.filter((t) => t && t !== state.title).join(" | ");
      const SAYS_WHY = /damaged|wrongly signed|signature doesn't hold|can't be installed|cannot be installed|couldn't be checked|couldn't check|comes with Basecamp|Logos package|Logos's catalogue|Logos key|already has|no longer valid/i;
      const blocked = state.trust !== null && state.trust.pending !== true && state.trust.blocked === true;
      if (!blocked || !SAYS_WHY.test(words)) {
        throw new Error(`${INSTALL_GATE}.confirm stayed disabled for 30 s and the gate gives no reason the package ` +
                        `cannot be installed (${blocked ? "blocked" : "not blocked"}): ${JSON.stringify(state)}`);
      }
      if (state.body.trim().length === 0) throw new Error(`${INSTALL_GATE} body is empty`);
      note(`FINDING: ${NO_VIEW_APP}.lgx is held at the install gate: ${words}`);
      await app.click(`${INSTALL_GATE}.cancel`);
      await waitGateHidden(app, 5000);
      await nothingInstalled();
      await settingsOpens();
      return;
    }

    // Install, and the installed app's tile; an Install Failed notice
    // meanwhile is the package manager refusing the file after all.
    await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
    await waitGateHidden(app, 5000);
    const confirmed = Date.now();
    for (;;) {
      if (await app.findByObjectName(TILE)) break;
      const failure = await installFailureWitness(app, log);
      if (failure) {
        if (failure.via !== INSTALL_ERROR) {
          // The log line comes with the notice; give the notice its 10 s.
          await app.waitFor(async () => {
            assertEq(await app.evalOn(installError, "visible"), true, `${INSTALL_ERROR} visible`);
          }, { timeout: 10000, interval: 200,
               description: `the Install Failed notice for a failure only the log reports (${failure.text})` });
        }
        const message = await app.evalOn(installError, "errorMessage");
        if (typeof message !== "string" || message.trim().length === 0 ||
            message.trim() === UNSPECIFIED_INSTALL_FAILURE) {
          throw new Error(`${INSTALL_ERROR} has no package-manager refusal reason: ${JSON.stringify(message)}`);
        }
        note(`FINDING: ${NO_VIEW_APP}.lgx passed the install gate and was then refused with the Install Failed notice: ` +
             JSON.stringify(message));
        await dismissInstallError(app);
        await nothingInstalled();
        await settingsOpens();
        return;
      }
      if (Date.now() - confirmed >= 60000) {
        throw new Error(`${TILE} did not appear within 60 s of Install, and no failure was reported`);
      }
      await sleep(300);
    }
    note(`${TILE} present ${Date.now() - confirmed} ms after Install`);

    // Open it: the notice, and no dock.
    const workspace = await app.requireObject("workspace");
    const dockCount = () => app.evalOn(workspace, "dockCount");
    const before = await dockCount();
    assertEq(before, 0, "workspace.dockCount before opening the app");
    const loadFailed = await app.requireObject(LOAD_FAILED);
    assertEq(await app.evalOn(loadFailed, "visible"), false, `${LOAD_FAILED} visible before the click`);
    await app.click(TILE);
    const clicked = Date.now();
    for (;;) {
      if ((await app.evalOn(loadFailed, "visible")) === true) break;
      assertEq(await dockCount(), before, `workspace.dockCount after clicking ${TILE}`);
      if (Date.now() - clicked >= 15000) {
        throw new Error(`${LOAD_FAILED} did not open within 15 s of clicking ${TILE}`);
      }
      await sleep(200);
    }
    const opened = Date.now();
    note(`${LOAD_FAILED} opened ${opened - clicked} ms after the click`);

    // Read while open.
    assertEq(await app.evalOn(loadFailed, "moduleName"), NO_VIEW_APP, `${LOAD_FAILED} moduleName`);
    const errorMessage = await app.evalOn(loadFailed, "errorMessage");
    if (typeof errorMessage !== "string" || errorMessage.trim().length === 0) {
      throw new Error(`${LOAD_FAILED} errorMessage is empty: ${JSON.stringify(errorMessage)}`);
    }
    const { title, body } = await gateTexts(app, loadFailed);
    note(`Couldn't Load App notice: title=${JSON.stringify(title)} body=${JSON.stringify(body)} ` +
         `errorMessage=${JSON.stringify(errorMessage)}`);
    assertEq(title, "Couldn't Load App", `${LOAD_FAILED} title`);
    if (!/No View App|no_view_app/.test(body)) {
      throw new Error(`${LOAD_FAILED} body does not name the app: ${JSON.stringify(body)}`);
    }
    const details = await app.requireObject(`${LOAD_FAILED}.error`);
    assertEq(await app.evalOn(details, "visible"), true, `${LOAD_FAILED}.error visible`);
    const shown = await app.evalOn(details, "text");
    if (typeof shown !== "string" || !shown.includes(errorMessage.trim())) {
      throw new Error(`${LOAD_FAILED}.error shows ${JSON.stringify(shown)}, not the error ${JSON.stringify(errorMessage)}`);
    }
    if (!/Main\.qml|view|mainFilePath/i.test(errorMessage)) {
      note(`FINDING: the load error does not name the missing entry point (Main.qml, view or mainFilePath): ` +
           JSON.stringify(errorMessage));
    }
    // One way out: OK, no Cancel (tests/qml/tst_LoadFailedDialog.qml).
    const ok = await app.requireObject(`${LOAD_FAILED}.confirm`);
    assertEq(await app.evalOn(ok, "visible"), true, `${LOAD_FAILED}.confirm visible`);
    assertEq(await app.evalOn(`${LOAD_FAILED}.cancel`, "visible"), false, `${LOAD_FAILED}.cancel visible`);

    // No dock for it, for 3 s after the notice opened.
    do {
      assertEq(await dockCount(), before, "workspace.dockCount with the notice open");
      await sleep(200);
    } while (Date.now() - opened < 3000);
    assertEq(await dockCount(), before, "workspace.dockCount 3 s after the notice opened");

    await app.send("callMethod", { objectId: ok.id, method: "clicked" });
    await app.waitFor(async () => {
      assertEq(await app.evalOn(loadFailed, "visible"), false, `${LOAD_FAILED} visible`);
    }, { timeout: 5000, interval: 100, description: "the Couldn't Load App notice to close" });
    assertEq(await dockCount(), before, "workspace.dockCount after OK");

    await settingsOpens();
    noteExemptLines();
  },
  // The failed load is this test's subject: a QML error the app prints about
  // no_view_app or its view (its path has the package's name) is expected.
  // Lines that name neither are scanned as in every other test.
  { expectedQmlError: (line) => line.includes(NO_VIEW_APP) }));

// L20. Two packages on disk before the app starts: good_app, laid out as the
// package manager installs one, and bad_app, a directory whose manifest.json
// is the text `{not json` beside a Main.qml. The scan of installed packages
// is the package manager module's, so what it does with a manifest it cannot
// parse is known only from a run. Whatever that is, the app starts, shows
// good_app's tile and none for bad_app, opens good_app, lists bad_app neither
// among the installed apps (backend.settings.apps) nor in Package Manager,
// and leaves bad_app's files as they were. How the skip is made visible is
// read, not assumed: a startup notice that names bad_app (closed with OK
// before good_app is opened), or lines of the app's output that name it;
// neither is noted as a finding and does not fail. A package installed with
// hashes and edited afterwards is another case (ui-tests.mjs,
// tampered_view_fixture).
const CORRUPT_APP = "bad_app";
let corruptSeed = null;
results.push(await runTest("boot: corrupt installed package is skipped, others load",
  async ({ app, userDir, log, note }) => {
    const GOOD_TILE = "sidebar.app.good_app";
    const BAD_TILE = `sidebar.app.${CORRUPT_APP}`;
    const manifestPath = join(userDir, "plugins", CORRUPT_APP, "manifest.json");
    const manifestIntact = (when) => {
      if (!existsSync(manifestPath)) throw new Error(`${manifestPath} is gone ${when}`);
      const now = readFileSync(manifestPath);
      if (!now.equals(corruptSeed.bytes)) {
        throw new Error(`${manifestPath} was rewritten ${when}: ${JSON.stringify(now.toString("utf-8").slice(0, 200))}`);
      }
    };
    manifestIntact("before the first check");

    await app.requireObject(GOOD_TILE, 90000);
    await expectAbsent(app, BAD_TILE, 5000);

    // A startup notice is emitted as the window comes up, so it is open by
    // now if there is one. It must be closed before good_app is opened: the
    // same dialog reports a failed load.
    const loadFailed = await app.requireObject(LOAD_FAILED);
    let noticed = false;
    if ((await app.evalOn(loadFailed, "visible")) === true) {
      const moduleName = await app.evalOn(loadFailed, "moduleName");
      const errorMessage = await app.evalOn(loadFailed, "errorMessage");
      const { title, body } = await gateTexts(app, loadFailed);
      const words = JSON.stringify({ title, moduleName, body, errorMessage });
      noticed = [title, moduleName, body, errorMessage].some((t) => typeof t === "string" && t.includes(CORRUPT_APP));
      note(noticed ? `the skip is visible as a startup notice: ${words}`
                   : `FINDING: a startup notice is open that does not name ${CORRUPT_APP}: ${words}`);
      await app.click(`${LOAD_FAILED}.confirm`);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(loadFailed, "visible"), false, `${LOAD_FAILED} visible`);
      }, { timeout: 5000, interval: 100, description: "the startup notice to close" });
    }

    // The valid neighbour opens.
    const workspace = await app.requireObject("workspace");
    const dockCount = () => app.evalOn(workspace, "dockCount");
    assertEq(await dockCount(), 0, "workspace.dockCount before opening good_app");
    await app.click(GOOD_TILE);
    const dockDeadline = Date.now() + 30000;
    for (;;) {
      if ((await app.evalOn(loadFailed, "visible")) === true) {
        throw new Error(`${LOAD_FAILED} opened after clicking ${GOOD_TILE} (about ` +
                        `${JSON.stringify(await app.evalOn(loadFailed, "moduleName"))}): ` +
                        `${await app.evalOn(loadFailed, "errorMessage")}`);
      }
      if ((await dockCount()) === 1) break;
      if (Date.now() >= dockDeadline) {
        throw new Error(`workspace.dockCount did not reach 1 within 30 s of clicking ${GOOD_TILE}`);
      }
      await sleep(200);
    }
    assertEq(await app.evalOn(loadFailed, "visible"), false, `${LOAD_FAILED} visible with good_app open`);
    await expectAbsent(app, BAD_TILE, 1000);

    // The installed apps as Settings lists them (backend.settings.apps):
    // good_app there and loaded, which shows the list is read; bad_app not.
    const greeting = await app.requireObject("welcomePage.greeting");
    const appRow = async (name) => JSON.parse(await app.evalOn(greeting, `JSON.stringify((() => {
      const m = backend.settings.apps;
      for (let i = 0; i < m.rowCount(); i += 1) {
        const idx = m.index(i, 0);
        if (String(m.data(idx, ${UI_MODULE_ROLE.name})) === ${JSON.stringify(name)})
          return { isLoaded: m.data(idx, ${UI_MODULE_ROLE.isLoaded}) };
      }
      return null;
    })())`));
    await app.waitFor(async () => {
      const row = await appRow("good_app");
      if (row === null) throw new Error("good_app not in backend.settings.apps");
      assertEq(row.isLoaded, true, "settings.apps isLoaded for good_app");
    }, { timeout: 10000, interval: 300, description: "good_app listed as loaded" });
    const badRow = await appRow(CORRUPT_APP);
    if (badRow !== null) {
      throw new Error(`backend.settings.apps lists ${CORRUPT_APP}: ${JSON.stringify(badRow)}`);
    }

    // Read the whole Package Manager model, not just instantiated delegates.
    // good_app is the control that its installed-package read succeeded.
    await openPackageManager(app);
    await app.requireObject("pmui.packageList", PMUI_WAIT_MS);
    const store = await app.requireObject("pmui.BackendStore", PMUI_WAIT_MS);
    await app.evalOn(store, "setPageSize(1000)");
    let rows;
    await app.waitFor(async () => {
      rows = JSON.parse(await app.evalOn(store, `JSON.stringify((() => {
        const m = packagesModel, roles = packageRoleIds;
        if (!backend || !backend.loaded || isLoading || pageSize !== 1000 ||
            currentPage !== 1 || !m || roles.name === undefined ||
            roles.installedVersion === undefined || m.rowCount() !== totalCount)
          return null;
        const rows = [];
        for (let i = 0; i < m.rowCount(); i += 1) {
          const idx = m.index(i, 0);
          const name = m.data(idx, roles.name);
          if (!name) return null;
          rows.push({ name: String(name), installedVersion: String(m.data(idx, roles.installedVersion) || "") });
        }
        return rows;
      })())`));
      if (!rows || !rows.some((row) => row.name === "good_app" && row.installedVersion === "0.1.0"))
        throw new Error("Package Manager has not listed the installed good_app");
    }, { timeout: 30000, interval: 300, description: "Package Manager's installed packages to load" });
    if (rows.some((row) => row.name === CORRUPT_APP)) {
      throw new Error(`Package Manager lists ${CORRUPT_APP}: ${JSON.stringify(rows)}`);
    }

    // The other way the skip can be visible: the app's output.
    const lines = log().split("\n").filter((line) => line.includes(CORRUPT_APP));
    if (lines.length > 0) {
      note(`${noticed ? "also in" : "the skip is visible in"} the app's output, ${lines.length} line(s) naming ` +
           `${CORRUPT_APP}: ${JSON.stringify(lines.slice(0, 5).map((line) => line.trim().slice(0, 300)))}`);
    } else if (!noticed) {
      note(`FINDING: ${CORRUPT_APP} was skipped with no notice and no log line`);
    }
    const exempt = scanForQmlErrors(log()).filter((line) => line.includes(CORRUPT_APP));
    if (exempt.length > 0) {
      note(`G-ERR left out ${exempt.length} line(s) naming ${CORRUPT_APP}: ${JSON.stringify(exempt)}`);
    }

    // The user's files are as they were.
    manifestIntact("after the run");
    const viewPath = join(userDir, "plugins", CORRUPT_APP, "Main.qml");
    if (!existsSync(viewPath)) {
      throw new Error(`${viewPath} is gone after the run`);
    }
    if (!readFileSync(viewPath).equals(corruptSeed.viewBytes)) {
      throw new Error(`${viewPath} was rewritten after the run`);
    }
  },
  { seed: (userDir) => {
      writeInstalledPlugin(userDir, { name: "good_app" });
      corruptSeed = writeCorruptInstalledPlugin(userDir, CORRUPT_APP);
      corruptSeed.viewBytes = readFileSync(join(corruptSeed.dir, "Main.qml"));
    },
    // The corrupt package is this test's subject: a QML error the app prints
    // about bad_app (its files' paths carry the name) is expected. Lines that
    // do not name it are scanned as in every other test.
    expectedQmlError: (line) => line.includes(CORRUPT_APP) }));

// B3. An app App Manager removes takes with it what only it needed: Basecamp
// plans both, says so, and its answer names both, which the backend removes.
results.push(await runTest("uninstall: App Manager removes an app and what only it needed",
  async ({ app, userDir }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    const tile = await app.requireObject("appManager.app.orphan_app", APP_MANAGER_WAIT_MS);
    await app.evalOn(tile, "detailsRequested(appData.name, appData.repositoryUrl)");
    const uninstall = await app.requireObject("appManager.details.uninstall", 30000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(uninstall, "visible"), true, "the details page's Uninstall");
    }, { timeout: 30000, interval: 300, description: "the details page to offer Uninstall" });
    await app.send("callMethod", { objectId: uninstall.id, method: "clicked" });

    const dialog = await app.requireObject("uninstallDialog");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(dialog, "visible"), true, "uninstallDialog visible");
      assertEq(await app.evalOn(dialog, "plan.loading === true"), false, "the plan, read");
    }, { timeout: 30000, interval: 300, description: "the uninstall confirmation to open" });
    assertEq(await app.evalOn(dialog, "plan.kind"), "app", "the plan removes an app");
    assertEq(await app.evalOn(dialog, "JSON.stringify(plan.batch)"),
             JSON.stringify(["orphan_app", "orphan_dep"]), "what it removes");
    const remove = await app.requireObject("uninstallDialog.confirmButton");
    await app.send("callMethod", { objectId: remove.id, method: "clicked" });

    await app.waitFor(async () => {
      for (const name of ["orphan_app", "orphan_dep"]) {
        if (existsSync(join(userDir, "plugins", name)))
          throw new Error(`${name} is still in the user's plugins`);
      }
    }, { timeout: 60000, interval: 500, description: "the app and its dependency to be removed" });
  }, { seed: (userDir) => {
    writeInstalledPlugin(userDir, { name: "orphan_dep" });
    writeInstalledPlugin(userDir, { name: "orphan_app", dependencies: ["orphan_dep"] });
  } }));

// B4. basecamp#427 through App Manager: an app whose own release is on disk,
// under a dependency republished at the same version with other contents. Its
// Reinstall fetches only that dependency, counted at the repository.
let drift = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-drift-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (name, file, extra = {}) => makeLgx({
    outFile: join(lgxDir, file), name, version: "1.0.0", variant: process.env.LGX_VARIANT, ...extra });
  const packages = [pkg("drift_dep_a", "drift_dep_a.lgx"), pkg("drift_dep_b", "drift_dep_b.lgx"),
                    pkg("drift_app", "drift_app.lgx", { dependencies: ["drift_dep_a", "drift_dep_b"] })];
  const republished = pkg("drift_dep_b", "drift_dep_b-2.lgx", { description: "drift_dep_b, republished" });
  drift = { repo: await serveRepository(join(dir, "repo"), packages), republished };
} catch (e) {
  drift = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("reinstall: a dependency that drifted is all App Manager fetches",
  async ({ app }) => {
    const { repo, republished } = drift;
    const fetched = () => repo.requests.filter((path) => path.endsWith(".lgx"));
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    const confirmGate = async () => {
      const gate = await app.requireObject(INSTALL_GATE);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
      }, { timeout: 30000, interval: 300, description: "the install gate to open" });
      const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
      }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
      await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
      await waitGateHidden(app, 5000);
    };

    const tile = await app.requireObject("appManager.app.drift_app", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app);
    await confirmGate();
    await app.requireObject("sidebar.app.drift_app", 60000);
    assertEq(JSON.stringify(fetched().sort()),
             JSON.stringify(["/drift_app.lgx", "/drift_dep_a.lgx", "/drift_dep_b.lgx"]), "the first install's downloads");

    repo.republish(republished);
    const reload = await app.requireObject("appManager.reloadButton");
    await app.send("callMethod", { objectId: reload.id, method: "clicked" });
    const before = fetched().length;
    await app.evalOn(await app.requireObject("appManager.app.drift_app"), "openDetails()");
    const action = await app.requireObject("appManager.details.action", 30000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(action, "text"), "Reinstall", "the details page's action");
    }, { timeout: 60000, interval: 500, description: "the drifted dependency to show as Reinstall" });
    await app.send("callMethod", { objectId: action.id, method: "clicked" });
    await confirmGate();
    await app.waitFor(async () => {
      assertEq(await app.evalOn(action, "visible"), false, "the details page's action, once reinstalled");
    }, { timeout: 60000, interval: 500, description: "the reinstall to finish" });
    assertEq(JSON.stringify(fetched().slice(before)), JSON.stringify(["/drift_dep_b-2.lgx"]),
             "the reinstall's downloads");
  }, drift.skip ? { skip: drift.skip } : { env: drift.repo.env }));
if (drift.repo) await drift.repo.close();

// B5. A version picked in App Manager's details for a package the app needs
// goes to Basecamp with the install: its dialog shows that version, and it is
// the one fetched.
let pinned = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-pin-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (name, file, version, extra = {}) => makeLgx({
    outFile: join(lgxDir, file), name, version, variant: process.env.LGX_VARIANT, ...extra });
  const packages = [pkg("pin_dep", "pin_dep-1.0.0.lgx", "1.0.0"),
                    pkg("pin_dep", "pin_dep-1.1.0.lgx", "1.1.0"),
                    pkg("pin_app", "pin_app.lgx", "1.0.0", { dependencies: ["pin_dep"] })];
  pinned = { repo: await serveRepository(join(dir, "repo"), packages) };
} catch (e) {
  pinned = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("pick: the version picked in App Manager for what an app needs is what installs",
  async ({ app }) => {
    const { repo } = pinned;
    const fetched = () => repo.requests.filter((p) => p.endsWith(".lgx"));
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    const tile = await app.requireObject("appManager.app.pin_app", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    // The details' rows are made again as they change: found afresh each time.
    const pinDep = () => app.requireObject("appManager.details.package.pin_dep", 30000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await pinDep(), "row.version"), "1.1.0", "pin_dep's newest, before a pick");
    }, { timeout: 30000, interval: 300, description: "pin_dep in the details" });
    await pickVersion(app, await pinDep(), "1.0.0");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await pinDep(), "row.version"), "1.0.0", "pin_dep at the version picked");
    }, { timeout: 30000, interval: 300, description: "the pick to show in the details" });

    await clickDetailsInstall(app);
    const gate = await app.requireObject(INSTALL_GATE);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
    }, { timeout: 30000, interval: 300, description: "the install gate to open" });
    await app.waitFor(async () => {
      const change = await app.requireObject("confirmationDialog.change.pin_dep", 30000);
      const text = String(await app.evalOn(change, "text"));
      if (!text.includes("v1.0.0") || text.includes("v1.1.0"))
        throw new Error(`the gate's pin_dep row says ${JSON.stringify(text)}`);
    }, { timeout: 30000, interval: 300, description: "the gate to show pin_dep at 1.0.0" });
    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
    await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
    await waitGateHidden(app, 5000);

    await app.requireObject("sidebar.app.pin_app", 60000);
    assertEq(JSON.stringify(fetched().sort()), JSON.stringify(["/pin_app.lgx", "/pin_dep-1.0.0.lgx"]),
             "the install's downloads");
  }, pinned.skip ? { skip: pinned.skip } : { env: pinned.repo.env }));
if (pinned.repo) await pinned.repo.close();

// B5b. The first install after a start: the gate's rows name the repository
// and give an optional package its own name and description. They come from
// Basecamp's catalogue, which nothing read before this install; the gate used
// to come first and show the repository's URL and the optional's bare name.
let first = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-first-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (name, file, version, extra = {}) => makeLgx({
    outFile: join(lgxDir, file), name, version, variant: process.env.LGX_VARIANT, ...extra });
  const packages = [pkg("first_dep", "first_dep-1.0.0.lgx", "1.0.0"),
                    pkg("first_dep", "first_dep-1.1.0.lgx", "1.1.0"),
                    pkg("first_opt", "first_opt.lgx", "1.0.0",
                        { displayName: "First Optional", description: "What the optional adds" }),
                    pkg("first_app", "first_app.lgx", "1.0.0",
                        { dependencies: ["first_dep"], optionalDependencies: ["first_opt"] })];
  first = { repo: await serveRepository(join(dir, "repo"), packages) };
} catch (e) {
  first = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("first gate: its rows name the repository and the optional package",
  async ({ app }) => {
    const { repo } = first;
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    const tile = await app.requireObject("appManager.app.first_app", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app);
    const gate = await app.requireObject(INSTALL_GATE);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
    }, { timeout: 30000, interval: 300, description: "the install gate to open" });
    const change = await app.requireObject("confirmationDialog.change.first_dep", 30000);
    await app.waitFor(async () => {
      assertEq(String(await app.evalOn(change, "text")), "first_dep (Local Test Repo)  v1.1.0",
               "the gate's first_dep row");
    }, { timeout: 30000, interval: 300, description: "first_dep's row" });
    const optional = await app.requireObject("packageRow.name.first_opt", 30000);
    assertEq(await app.evalOn(optional, "text"), "First Optional", "the optional's name");
    assertEq(await app.evalOn(gate,
      "(optionalPackages.find(function(c) { return c.name === 'first_opt'; }) || {}).description"),
      "What the optional adds", "the optional's description");
  }, first.skip ? { skip: first.skip } : { env: first.repo.env }));
if (first.repo) await first.repo.close();

// B6. Leaving Applications or Package Manager for another section starts it
// afresh next time: its details closed and its search empty. Each app sees
// the leaving only as its view hidden behind the section Basecamp shows.
results.push(await runTest("leave: Applications and Package Manager start afresh once left",
  async ({ app }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    const views = [
      { name: "Applications", prefix: "appManager",
        open: () => app.evalOn(greeting, "backend.setCurrentActiveSectionIndex(1)") },
      { name: "Package Manager", prefix: "pmui", open: () => openPackageManager(app) },
    ];
    for (const view of views) {
      await view.open();
      const panel = await app.requireObject(`${view.prefix}.detailsPanel`, APP_MANAGER_WAIT_MS);
      const header = await app.requireObject(`${view.prefix}.header`);
      await app.evalOn(panel, "panelOpen = true");
      await app.evalOn(header, "openSearch('zzz')");
      assertEq(await app.evalOn(header, "searchText"), "zzz", `${view.name}'s search, before leaving`);
      assertEq(await app.evalOn(panel, "panelOpen"), true, `${view.name}'s details, before leaving`);

      await app.evalOn(greeting, "backend.setCurrentActiveSectionIndex(0)");
      await view.open();
      await app.waitFor(async () => {
        assertEq(await app.evalOn(panel, "panelOpen"), false, `${view.name}'s details`);
        assertEq(await app.evalOn(header, "searchText"), "", `${view.name}'s search`);
      }, { timeout: 10000, interval: 300, description: `${view.name} to start afresh` });
    }
  }));

// B7. Basecamp's own request to install an app (a Welcome page tile,
// openApp: apps.install) reaches App Manager through intents_module under
// Basecamp's name, main_ui: the only requester App Manager asks the gate for
// on the request itself. The app's details come up in Applications, and the
// gate asks as App Manager's. Another app's request only shows the app (App
// Manager's own tests).
let own = null;
try {
  own = { repo: await serveRepository(mkdtempSync(join(tmpdir(), "basecamp-lifecycle-own-")),
                                      [FIXTURES.A_0_1_1]) };
} catch (e) {
  own = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("own request: Basecamp's Install shows the app in App Manager, which asks the gate",
  async ({ app, userDir }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(own.repo.url)})`);
    // App Manager has the app in its catalogue before it is asked.
    await app.evalOn(greeting, "backend.setCurrentActiveSectionIndex(1)");
    await app.requireObject("appManager.app.test_qml_only", APP_MANAGER_WAIT_MS);
    await app.evalOn(greeting, "backend.setCurrentActiveSectionIndex(0)");

    await app.evalOn(greeting, `(backend.openApp("test_qml_only", "", true), "sent")`);
    const gate = await app.requireObject(INSTALL_GATE);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
    }, { timeout: 30000, interval: 300, description: "the install gate to open" });
    assertEq(await app.evalOn(gate, "requesterName"), "app_manager_ui", "the gate's requester");
    assertEq(await app.evalOn(greeting, "backend.currentActiveSectionIndex"), 1, "the section in front");
    await app.waitFor(async () => {
      const name = await app.requireObject("appManager.details.name", 10000);
      assertEq(await app.evalOn(name, "text"), "Test QML Only", "the app App Manager shows");
    }, { timeout: 30000, interval: 300, description: "App Manager to show the app" });

    const cancel = await app.requireObject(`${INSTALL_GATE}.cancel`);
    await app.send("callMethod", { objectId: cancel.id, method: "clicked" });
    await waitGateHidden(app, 5000);
    if (existsSync(join(userDir, "plugins", "test_qml_only")))
      throw new Error("test_qml_only is in the user's plugins after the cancel");
  }, own.skip ? { skip: own.skip } : { env: own.repo.env }));
if (own.repo) await own.repo.close();

// B8. A version picked in App Manager's details for an optional package goes
// to Basecamp with the install: the dialog's row for it starts at that
// version, and it is the one fetched. The row used to show the newest while
// the plan held the pick.
let optional = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-optional-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (name, file, version, extra = {}) => makeLgx({
    outFile: join(lgxDir, file), name, version, variant: process.env.LGX_VARIANT, ...extra });
  const packages = [pkg("opt_dep", "opt_dep-1.0.0.lgx", "1.0.0"),
                    pkg("opt_dep", "opt_dep-1.1.0.lgx", "1.1.0"),
                    pkg("opt_app", "opt_app.lgx", "1.0.0", { optionalDependencies: ["opt_dep"] })];
  optional = { repo: await serveRepository(join(dir, "repo"), packages) };
} catch (e) {
  optional = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("pick an optional: the version picked in App Manager for an optional package is what installs",
  async ({ app }) => {
    const { repo } = optional;
    const fetched = () => repo.requests.filter((p) => p.endsWith(".lgx"));
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    const tile = await app.requireObject("appManager.app.opt_app", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    const optDep = () => app.requireObject("appManager.details.package.opt_dep", 30000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await optDep(), "row.version"), "1.1.0", "opt_dep's newest, before a pick");
      assertEq(await app.evalOn(await optDep(), "row.selected"), true, "opt_dep, ticked");
    }, { timeout: 30000, interval: 300, description: "opt_dep in the details" });
    await pickVersion(app, await optDep(), "1.0.0");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await optDep(), "row.version"), "1.0.0", "opt_dep at the version picked");
    }, { timeout: 30000, interval: 300, description: "the pick to show in the details" });

    await clickDetailsInstall(app);
    const gate = await app.requireObject(INSTALL_GATE);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
    }, { timeout: 30000, interval: 300, description: "the install gate to open" });
    await app.waitFor(async () => {
      const picker = await app.requireObject("packageRow.version.opt_dep", 30000);
      assertEq(await app.evalOn(picker, "displayText"), "v.1.0.0", "the gate's opt_dep version");
    }, { timeout: 30000, interval: 300, description: "the gate to show opt_dep at 1.0.0" });
    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
    await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
    await waitGateHidden(app, 5000);

    await app.requireObject("sidebar.app.opt_app", 60000);
    await app.waitFor(async () => {
      assertEq(JSON.stringify(fetched().sort()), JSON.stringify(["/opt_app.lgx", "/opt_dep-1.0.0.lgx"]),
               "the install's downloads");
    }, { timeout: 60000, interval: 500, description: "opt_dep to be fetched" });
  }, optional.skip ? { skip: optional.skip } : { env: optional.repo.env }));
if (optional.repo) await optional.repo.close();

// B9. A confirmation let through the queue is planned on what is installed
// when it starts: Package Manager's request to remove a package waits behind
// App Manager installing an app that needs it, and the removal's plan names
// that app. It used to be planned on the graph from before the install.
let fresh = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-fresh-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (name, extra = {}) => makeLgx({
    outFile: join(lgxDir, `${name}.lgx`), name, version: "1.0.0", variant: process.env.LGX_VARIANT, ...extra });
  fresh = { repo: await serveRepository(join(dir, "repo"),
                                        [pkg("dep_lib"), pkg("dep_app", { dependencies: ["dep_lib"] })]) };
} catch (e) {
  fresh = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("fresh plan: a removal let through after an install is planned on what it installed",
  async ({ app }) => {
    const { repo } = fresh;
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    const askToInstall = async (name) => {
      const tile = await app.requireObject(`appManager.app.${name}`, APP_MANAGER_WAIT_MS);
      await app.send("callMethod", { objectId: tile.id, method: "clicked" });
      await clickDetailsInstall(app, name);
      const gate = await app.requireObject(INSTALL_GATE);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), name, "the install gate");
      }, { timeout: 30000, interval: 300, description: `the install gate for ${name}` });
    };
    const confirm = async () => {
      const button = await app.requireObject(`${INSTALL_GATE}.confirm`);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(button, "enabled"), true, "Install enabled");
      }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
      await app.send("callMethod", { objectId: button.id, method: "clicked" });
    };

    await askToInstall("dep_lib");
    await confirm();
    await waitGateHidden(app, 5000);
    await app.requireObject("sidebar.app.dep_lib", 60000);

    await askToInstall("dep_app");
    // Package Manager asks to remove dep_lib; it waits behind the install.
    await openPackageManager(app);
    const store = await app.requireObject("pmui.BackendStore", APP_MANAGER_WAIT_MS);
    await app.evalOn(store, '(logos.request("basecamp.packages.confirm_uninstall", ' +
                            '{ names: ["dep_lib"] }, function () {}), "sent")');
    await confirm();

    const dialog = await app.requireObject("uninstallDialog", 60000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(dialog, "visible"), true, "uninstallDialog visible");
      assertEq(await app.evalOn(dialog, "plan.loading === true"), false, "the plan, read");
    }, { timeout: 60000, interval: 300, description: "the removal's confirmation" });
    assertEq(await app.evalOn(dialog, "JSON.stringify(plan.batch)"), JSON.stringify(["dep_lib"]),
             "what it removes");
    assertEq(await app.evalOn(dialog, "JSON.stringify(plan.dependents.map(d => d.name))"),
             JSON.stringify(["dep_app"]), "what needs it");
    const cancel = await app.requireObject("uninstallDialog.cancelButton");
    await app.send("callMethod", { objectId: cancel.id, method: "clicked" });
  }, fresh.skip ? { skip: fresh.skip } : { env: fresh.repo.env }));
if (fresh.repo) await fresh.repo.close();

// B10. An install that replaces a package that is open: the gate names it
// as running, and approving unloads it before the installer swaps the files.
// The extracted gate used to replace the package under it. (What runs on it
// stops too: replace_impact_test; an app here can't run on another app.)
let swap = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-swap-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (name, file, version, extra = {}) => makeLgx({
    outFile: join(lgxDir, file), name, version, variant: process.env.LGX_VARIANT, ...extra });
  swap = { repo: await serveRepository(join(dir, "repo"), [
    pkg("shared_dep", "shared_dep-1.0.0.lgx", "1.0.0"),
    pkg("shared_dep", "shared_dep-2.0.0.lgx", "2.0.0"),
    pkg("uses_shared", "uses_shared.lgx", "1.0.0", { dependencies: ["shared_dep"] }),
    pkg("needs_new", "needs_new.lgx", "1.0.0",
        { dependencies: [{ name: "shared_dep", version: ">=2.0.0" }] }),
  ]) };
} catch (e) {
  swap = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("swap: an install that replaces an open package unloads it first",
  async ({ app }) => {
    const { repo } = swap;
    const fetched = () => repo.requests.filter((p) => p.endsWith(".lgx"));
    const greeting = await app.requireObject("welcomePage.greeting");
    const isLoaded = (name) => app.evalOn(greeting,
      `JSON.stringify(backend.launcherApps.filter(a => a.name === ${JSON.stringify(name)}).map(a => a.isLoaded))`);
    const gate = await app.requireObject(INSTALL_GATE);
    const confirm = async (name) => {
      await app.waitFor(async () => {
        assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), name, "the install gate");
      }, { timeout: 30000, interval: 300, description: `the install gate for ${name}` });
      const button = await app.requireObject(`${INSTALL_GATE}.confirm`);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(button, "enabled"), true, "Install enabled");
      }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
      await app.send("callMethod", { objectId: button.id, method: "clicked" });
    };
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    // uses_shared, on shared_dep 1.0.0 as picked in its details.
    const usesTile = await app.requireObject("appManager.app.uses_shared", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: usesTile.id, method: "clicked" });
    const dep = () => app.requireObject("appManager.details.package.shared_dep", 30000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await dep(), "row.version"), "2.0.0", "shared_dep's newest, before a pick");
    }, { timeout: 30000, interval: 300, description: "shared_dep in the details" });
    await pickVersion(app, await dep(), "1.0.0");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(await dep(), "row.version"), "1.0.0", "shared_dep at the version picked");
    }, { timeout: 30000, interval: 300, description: "the pick to show" });
    await clickDetailsInstall(app);
    await confirm("uses_shared");
    await waitGateHidden(app, 5000);
    await app.requireObject("sidebar.app.uses_shared", 60000);

    await app.evalOn(greeting, '(backend.loadUiModule("shared_dep"), "loaded")');
    await app.waitFor(async () => {
      assertEq(await isLoaded("shared_dep"), "[true]", "shared_dep open");
    }, { timeout: 30000, interval: 300, description: "shared_dep to open" });

    // needs_new takes shared_dep to 2.0.0 under it.
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    const newTile = await app.requireObject("appManager.app.needs_new", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: newTile.id, method: "clicked" });
    await clickDetailsInstall(app, "needs_new");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "needs_new", "the install gate");
    }, { timeout: 30000, interval: 300, description: "the install gate for needs_new" });
    await app.waitFor(async () => {
      // Every dialog has a list by that name: the gate's.
      const running = await app.evalOn(gate, `(() => {
        const find = (node) => {
          if (!node) return null;
          if (node.objectName === "confirmationDialog.running") return node;
          const kids = node.children;
          for (let i = 0; kids && i < kids.length; i += 1) {
            const found = find(kids[i]);
            if (found) return found;
          }
          return null;
        };
        const list = find(contentItem);
        return JSON.stringify(list ? list.model : null);
      })()`);
      assertEq(running, JSON.stringify(["shared_dep"]), "what the gate says stops");
    }, { timeout: 30000, interval: 300, description: "the gate to name shared_dep" });
    await confirm("needs_new");
    await waitGateHidden(app, 5000);
    await app.requireObject("sidebar.app.needs_new", 60000);
    assertEq(await isLoaded("shared_dep"), "[false]", "shared_dep, unloaded for the swap");
    if (!fetched().includes("/shared_dep-2.0.0.lgx"))
      throw new Error(`shared_dep 2.0.0 was not fetched: ${JSON.stringify(fetched())}`);
  }, swap.skip ? { skip: swap.skip } : { env: swap.repo.env }));
if (swap.repo) await swap.repo.close();

// B11. Two repositories list the app: one picked from the second (a welcome
// page tile's openApp, with its repository) is the second's in App Manager,
// and installs from there. Basecamp used to drop the repository, and App
// Manager showed the app from the first.
let twoRepos = null;
try {
  const first = await serveRepository(mkdtempSync(join(tmpdir(), "basecamp-lifecycle-first-")),
                                      [FIXTURES.A_0_1_1], { name: "first-repo", displayName: "First Repo" });
  const second = await serveRepository(mkdtempSync(join(tmpdir(), "basecamp-lifecycle-second-")),
                                       [FIXTURES.A_0_1_1], { name: "second-repo", displayName: "Second Repo" });
  // One trust file for both certificates.
  const trust = join(mkdtempSync(join(tmpdir(), "basecamp-lifecycle-trust-")), "trust.pem");
  writeFileSync(trust, readFileSync(first.env.SSL_CERT_FILE, "utf-8") + "\n"
                       + readFileSync(second.env.SSL_CERT_FILE, "utf-8"));
  twoRepos = { first, second, env: { SSL_CERT_FILE: trust } };
} catch (e) {
  twoRepos = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("two repositories: an app picked from the second installs from it",
  async ({ app }) => {
    const { first, second } = twoRepos;
    const fetched = (repo) => repo.requests.filter((p) => p.endsWith(".lgx"));
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(first.url)})`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(second.url)})`);
    const urls = JSON.stringify([first.url, second.url]);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(greeting, `${urls}.every(u => backend.settings.repositories.some(r => r.url === u))`),
               true, "both repositories added");
    }, { timeout: 30000, interval: 300, description: "both repositories" });
    await app.evalOn(greeting, "backend.setCurrentActiveSectionIndex(1)");
    await app.requireObject("appManager.app.test_qml_only", APP_MANAGER_WAIT_MS);
    await app.evalOn(greeting, "backend.setCurrentActiveSectionIndex(0)");

    await app.evalOn(greeting, `(backend.openApp("test_qml_only", ${JSON.stringify(second.url)}, true), "sent")`);
    const gate = await app.requireObject(INSTALL_GATE);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "test_qml_only", "the install gate");
    }, { timeout: 30000, interval: 300, description: "the install gate for test_qml_only" });
    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
    await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
    await waitGateHidden(app, 5000);
    await app.requireObject("sidebar.app.test_qml_only", 60000);
    assertEq(JSON.stringify(fetched(first)), "[]", "what the first repository served");
    assertEq(fetched(second).length, 1, `what the second repository served (${JSON.stringify(fetched(second))})`);
  }, twoRepos.skip ? { skip: twoRepos.skip } : { env: twoRepos.env }));
if (twoRepos.first) {
  await twoRepos.first.close();
  await twoRepos.second.close();
}

// B12 and B13: an approved App Manager install that ends without its change
// on disk ends it all the same, and a Package Manager confirmation waiting
// behind it shows at once. It used to wait two minutes of nothing.
//
// Each serves `keep` and `then` from one repository (shaped by `serve`),
// installs `keep`, has App Manager install `then` (which never lands,
// `afterApproval` doing its part), and then Package Manager asks to remove
// `keep`.
async function endedChangeLetsTheNextThrough(app, userDir, { repo, keep, then, afterApproval = async () => {} }) {
  const greeting = await app.requireObject("welcomePage.greeting");
  await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
  await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
  await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
  const gate = await app.requireObject(INSTALL_GATE);
  const install = async (name) => {
    const tile = await app.requireObject(`appManager.app.${name}`, APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app, name);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), name, "the install gate");
    }, { timeout: 30000, interval: 300, description: `the install gate for ${name}` });
    const button = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(button, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: "the gate's trust check" });
    await app.send("callMethod", { objectId: button.id, method: "clicked" });
    await waitGateHidden(app, 5000);
  };

  await install(keep);
  await app.requireObject(`sidebar.app.${keep}`, 60000);
  await install(then);
  await afterApproval();

  await openPackageManager(app);
  const store = await app.requireObject("pmui.BackendStore", APP_MANAGER_WAIT_MS);
  await app.evalOn(store, '(logos.request("basecamp.packages.confirm_uninstall", ' +
                          `{ names: [${JSON.stringify(keep)}] }, function () {}), "sent")`);
  // Well inside the two minutes.
  const dialog = await app.requireObject("uninstallDialog", 20000);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(dialog, "visible"), true, "uninstallDialog visible");
  }, { timeout: 20000, interval: 300, description: "the removal's confirmation" });
  if (existsSync(join(userDir, "plugins", then)))
    throw new Error(`${then} is installed after all`);
  const cancel = await app.requireObject("uninstallDialog.cancelButton");
  await app.send("callMethod", { objectId: cancel.id, method: "clicked" });
}

function twoAppsRepo(prefix, opts = {}) {
  const dir = mkdtempSync(join(tmpdir(), `basecamp-lifecycle-${prefix}-`));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (name) => makeLgx({
    outFile: join(lgxDir, `${name}.lgx`), name, version: "1.0.0", variant: process.env.LGX_VARIANT });
  return { dir, packages: [pkg(opts.keep), pkg(opts.then)] };
}

// B12. Its download fails: App Manager says the install ended (finished).
let failing = null;
try {
  const { dir, packages } = twoAppsRepo("failing", { keep: "kept_app", then: "lost_app" });
  failing = { repo: await serveRepository(join(dir, "repo"), packages) };
  // Listed, but its file is gone.
  rmSync(join(dir, "repo", "www", "lost_app.lgx"));
} catch (e) {
  failing = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("failed install: App Manager saying so lets the next confirmation through",
  async ({ app, userDir }) => {
    await endedChangeLetsTheNextThrough(app, userDir, { repo: failing.repo, keep: "kept_app", then: "lost_app" });
  }, failing.skip ? { skip: failing.skip } : { env: failing.repo.env }));
if (failing.repo) await failing.repo.close();

// B13. Its download stays on its way, and the person closes App Manager.
let closing = null;
try {
  const { dir, packages } = twoAppsRepo("closing", { keep: "kept_app", then: "slow_app" });
  closing = { repo: await serveRepository(join(dir, "repo"), packages, { stall: ["/slow_app.lgx"] }) };
} catch (e) {
  closing = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("closed mid-install: closing App Manager lets the next confirmation through",
  async ({ app, userDir }) => {
    const { repo } = closing;
    await endedChangeLetsTheNextThrough(app, userDir, {
      repo, keep: "kept_app", then: "slow_app",
      afterApproval: async () => {
        await app.waitFor(async () => {
          assertEq(repo.requests.includes("/slow_app.lgx"), true, "slow_app's download asked for");
        }, { timeout: 30000, interval: 300, description: "slow_app's download" });
        const greeting = await app.requireObject("welcomePage.greeting");
        await app.evalOn(greeting, '(backend.unloadUiModule("app_manager_ui"), "closing")');
      },
    });
  }, closing.skip ? { skip: closing.skip } : { env: closing.repo.env }));
if (closing.repo) await closing.repo.close();

// B14. A package that isn't an app, from the Welcome page's Packages row:
// Package Manager shows it (packages.install), and the person's Install there
// asks for the gate, as before App Manager left Basecamp. It went to App
// Manager, which shows only apps, and nothing came up.
let packageRow = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-package-row-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  packageRow = { repo: await serveRepository(join(dir, "repo"), [makeLgx({
    outFile: join(lgxDir, "row_module.lgx"), name: "row_module", version: "1.0.0",
    type: "core", variant: process.env.LGX_VARIANT })]) };
} catch (e) {
  packageRow = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("package row: Package Manager shows a package from the Welcome page",
  async ({ app }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(packageRow.repo.url)})`);

    // What the row does for a package that isn't installed.
    await app.evalOn(greeting, '(root.packageInstallRequested("row_module"), "sent")');
    await app.waitFor(async () => {
      assertEq(await app.evalOn(greeting, "backend.currentActiveSectionIndex"), 2, "the section in front");
      const header = await app.requireObject("pmui.header", 10000);
      assertEq(await app.evalOn(header, "searchText"), "row_module", "Package Manager's search");
    }, { timeout: 30000, interval: 300, description: "Package Manager to show row_module" });
  }, packageRow.skip ? { skip: packageRow.skip } : { env: packageRow.repo.env }));

// B15. An install offer for a package that isn't an app (beginIntentInstall,
// which openApp routes by the package's type): Package Manager shows it too.
results.push(await runTest("install offer: Package Manager shows a package an offer names",
  async ({ app }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(packageRow.repo.url)})`);
    // Something else in its search first, so the offer is what fills it.
    await openPackageManager(app);
    const header = await app.requireObject("pmui.header", APP_MANAGER_WAIT_MS);
    await app.evalOn(header, "openSearch('zzz')");
    await app.evalOn(greeting, "backend.setCurrentActiveSectionIndex(0)");

    await app.evalOn(greeting, '(backend.beginIntentInstall("row_module"), "sent")');
    await app.waitFor(async () => {
      assertEq(await app.evalOn(greeting, "backend.currentActiveSectionIndex"), 2, "the section in front");
      assertEq(await app.evalOn(header, "searchText"), "row_module", "Package Manager's search");
    }, { timeout: 30000, interval: 300, description: "Package Manager to show row_module" });
  }, packageRow.skip ? { skip: packageRow.skip } : { env: packageRow.repo.env }));
if (packageRow.repo) await packageRow.repo.close();

// Two installs, the first held on its way: App Manager installs `first`, then
// asks for `second` while the first downloads, approving each gate (with
// Trust & install where offered). The tile's badge, by app.
async function secondWhileTheFirstDownloads(app, repo, { held, first = "first_app", second = "second_app" }) {
  const { gate, openGate, approve } = await firstOnItsWay(app, repo, { held, first });
  await openGate(second);
  return { gate, approve };
}

// `first`'s install approved and on its way, its `held` file not served yet.
async function firstOnItsWay(app, repo, { held, first = "first_app" }) {
  const greeting = await app.requireObject("welcomePage.greeting");
  await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
  await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
  await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
  const gate = await app.requireObject(INSTALL_GATE);
  const openGate = async (name) => {
    const tile = await app.requireObject(`appManager.app.${name}`, APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app, name);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), name, "the install gate");
    }, { timeout: 30000, interval: 300, description: `the install gate for ${name}` });
    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: `${name}'s trust check` });
  };
  const approve = async () => {
    const trust = await app.requireObject(`${INSTALL_GATE}.trustAndConfirm`);
    const button = await app.evalOn(trust, "visible && enabled")
      ? trust : await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.send("callMethod", { objectId: button.id, method: "clicked" });
    await waitGateHidden(app, 15000);
  };
  await openGate(first);
  await approve();
  await app.waitFor(async () => {
    assertEq(repo.requests.includes(held), true, `${held} asked for`);
  }, { timeout: 30000, interval: 300, description: "the first's download to start" });
  return { gate, openGate, approve };
}

// Asks App Manager to uninstall `name` from its details; returns Basecamp's
// dialog once it shows the plan.
async function askToUninstall(app, name) {
  const tile = await app.requireObject(`appManager.app.${name}`, APP_MANAGER_WAIT_MS);
  await app.evalOn(tile, "detailsRequested(appData.name, appData.repositoryUrl)");
  const uninstall = await app.requireObject("appManager.details.uninstall", 30000);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(uninstall, "visible"), true, "the details page's Uninstall");
  }, { timeout: 30000, interval: 300, description: "the details page to offer Uninstall" });
  await app.send("callMethod", { objectId: uninstall.id, method: "clicked" });
  return uninstallPlanShown(app, 30000);
}

// Basecamp's uninstall dialog, once it shows a plan read off the disk.
async function uninstallPlanShown(app, timeout) {
  const dialog = await app.requireObject("uninstallDialog");
  await app.waitFor(async () => {
    assertEq(await app.evalOn(dialog, "visible"), true, "uninstallDialog visible");
    assertEq(await app.evalOn(dialog, "plan.loading === true"), false, "the plan, read");
  }, { timeout, interval: 300, description: "the uninstall confirmation to open" });
  return dialog;
}

async function confirmUninstall(app, dialog) {
  const remove = await app.requireObject("uninstallDialog.confirmButton");
  await app.send("callMethod", { objectId: remove.id, method: "clicked" });
  await app.waitFor(async () => {
    assertEq(await app.evalOn(dialog, "visible"), false, "uninstallDialog visible");
  }, { timeout: 15000, interval: 300, description: "the uninstall confirmation to close" });
}

const leavingApp = (userDir) => {
  writeInstalledPlugin(userDir, { name: "leaving_dep" });
  writeInstalledPlugin(userDir, { name: "leaving_app", dependencies: ["leaving_dep"] });
};
const hasPlugin = (userDir, name) => existsSync(join(userDir, "plugins", name));

// The visible badge of an app's tile, or "".
async function badgeOf(app, name) {
  return app.evalOn(await app.requireObject(`appManager.app.${name}`), `(() => {
    const find = (n) => { if (!n) return null; if (n.objectName === "appGridStateBadge") return n;
      for (let i = 0; i < n.children.length; ++i) { const f = find(n.children[i]); if (f) return f; }
      return null; };
    const badge = find(this);
    return badge && badge.visible ? badge.text : ""; })()`);
}

// Waits for `name` to install, noting whether the install gate showed
// meanwhile.
async function installedNotingTheGate(app, gate, name, timeoutMs = 60000) {
  let gateShown = false;
  for (const start = Date.now(); Date.now() - start < timeoutMs;) {
    gateShown = gateShown || await app.evalOn(gate, "visible");
    if (await app.findByObjectName(`sidebar.app.${name}`)) return { gateShown };
    await new Promise((r) => setTimeout(r, 250));
  }
  throw new Error(`${name} did not install within ${timeoutMs} ms`);
}

// B16. A second Install while the first is still on its way: Basecamp asks
// about it at once, offering to trust its publisher, and approves it for its
// turn. App Manager says it is queued meanwhile, and nothing of it is
// fetched; once the first is in, it installs without asking again, as
// nothing it was planned over changed. It used to say it was installing,
// before Basecamp had asked anything.
let queued;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-queued-"));
  const keysDir = join(dir, "keys");
  mkdirSync(keysDir);
  makeSigningKey(keysDir, "xavier");
  const lgx = (name, extra) => makeLgx({ outFile: join(dir, `${name}-1.0.0.lgx`), name, version: "1.0.0",
                                         variant: process.env.LGX_VARIANT, ...extra });
  queued = { repo: await serveRepository(dir, [
    lgx("first_app", { displayName: "First App", dependencies: ["first_module"] }),
    lgx("first_module", { type: "core" }),
    signLgx(lgx("second_app", { displayName: "Second App" }), { keysDir, key: "xavier", signer: "Xavier" }),
  ], { name: "queued-repo", displayName: "Queued Repo", hold: ["/first_module-1.0.0.lgx"] }) };
} catch (e) {
  queued = { skip: `no signed local HTTPS repository: ${e.message}` };
}
results.push(await runTest("queued: a second Install is asked about at once and installs in turn",
  async ({ app, userDir }) => {
    const { repo } = queued;
    const fetched = (name) => repo.requests.filter((p) => p.includes(name) && p.endsWith(".lgx")).length;
    const { gate, approve } = await secondWhileTheFirstDownloads(app, repo, { held: "/first_module-1.0.0.lgx" });

    // Asked at once, while the first downloads: trust offered, nothing fetched.
    const trustAndConfirm = await app.requireObject(`${INSTALL_GATE}.trustAndConfirm`);
    assertEq(await app.evalOn(trustAndConfirm, "visible && enabled"), true, "Trust & install offered");
    assertEq(fetched("second_app"), 0, "second_app fetched before Basecamp answered");
    await approve();

    // Approved for its turn: queued, still nothing fetched.
    const action = await app.requireObject("appManager.details.action");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(action, "text"), "Queued", "the details' state");
      assertEq(await badgeOf(app, "second_app"), "Queued", "second_app's tile");
    }, { timeout: 10000, interval: 200, description: "second_app to say it is queued" });
    assertEq(fetched("second_app"), 0, "second_app fetched while queued");

    // Its turn: in, with nothing asked again.
    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    const { gateShown } = await installedNotingTheGate(app, gate, "second_app");
    assertEq(gateShown, false, "Basecamp asking again at its turn");
    if (!existsSync(join(userDir, "plugins", "second_app"))) throw new Error("second_app is not installed");
  }, queued.skip ? { skip: queued.skip } : { env: queued.repo.env }));
if (queued.repo) await queued.repo.close();

// B28. Two apps queued behind an install, both needing a signed package
// that isn't installed yet: each is asked about once. The first of them
// brings the package at the release and signer the second's plan brings,
// which leaves that plan as approved, so the second goes ahead at its turn
// with nothing fetched twice. Basecamp used to ask about it again, as what
// it was planned over changed, and declining that left it uninstalled.
// Unsigned, nothing on disk shows it is the copy approved: asked again.
for (const signed of [true, false]) {
  let queuedTwo;
  try {
    const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-queued-two-"));
    const keysDir = join(dir, "keys");
    mkdirSync(keysDir);
    if (signed) makeSigningKey(keysDir, "xavier");
    const lgx = (name, extra) => {
      const file = makeLgx({ outFile: join(dir, `${name}-1.0.0.lgx`), name, version: "1.0.0",
                             variant: process.env.LGX_VARIANT, ...extra });
      return signed ? signLgx(file, { keysDir, key: "xavier", signer: "Xavier" }) : file;
    };
    queuedTwo = { repo: await serveRepository(dir, [
      lgx("first_app", { displayName: "First App", dependencies: ["first_module"] }),
      lgx("first_module", { type: "core" }),
      lgx("second_app", { displayName: "Second App", dependencies: ["shared_module"] }),
      lgx("third_app", { displayName: "Third App", dependencies: ["shared_module"] }),
      lgx("shared_module", { type: "core" }),
    ], { name: "queued-two-repo", displayName: "Queued Two Repo", hold: ["/first_module-1.0.0.lgx"] }) };
  } catch (e) {
    queuedTwo = { skip: `no ${signed ? "signed " : ""}local HTTPS repository: ${e.message}` };
  }
  results.push(await runTest(signed
    ? "queued: two apps queued behind an install, needing the same package, are each asked once"
    : "queued: two apps queued behind an install, needing the same unsigned package, the second is asked again",
    async ({ app, userDir }) => {
      const { repo } = queuedTwo;
      const fetched = (name) => repo.requests.filter((p) => p.includes(name) && p.endsWith(".lgx")).length;
      const { gate, openGate, approve } = await firstOnItsWay(app, repo, { held: "/first_module-1.0.0.lgx" });
      await openGate("second_app");
      await approve();
      await openGate("third_app");
      await approve();
      assertEq(fetched("shared_module"), 0, "shared_module fetched while both wait");

      repo.release("/first_module-1.0.0.lgx");
      await app.requireObject("sidebar.app.first_app", 60000);
      // Each installs at its turn; unsigned, the second is asked about again.
      let askedAgain = false;
      for (const start = Date.now();;) {
        const asked = await app.evalOn(gate, "visible ? moduleName : ''");
        if (asked) {
          if (signed || asked !== "third_app" || askedAgain)
            throw new Error(`Basecamp asked about ${asked} again at its turn`);
          askedAgain = true;
          await approveGate(app, gate, "third_app");
        }
        if (await app.findByObjectName("sidebar.app.second_app")
            && await app.findByObjectName("sidebar.app.third_app")) break;
        if (Date.now() - start > 90000) throw new Error("second_app and third_app did not both install within 90 s");
        await sleep(250);
      }
      if (!signed && !askedAgain)
        throw new Error("Basecamp didn't ask about third_app again, though its shared_module is unsigned");
      if (!existsSync(join(userDir, "plugins", "third_app"))) throw new Error("third_app is not installed");
      assertEq(fetched("shared_module"), 1, "times shared_module was fetched");
    }, queuedTwo.skip ? { skip: queuedTwo.skip } : { env: queuedTwo.repo.env }));
  if (queuedTwo.repo) await queuedTwo.repo.close();
}


// B17. Trusting one publisher trusts only that one: after "Trust & install"
// for Acme's app, Globex's app, which App Manager says nobody trusts yet,
// still has Basecamp's gate ask and offer to trust Globex before anything of
// it downloads; a cancel installs and fetches nothing. Acme's other app then
// reads as trusted in App Manager's details.
let twoPublishers;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-publishers-"));
  const keysDir = join(dir, "keys");
  mkdirSync(keysDir);
  const signed = (name, displayName, key, signer) => {
    if (!existsSync(join(keysDir, `${key}.jwk`))) makeSigningKey(keysDir, key);
    return signLgx(makeLgx({ outFile: join(dir, `${name}-1.0.0.lgx`), name, version: "1.0.0", displayName,
                             variant: process.env.LGX_VARIANT }), { keysDir, key, signer });
  };
  twoPublishers = { repo: await serveRepository(dir, [
    signed("acme_app", "Acme App", "acme", "Acme"),
    signed("acme_tool", "Acme Tool", "acme", "Acme"),
    signed("globex_app", "Globex App", "globex", "Globex"),
  ], { name: "publishers-repo", displayName: "Publishers Repo" }) };
} catch (e) {
  twoPublishers = { skip: `no signed local HTTPS repository: ${e.message}` };
}
results.push(await runTest("two publishers: trusting one, the gate still asks about the other",
  async ({ app, userDir, note }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(twoPublishers.repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    const fetched = (name) =>
      JSON.stringify(twoPublishers.repo.requests.filter((p) => p.includes(name) && p.endsWith(".lgx")));
    const openDetails = async (name, line) => {
      const tile = await app.requireObject(`appManager.app.${name}`, APP_MANAGER_WAIT_MS);
      await app.send("callMethod", { objectId: tile.id, method: "clicked" });
      await app.waitFor(async () => {
        assertEq(await app.evalOn(await app.requireObject("appManager.details.name"), "text"),
                 name === "acme_app" ? "Acme App" : name === "acme_tool" ? "Acme Tool" : "Globex App",
                 "the details shown");
        assertEq(await app.evalOn(await app.requireObject("trust.lineWords"), "text"), line,
                 `${name}'s signer line`);
      }, { timeout: 30000, interval: 300, description: `${name}'s details to say who signed it` });
    };
    const openGate = async (name) => {
      await clickDetailsInstall(app);
      const gate = await app.requireObject(INSTALL_GATE);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(gate, "visible"), true, `${INSTALL_GATE} visible`);
        assertEq(await app.evalOn(gate, "moduleName"), name, "the gate's package");
      }, { timeout: 30000, interval: 300, description: `the install gate to open for ${name}` });
      const trustAndConfirm = await app.requireObject(`${INSTALL_GATE}.trustAndConfirm`);
      await app.waitFor(async () => {
        assertEq(await app.evalOn(trustAndConfirm, "visible && enabled"), true, "Trust & install offered");
      }, { timeout: 30000, interval: 300, description: `the gate's trust check for ${name}` });
      note(`${name}: ${(await gateTexts(app, gate)).body}`);
      return trustAndConfirm;
    };

    // Acme's app: asked, Acme trusted, installed.
    await openDetails("acme_app", "Signed by a publisher you don't trust yet");
    const trustAcme = await openGate("acme_app");
    assertEq(fetched("acme_app"), "[]", "acme_app fetched before Basecamp answered");
    await app.send("callMethod", { objectId: trustAcme.id, method: "clicked" });
    await waitGateHidden(app, 15000);
    await app.requireObject("sidebar.app.acme_app", 60000);

    // Globex's app, nobody trusts: still asked, offered for trust, nothing fetched.
    await openDetails("globex_app", "Signed by a publisher you don't trust yet");
    await openGate("globex_app");
    assertEq(fetched("globex_app"), "[]", "globex_app fetched before Basecamp answered");
    const cancel = await app.requireObject(`${INSTALL_GATE}.cancel`);
    await app.send("callMethod", { objectId: cancel.id, method: "clicked" });
    await waitGateHidden(app, 5000);
    await expectAbsent(app, "sidebar.app.globex_app", 3000);
    assertEq(fetched("globex_app"), "[]", "globex_app fetched after a cancel");
    if (existsSync(join(userDir, "plugins", "globex_app"))) throw new Error("globex_app installed after a cancel");

    // Acme is trusted now, in App Manager's details too.
    await openDetails("acme_tool", "Signed by Acme");
  }, twoPublishers.skip ? { skip: twoPublishers.skip } : { env: twoPublishers.repo.env }));
if (twoPublishers.repo) await twoPublishers.repo.close();

// B18. Approved for its turn, but what it was planned over changed before
// then: one of its packages turned up on disk, as another app's install
// would put it. At its turn Basecamp asks again, and what the person
// approves then is what installs. (App Manager itself doesn't let an app ask
// while another install brings a package it needs.)
let changedUnder;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-changed-"));
  const lgx = (name, extra) => makeLgx({ outFile: join(dir, `${name}-1.0.0.lgx`), name, version: "1.0.0",
                                         variant: process.env.LGX_VARIANT, ...extra });
  changedUnder = { repo: await serveRepository(dir, [
    lgx("first_app", { displayName: "First App", dependencies: ["first_module"] }),
    lgx("first_module", { type: "core" }),
    lgx("second_app", { displayName: "Second App", dependencies: ["second_module"] }),
    lgx("second_module", { type: "core" }),
  ], { name: "changed-repo", displayName: "Changed Repo", hold: ["/first_module-1.0.0.lgx"] }) };
} catch (e) {
  changedUnder = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("asked again: what an approval for later was planned over changed",
  async ({ app, userDir }) => {
    const { repo } = changedUnder;
    const { gate, approve } = await secondWhileTheFirstDownloads(app, repo, { held: "/first_module-1.0.0.lgx" });
    await approve();
    writeInstalledPlugin(userDir, { name: "second_module", type: "core", version: "0.9.0" });

    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "second_app", "the gate asking again");
    }, { timeout: 30000, interval: 300, description: "Basecamp to ask about second_app again" });
    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: "second_app's trust check" });
    await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
    await waitGateHidden(app, 15000);
    await app.requireObject("sidebar.app.second_app", 60000);
  }, changedUnder.skip ? { skip: changedUnder.skip } : { env: changedUnder.repo.env }));
if (changedUnder.repo) await changedUnder.repo.close();

// Package Manager's Install for `name`: its details opened by name, then
// their row's action, as the person's click on it.
async function installFromPackageManager(app, name) {
  const store = await app.requireObject("pmui.BackendStore", APP_MANAGER_WAIT_MS);
  await app.waitFor(async () => {
    await app.evalOn(store, `showDetailsForName(${JSON.stringify(name)})`);
    assertEq(await app.evalOn(store, `selectedRow ? selectedRow.name : ""`), name, "the open package");
  }, { timeout: 30000, interval: 300, description: `Package Manager to list ${name}` });
  // 0: PackageManagerUi.Install.
  await app.evalOn(store, "(runSelectedAction(0), 'sent')");
  return store;
}

// Waits for the install gate to ask about `name`, then approves it.
async function approveGate(app, gate, name) {
  await app.waitFor(async () => {
    assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), name, "the install gate");
  }, { timeout: 30000, interval: 300, description: `the install gate for ${name}` });
  const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
  }, { timeout: 30000, interval: 300, description: `${name}'s trust check` });
  await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
  await waitGateHidden(app, 15000);
}

// first_app, its first_module held on its way, and second_app; `more`
// ({name: {displayName, dependencies, type}}) adds packages, or replaces one.
async function heldFirstRepo(prefix, more = {}) {
  const dir = mkdtempSync(join(tmpdir(), `basecamp-lifecycle-${prefix}-`));
  const lgx = (name, extra) => makeLgx({ outFile: join(dir, `${name}-1.0.0.lgx`), name, version: "1.0.0",
                                         variant: process.env.LGX_VARIANT, ...extra });
  const packages = {
    first_app: { displayName: "First App", dependencies: ["first_module"] },
    first_module: { type: "core" },
    second_app: { displayName: "Second App" },
    ...more,
  };
  return serveRepository(dir, Object.entries(packages).map(([name, extra]) => lgx(name, extra)),
                         { name: `${prefix}-repo`, displayName: "Held Repo", hold: ["/first_module-1.0.0.lgx"] });
}

// B19. Package Manager's own queue through the same gate: a second Install
// while its first is on its way is asked about at once, waits Queued with
// nothing fetched, and installs at its turn without asking again. B16 is App
// Manager's; this is Package Manager's wiring of the same library.
let pmQueued;
try {
  pmQueued = { repo: await heldFirstRepo("pm-queued") };
} catch (e) {
  pmQueued = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("Package Manager queued: a second Install is asked about at once and installs in turn",
  async ({ app }) => {
    const { repo } = pmQueued;
    const fetched = (name) => repo.requests.filter((p) => p.includes(name) && p.endsWith(".lgx")).length;
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await openPackageManager(app);
    const gate = await app.requireObject(INSTALL_GATE);

    await installFromPackageManager(app, "first_app");
    await approveGate(app, gate, "first_app");
    await app.waitFor(async () => {
      assertEq(repo.requests.includes("/first_module-1.0.0.lgx"), true, "first_module asked for");
    }, { timeout: 30000, interval: 300, description: "the first's download to start" });

    const store = await installFromPackageManager(app, "second_app");
    await approveGate(app, gate, "second_app");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(store, "selectedRow ? selectedRow.queued === true : false"), true,
               "second_app's row queued");
    }, { timeout: 10000, interval: 200, description: "second_app to say it is queued" });
    assertEq(fetched("second_app"), 0, "second_app fetched while queued");

    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    const { gateShown } = await installedNotingTheGate(app, gate, "second_app");
    assertEq(gateShown, false, "Basecamp asking again at its turn");
  }, pmQueued.skip ? { skip: pmQueued.skip } : { env: pmQueued.repo.env }));
if (pmQueued.repo) await pmQueued.repo.close();

// B20. Each installer has its own queue; Basecamp's is the one they share.
// Package Manager's Install while App Manager's is on its way is asked about
// at once, but approved for later: it says Queued, nothing of it is fetched
// until App Manager's change is on disk, and then it installs without
// asking again.
let acrossApps;
try {
  acrossApps = { repo: await heldFirstRepo("across-apps") };
} catch (e) {
  acrossApps = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("across apps: Package Manager's Install waits for App Manager's change",
  async ({ app, userDir }) => {
    const { repo } = acrossApps;
    const fetched = (name) => repo.requests.filter((p) => p.includes(name) && p.endsWith(".lgx")).length;
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    const gate = await app.requireObject(INSTALL_GATE);
    const tile = await app.requireObject("appManager.app.first_app", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app);
    await approveGate(app, gate, "first_app");
    await app.waitFor(async () => {
      assertEq(repo.requests.includes("/first_module-1.0.0.lgx"), true, "first_module asked for");
    }, { timeout: 30000, interval: 300, description: "App Manager's download to start" });

    await openPackageManager(app);
    const store = await installFromPackageManager(app, "second_app");
    await approveGate(app, gate, "second_app");
    // Waiting, it says so: its row said Install, and Install did nothing.
    await app.waitFor(async () => {
      assertEq(await app.evalOn(store, "selectedRow ? selectedRow.queued === true : false"), true,
               "second_app's row queued");
    }, { timeout: 10000, interval: 200, description: "second_app to say it is queued" });
    for (const start = Date.now(); Date.now() - start < 5000;) {
      assertEq(fetched("second_app"), 0, "second_app fetched during App Manager's change");
      await new Promise((r) => setTimeout(r, 250));
    }
    if (existsSync(join(userDir, "plugins", "second_app")))
      throw new Error("second_app installed during App Manager's change");

    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    const { gateShown } = await installedNotingTheGate(app, gate, "second_app");
    assertEq(gateShown, false, "Basecamp asking again once App Manager's change was made");
  }, acrossApps.skip ? { skip: acrossApps.skip } : { env: acrossApps.repo.env }));
if (acrossApps.repo) await acrossApps.repo.close();

// B21. Cancelling an install that waited its turn ends no change: App
// Manager's first install still downloads, so Package Manager's Install is
// approved for later and fetches nothing until it is in. The cancel used to
// say App Manager's change ended, and Package Manager's install started
// beside the first.
let cancelQueued;
try {
  cancelQueued = { repo: await heldFirstRepo("cancel-queued", { third_app: { displayName: "Third App" } }) };
} catch (e) {
  cancelQueued = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("cancel queued: cancelling a waiting install keeps the change before it",
  async ({ app, userDir }) => {
    const { repo } = cancelQueued;
    const fetched = (name) => repo.requests.filter((p) => p.includes(name) && p.endsWith(".lgx")).length;
    const { gate } = await secondWhileTheFirstDownloads(app, repo, { held: "/first_module-1.0.0.lgx" });
    const cancel = await app.requireObject(`${INSTALL_GATE}.cancel`);
    await app.send("callMethod", { objectId: cancel.id, method: "clicked" });
    await waitGateHidden(app, 5000);

    await openPackageManager(app);
    const store = await installFromPackageManager(app, "third_app");
    await approveGate(app, gate, "third_app");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(store, "selectedRow ? selectedRow.queued === true : false"), true,
               "third_app's row queued");
    }, { timeout: 10000, interval: 200, description: "third_app to say it is queued" });
    for (const start = Date.now(); Date.now() - start < 5000;) {
      assertEq(fetched("third_app"), 0, "third_app fetched during App Manager's change");
      await new Promise((r) => setTimeout(r, 250));
    }

    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    await app.requireObject("sidebar.app.third_app", 60000);
    assertEq(fetched("second_app"), 0, "second_app fetched after its cancel");
    if (existsSync(join(userDir, "plugins", "second_app"))) throw new Error("second_app installed after its cancel");
  }, cancelQueued.skip ? { skip: cancelQueued.skip } : { env: cancelQueued.repo.env }));
if (cancelQueued.repo) await cancelQueued.repo.close();

// B22. Approved once the change before it is made, on a plan made while it
// was: Package Manager's second_app needs shared_module, which App Manager's
// first_app brings. Its dialog opens while that downloads, the first comes
// in meanwhile, and the approval made after is checked again: shared_module
// is installed now, so the person is asked again, on what is there. It used
// to go ahead on the plan the dialog was opened with.
let doneWhileOpen;
try {
  doneWhileOpen = { repo: await heldFirstRepo("done-while-open", {
    first_app: { displayName: "First App", dependencies: ["first_module", "shared_module"] },
    second_app: { displayName: "Second App", dependencies: ["shared_module"] },
    shared_module: { type: "core" },
  }) };
} catch (e) {
  doneWhileOpen = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("done while open: an approval made after the change before it is checked again",
  async ({ app, log }) => {
    const { repo } = doneWhileOpen;
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    const gate = await app.requireObject(INSTALL_GATE);
    const tile = await app.requireObject("appManager.app.first_app", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app);
    await approveGate(app, gate, "first_app");
    await app.waitFor(async () => {
      assertEq(repo.requests.includes("/first_module-1.0.0.lgx"), true, "first_module asked for");
    }, { timeout: 30000, interval: 300, description: "App Manager's download to start" });

    await openPackageManager(app);
    await installFromPackageManager(app, "second_app");
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "second_app", "the install gate");
    }, { timeout: 30000, interval: 300, description: "the install gate for second_app" });
    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "second_app", "second_app's dialog still open");
    // Asked again at once, maybe before the gate is seen hidden: the log says.
    const confirm = await app.requireObject(`${INSTALL_GATE}.confirm`);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(confirm, "enabled"), true, "Install enabled");
    }, { timeout: 30000, interval: 300, description: "second_app's trust check" });
    await app.send("callMethod", { objectId: confirm.id, method: "clicked" });
    await app.waitFor(async () => {
      assertEq(/changed since second_app was approved; asking again/.test(log()), true, "asked again");
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "second_app", "the gate asking again");
    }, { timeout: 30000, interval: 300, description: "Basecamp to ask about second_app again" });
    await approveGate(app, gate, "second_app");
    await app.requireObject("sidebar.app.second_app", 60000);
  }, doneWhileOpen.skip ? { skip: doneWhileOpen.skip } : { env: doneWhileOpen.repo.env }));
if (doneWhileOpen.repo) await doneWhileOpen.repo.close();

// B23. Approved for its turn, then something that depends on a package its
// plan replaces turns up on disk: second_app's plan upgrades shared_module,
// and other_module, installed meanwhile, runs on it. The person was never
// told the plan closes it, or may break it, so at its turn Basecamp asks
// again. Only the planned packages' own releases used to be compared.
let newDependent;
try {
  newDependent = { repo: await heldFirstRepo("new-dependent", {
    second_app: { displayName: "Second App", dependencies: ["shared_module"] },
    shared_module: { type: "core" },
  }) };
} catch (e) {
  newDependent = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("new dependent: an approval for later is asked again once something new runs on its plan",
  async ({ app, userDir }) => {
    const { repo } = newDependent;
    const { gate, approve } = await secondWhileTheFirstDownloads(app, repo, { held: "/first_module-1.0.0.lgx" });
    await approve();
    writeInstalledPlugin(userDir, { name: "other_module", type: "core", version: "1.0.0",
                                    dependencies: ["shared_module"] });

    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(gate, "visible ? moduleName : ''"), "second_app", "the gate asking again");
    }, { timeout: 30000, interval: 300, description: "Basecamp to ask about second_app again" });
    await approveGate(app, gate, "second_app");
    await app.requireObject("sidebar.app.second_app", 60000);
  }, newDependent.skip ? { skip: newDependent.skip }
     : { env: newDependent.repo.env,
         seed: (userDir) => writeInstalledPlugin(userDir, { name: "shared_module", type: "core", version: "0.9.0" }) }));
if (newDependent.repo) await newDependent.repo.close();

// B24. basecamp#534: Settings → Package Repositories → Refresh fetches every
// repository's index again. The downloader serves them from a cache until
// asked, and Refresh used to re-read only the repository list, so a newer
// release never showed. Now App Manager offers the Upgrade.
let refreshed = null;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-refresh-"));
  const lgxDir = join(dir, "lgx");
  mkdirSync(lgxDir);
  const pkg = (file, version) => makeLgx({
    outFile: join(lgxDir, file), name: "refresh_app", version, variant: process.env.LGX_VARIANT });
  refreshed = { repo: await serveRepository(join(dir, "repo"), [pkg("refresh_app-1.0.0.lgx", "1.0.0")]),
                newer: pkg("refresh_app-1.1.0.lgx", "1.1.0") };
} catch (e) {
  refreshed = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("refresh: Settings' Refresh fetches the indexes again, so a newer release shows",
  async ({ app }) => {
    const { repo, newer } = refreshed;
    const indexReads = () => repo.requests.filter((path) => path === "/index.json").length;
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);

    const tile = await app.requireObject("appManager.app.refresh_app", APP_MANAGER_WAIT_MS);
    await app.send("callMethod", { objectId: tile.id, method: "clicked" });
    await clickDetailsInstall(app);
    const gate = await app.requireObject(INSTALL_GATE);
    await approveGate(app, gate, "refresh_app");
    await app.requireObject("sidebar.app.refresh_app", 60000);

    repo.republish(newer);
    const before = indexReads();
    await app.click("Settings", sidebarSection);
    await app.waitFor(async () => { await app.click("Package Repositories", { exact: true, type: "LogosItemDelegate" }); },
      { timeout: 10000, interval: 500, description: "the Settings sections" });
    const refresh = await app.requireObject("repositories.refreshButton", 10000);
    await app.send("callMethod", { objectId: refresh.id, method: "clicked" });
    const done = await app.requireObject("repositories.refreshedAt", 10000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(done, "visible"), true, "Refresh says when it answered");
    }, { timeout: 60000, interval: 300, description: "the refresh to finish" });
    if (indexReads() <= before) throw new Error("Refresh fetched no index");

    await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
    await app.evalOn(await app.requireObject("appManager.app.refresh_app"), "openDetails()");
    const action = await app.requireObject("appManager.details.action", 30000);
    await app.waitFor(async () => {
      assertEq(await app.evalOn(action, "visible ? text : ''"), "Upgrade", "the details page's action");
    }, { timeout: 60000, interval: 500, description: "the newer release to show as Upgrade" });
  }, refreshed.skip ? { skip: refreshed.skip } : { env: refreshed.repo.env }));
if (refreshed.repo) await refreshed.repo.close();

// B25. basecamp#593: an Uninstall while an install is on its way is asked
// about at once, as an install is: Basecamp's dialog shows while the first
// app downloads, and nothing goes until that install is in. It used to wait,
// unseen, until then, so the click seemed to do nothing; and once approved,
// its tile said nothing either. Now it says "Uninstall queued". At its turn it
// goes without asking again, as nothing it was planned over changed.
let uninstallQueued;
try {
  uninstallQueued = { repo: await heldFirstRepo("uninstall-queued") };
} catch (e) {
  uninstallQueued = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("queued uninstall: asked about at once, removed at its turn",
  async ({ app, userDir }) => {
    const { repo } = uninstallQueued;
    await firstOnItsWay(app, repo, { held: "/first_module-1.0.0.lgx" });

    // Asked while first_app downloads.
    const dialog = await askToUninstall(app, "leaving_app");
    assertEq(await app.evalOn(dialog, "JSON.stringify(plan.batch)"),
             JSON.stringify(["leaving_app", "leaving_dep"]), "what it removes");
    await confirmUninstall(app, dialog);
    assertEq(hasPlugin(userDir, "leaving_app"), true, "leaving_app installed before its turn");
    // Its tile says so till then: nothing did, and the click seemed lost.
    await app.waitFor(async () => {
      assertEq(await badgeOf(app, "leaving_app"), "Uninstall queued", "leaving_app's tile");
    }, { timeout: 10000, interval: 200, description: "leaving_app to say its uninstall is queued" });

    // Its turn: gone, with nothing asked again.
    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    let askedAgain = false;
    await app.waitFor(async () => {
      askedAgain = askedAgain || await app.evalOn(dialog, "visible");
      assertEq(hasPlugin(userDir, "leaving_app") || hasPlugin(userDir, "leaving_dep"), false,
               "leaving_app or leaving_dep installed");
    }, { timeout: 60000, interval: 250, description: "leaving_app and leaving_dep to be removed" });
    assertEq(askedAgain, false, "Basecamp asking again at its turn");
  }, uninstallQueued.skip ? { skip: uninstallQueued.skip }
     : { env: uninstallQueued.repo.env, seed: leavingApp }));
if (uninstallQueued.repo) await uninstallQueued.repo.close();

// B26. The same, but something that runs on a package it removes turns up
// meanwhile: other_app, on leaving_dep. The person was told leaving_dep goes
// and nothing else closes, so at its turn Basecamp asks again, with the plan
// read now: leaving_dep stays, as other_app needs it.
let uninstallChanged;
try {
  uninstallChanged = { repo: await heldFirstRepo("uninstall-changed") };
} catch (e) {
  uninstallChanged = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("queued uninstall: asked again once something new runs on its plan",
  async ({ app, userDir, log }) => {
    const { repo } = uninstallChanged;
    await firstOnItsWay(app, repo, { held: "/first_module-1.0.0.lgx" });
    const dialog = await askToUninstall(app, "leaving_app");
    assertEq(await app.evalOn(dialog, "JSON.stringify(plan.batch)"),
             JSON.stringify(["leaving_app", "leaving_dep"]), "what it removes");
    await confirmUninstall(app, dialog);
    writeInstalledPlugin(userDir, { name: "other_app", dependencies: ["leaving_dep"] });

    repo.release("/first_module-1.0.0.lgx");
    await app.requireObject("sidebar.app.first_app", 60000);
    await uninstallPlanShown(app, 60000);
    assertEq(/changed since leaving_app was approved; asking again/.test(log()), true, "asked again");
    assertEq(await app.evalOn(dialog, "JSON.stringify(plan.batch)"), JSON.stringify(["leaving_app"]),
             "what it removes now");
    assertEq(hasPlugin(userDir, "leaving_app"), true, "leaving_app installed before the answer");
    await confirmUninstall(app, dialog);
    await app.waitFor(async () => {
      assertEq(hasPlugin(userDir, "leaving_app"), false, "leaving_app installed");
    }, { timeout: 60000, interval: 300, description: "leaving_app to be removed" });
    assertEq(hasPlugin(userDir, "leaving_dep"), true, "leaving_dep installed");
  }, uninstallChanged.skip ? { skip: uninstallChanged.skip }
     : { env: uninstallChanged.repo.env, seed: leavingApp }));
if (uninstallChanged.repo) await uninstallChanged.repo.close();

// ---------------------------------------------------------------------------
// State matrix: each way App Manager and Package Manager change what is
// installed, and what each screen shows before, while its download is on its
// way, and after. mx_app (1.0.0, 2.0.0) runs on mx_module (1.0.0, 1.1.0).

async function matrixRepo(prefix, hold = []) {
  const dir = mkdtempSync(join(tmpdir(), `basecamp-matrix-${prefix}-`));
  const lgx = (name, version, extra = {}) => makeLgx({
    outFile: join(dir, `${name}-${version}.lgx`), name, version, variant: process.env.LGX_VARIANT, ...extra });
  const files = {
    app1: lgx("mx_app", "1.0.0", { displayName: "Matrix App", dependencies: ["mx_module"] }),
    app2: lgx("mx_app", "2.0.0", { displayName: "Matrix App", dependencies: ["mx_module"] }),
    mod1: lgx("mx_module", "1.0.0", { type: "core" }),
    mod2: lgx("mx_module", "1.1.0", { type: "core" }),
  };
  const repo = await serveRepository(dir, Object.values(files),
                                     { name: `${prefix}-repo`, displayName: "Matrix Repo", hold });
  return { dir, repo, files };
}

// A finder for a descendant by objectName, inside evalOn.
const FIND_CHILD = `const findChild = (node, name) => {
  if (!node) return null;
  if (node.objectName === name) return node;
  const kids = node.children;
  for (let i = 0; kids && i < kids.length; i += 1) { const f = findChild(kids[i], name); if (f) return f; }
  return null; };`;

async function shownText(app, objectName, expr = "text") {
  const item = await app.findByObjectName(objectName);
  if (!item) return "(none)";
  return app.evalOn(item, `visible ? ${expr} : "(hidden)"`);
}

// What App Manager shows of `name`: its tile, and its open details' action,
// footer, buttons and each package row's state.
async function appManagerShows(app, name, packages) {
  const shown = { tile: await badgeOf(app, name) || "(no badge)" };
  shown.action = await shownText(app, "appManager.details.action", "text + (enabled ? '' : ' [off]')");
  shown.footer = await shownText(app, "appManager.details.footer");
  shown.banner = await shownText(app, "appManager.details.resolutionBanner", "message");
  shown.open = await shownText(app, "appManager.details.open", "enabled ? 'Open' : 'Open [off]'");
  shown.uninstall = await shownText(app, "appManager.details.uninstall", "'Uninstall'");
  for (const pkg of packages) {
    const row = await app.findByObjectName(`appManager.details.package.${pkg}`);
    shown[pkg] = row ? await app.evalOn(row, `(() => { ${FIND_CHILD}
      const state = findChild(this, "packageRow.state");
      return state && state.visible ? state.text : "(no state)"; })()`) : "(no row)";
  }
  return shown;
}

// What Package Manager's table shows of `name`: its row's action pill.
async function packageManagerShows(app, name) {
  const list = await app.requireObject("pmui.packageList", PMUI_WAIT_MS);
  const read = () => app.evalOn(list, `(() => {
    const walk = (n) => {
      if (!n) return null;
      if (n.objectName === "pmui.ActionPill" && n.modelData && n.modelData.name === ${JSON.stringify(name)})
        return n;
      const kids = n.children;
      for (let i = 0; kids && i < kids.length; i += 1) { const f = walk(kids[i]); if (f) return f; }
      return null; };
    const pill = walk(this);
    return pill ? pill.contentItem.text + (pill.runnable ? "" : " [off]") : "(no pill)"; })()`);
  // The row comes once the catalog is read: a look before then found none.
  let pill = await read();
  for (const end = Date.now() + 15000; pill === "(no pill)" && Date.now() < end; pill = await read())
    await new Promise((r) => setTimeout(r, 300));
  return { pill };
}

// Selects `name` in Package Manager, as a click on its row does.
async function selectInPackageManager(app, name) {
  const store = await app.requireObject("pmui.BackendStore", PMUI_WAIT_MS);
  await app.waitFor(async () => {
    await app.evalOn(store, `showDetailsForName(${JSON.stringify(name)})`);
    assertEq(await app.evalOn(store, `selectedRow ? selectedRow.name : ""`), name, "the open package");
  }, { timeout: 30000, interval: 300, description: `Package Manager to select ${name}` });
  return store;
}

async function openMatrixAppManager(app, repo, name) {
  const greeting = await app.requireObject("welcomePage.greeting");
  await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
  await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
  await app.evalOn(greeting, `backend.setCurrentActiveSectionIndex(1)`);
  const tile = await app.requireObject(`appManager.app.${name}`, APP_MANAGER_WAIT_MS);
  // The repository's row: a copy that is none of its releases is listed
  // under "local" too.
  await app.evalOn(tile, `detailsRequested(${JSON.stringify(name)}, ${JSON.stringify(repo.url)})`);
  await app.requireObject("appManager.details.action", 30000);
  // The catalogue's rows and what is on disk settle first.
  await new Promise((r) => setTimeout(r, 1500));
}

async function openMatrixPackageManager(app, repo) {
  const greeting = await app.requireObject("welcomePage.greeting");
  await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
  await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(repo.url)})`);
  await openPackageManager(app);
  await new Promise((r) => setTimeout(r, 1500));
}

// Clicks `objectName` once it is visible and enabled.
async function clickWhenReady(app, objectName) {
  const button = await app.requireObject(objectName, 30000);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(button, "visible && enabled"), true, `${objectName} ready`);
  }, { timeout: 30000, interval: 300, description: `${objectName} to be ready` });
  await app.send("callMethod", { objectId: button.id, method: "clicked" });
}

// Approves Basecamp's install or upgrade dialog, whichever opened.
async function approveChange(app) {
  let mode = "";
  await app.waitFor(async () => {
    for (const m of ["installGate", "upgradeCascade"]) {
      const d = await app.findByObjectName(`confirmationDialog.${m}`);
      if (d && await app.evalOn(d, "visible")) { mode = m; return; }
    }
    throw new Error("no install or upgrade dialog");
  }, { timeout: 30000, interval: 300, description: "Basecamp's install or upgrade dialog" });
  const confirm = await app.requireObject(`confirmationDialog.${mode}.confirm`);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(confirm, "enabled"), true, "the dialog's confirm enabled");
  }, { timeout: 30000, interval: 300, description: "the dialog's checks" });
  const trust = await app.findByObjectName(`confirmationDialog.${mode}.trustAndConfirm`);
  const button = trust && await app.evalOn(trust, "visible && enabled") ? trust : confirm;
  await app.send("callMethod", { objectId: button.id, method: "clicked" });
  const dialog = await app.requireObject(`confirmationDialog.${mode}`);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(dialog, "visible"), false, "the dialog visible");
  }, { timeout: 15000, interval: 300, description: "the dialog to close" });
  return mode;
}

const onDiskVersion = (userDir, name) => {
  for (const where of ["plugins", "modules"]) {
    const path = join(userDir, where, name, "manifest.json");
    if (existsSync(path)) return JSON.parse(readFileSync(path, "utf-8")).version;
  }
  return "";
};

// Approves Basecamp's uninstall dialog.
async function approveUninstall(app) {
  const dialog = await uninstallPlanShown(app, 30000);
  await confirmUninstall(app, dialog);
  return "uninstallDialog";
}

// Every screen `expected` names shows what it says, or the error lists each
// that doesn't.
function assertShown(step, shown, expected) {
  if (!expected) return;
  const wrong = Object.entries(expected)
    .filter(([screen, want]) => shown[screen] !== want)
    .map(([screen, want]) => `${screen}: ${JSON.stringify(shown[screen])}, want ${JSON.stringify(want)}`);
  if (wrong.length) throw new Error(`${step}: ${wrong.join("; ")}`);
}

// Runs a change: `before`, `act` (it asks Basecamp, and `approve` says yes),
// then while `held` is on its way, then once `expect` ({name: version, "" for
// gone}) is on disk, or `done()` stops throwing. `look()` says what the
// screens show at each.
async function observeChange({ app, repo, userDir, note, look, act, held, expect = {},
                               approve = approveChange, done = null, shows = {} }) {
  const seen = {};
  const record = async (step, shown) => {
    seen[step] = shown;
    note(`${step}: ${JSON.stringify(shown)}`);
    if (typeof shown === "object") assertShown(step, shown, shows[step]);
  };
  await record("before", await look());
  await act();
  await record("dialog", await approve(app));
  if (held) {
    await app.waitFor(async () => {
      assertEq(repo.requests.includes(held), true, `${held} asked for`);
    }, { timeout: 30000, interval: 200, description: `${held} to be asked for` });
    await new Promise((r) => setTimeout(r, 1500));
    await record("onItsWay", await look());
    repo.release(held);
  }
  await app.waitFor(done || (async () => {
    for (const [name, version] of Object.entries(expect))
      assertEq(onDiskVersion(userDir, name), version, `${name} on disk`);
  }), { timeout: 60000, interval: 300, description: "the change to end" });
  await new Promise((r) => setTimeout(r, 3000));
  await record("after", await look());
  return seen;
}

const MATRIX_PACKAGES = ["mx_app", "mx_module"];
// What App Manager shows of an app on disk with nothing to change; of one
// not installed; and while what it brings is on its way.
const AM_CURRENT = { tile: "(no badge)", action: "(hidden)", footer: "(hidden)", open: "Open",
                     uninstall: "Uninstall", mx_app: "Installed", mx_module: "Installed" };
const AM_ABSENT = { tile: "(no badge)", action: "Install", open: "(hidden)", uninstall: "(hidden)",
                    mx_app: "Install", mx_module: "Install" };
const amOnItsWay = (packages, rows) => ({
  tile: "Downloading…", action: "Downloading… [off]",
  footer: `Downloading… ${packages} package${packages === 1 ? "" : "s"}…`,
  open: "(hidden)", uninstall: "(hidden)", ...rows });
const matrixCases = [
  { title: "install", hold: "/mx_module-1.1.0.lgx", seed: () => {},
    expect: { mx_app: "2.0.0", mx_module: "1.1.0" },
    shows: { before: AM_ABSENT,
             onItsWay: amOnItsWay(2, { mx_app: "Queued", mx_module: "Downloading…" }),
             after: AM_CURRENT } },
  { title: "upgrade an app", hold: "/mx_app-2.0.0.lgx",
    seed: (u, f) => { seedRelease(u, f.app1); seedRelease(u, f.mod2); },
    expect: { mx_app: "2.0.0", mx_module: "1.1.0" },
    shows: { before: { ...AM_CURRENT, tile: "Upgrade", action: "Upgrade", mx_app: "Upgrade",
                       footer: "Matrix App will be upgraded from 1.0.0 to 2.0.0." },
             onItsWay: amOnItsWay(1, { mx_app: "Downloading…", mx_module: "Installed" }),
             after: AM_CURRENT } },
  { title: "upgrade through a dependency", hold: "/mx_module-1.1.0.lgx",
    seed: (u, f) => { seedRelease(u, f.app2); seedRelease(u, f.mod1); },
    expect: { mx_app: "2.0.0", mx_module: "1.1.0" },
    shows: { before: { ...AM_CURRENT, tile: "Upgrade", action: "Upgrade", mx_module: "Upgrade",
                       footer: "1 out of 1 required package dependencies have become outdated, please "
                             + "update your dependencies to be able to use the Matrix App application." },
             onItsWay: amOnItsWay(1, { mx_app: "Installed", mx_module: "Downloading…" }),
             after: AM_CURRENT } },
  { title: "downgrade", hold: "/mx_app-1.0.0.lgx", pick: "1.0.0",
    seed: (u, f) => { seedRelease(u, f.app2); seedRelease(u, f.mod2); },
    expect: { mx_app: "1.0.0", mx_module: "1.1.0" },
    shows: { before: AM_CURRENT,
             picked: { ...AM_CURRENT, action: "Downgrade", mx_app: "Downgrade",
                       footer: "Matrix App will be downgraded from 2.0.0 to 1.0.0." },
             onItsWay: amOnItsWay(1, { mx_app: "Downloading…", mx_module: "Installed" }),
             // 1.0.0 still picked, and on disk: nothing to change there; the
             // tile offers the newest.
             after: { ...AM_CURRENT, tile: "Upgrade" } } },
  { title: "reinstall", hold: "/mx_app-2.0.0.lgx",
    // The same version, another build: what a repository republishing it serves.
    seed: (u, f) => { writeInstalledPlugin(u, { name: "mx_app", version: "2.0.0", displayName: "Matrix App",
                                                dependencies: ["mx_module"], description: "another build" });
                      seedRelease(u, f.mod2); },
    expect: { mx_app: "2.0.0", mx_module: "1.1.0" },
    shows: { before: { ...AM_CURRENT, tile: "Reinstall", action: "Reinstall", mx_app: "Reinstall",
                       footer: "Matrix App will be reinstalled." },
             onItsWay: amOnItsWay(1, { mx_app: "Downloading…", mx_module: "Installed" }),
             after: AM_CURRENT } },
  { title: "uninstall", click: "appManager.details.uninstall", approve: approveUninstall,
    seed: (u, f) => { seedRelease(u, f.app2); seedRelease(u, f.mod2); },
    expect: { mx_app: "", mx_module: "" },
    shows: { before: AM_CURRENT, after: AM_ABSENT } },
  { title: "failed download", missing: "mx_module-1.1.0.lgx", seed: () => {},
    done: (app) => async () => assertEq(await badgeOf(app, "mx_app"), "Failed", "mx_app's tile"),
    // The package that didn't come says so too.
    shows: { before: AM_ABSENT,
             after: { tile: "Failed", action: "Retry", open: "(hidden)", uninstall: "(hidden)",
                      mx_app: "Retry", mx_module: "Retry" } } },
];
for (const c of matrixCases) {
  let ctx;
  try {
    ctx = await matrixRepo(c.title.replace(/\W+/g, "-"), c.hold ? [c.hold] : []);
    if (c.missing) rmSync(join(ctx.dir, "www", c.missing));
  } catch (e) {
    ctx = { skip: `no local HTTPS repository: ${e.message}` };
  }
  results.push(await runTest(`matrix: App Manager ${c.title}`, async ({ app, userDir, note }) => {
    await openMatrixAppManager(app, ctx.repo, "mx_app");
    const look = () => appManagerShows(app, "mx_app", MATRIX_PACKAGES);
    await observeChange({ app, repo: ctx.repo, userDir, note, look, held: c.hold, expect: c.expect,
      approve: c.approve, done: c.done && c.done(app), shows: c.shows,
      act: async () => {
        if (c.pick) {
          await pickVersion(app, await app.requireObject("appManager.details.package.mx_app"), c.pick);
          await new Promise((r) => setTimeout(r, 1000));
          const picked = await look();
          note(`picked: ${JSON.stringify(picked)}`);
          assertShown("picked", picked, c.shows.picked);
        }
        await clickWhenReady(app, c.click || "appManager.details.action");
      } });
  }, ctx.skip ? { skip: ctx.skip } : { env: ctx.repo.env, seed: (u) => c.seed(u, ctx.files) }));
  if (ctx.repo) await ctx.repo.close();
}

// L15. The plan's number, continuing after the trust tests (L8-L14); the
// matrix tests around it carry none. A catalog install with no network: the
// repository's host stops answering once App Manager has read the catalog and
// shows the app, so every request the install makes is refused at connect.
// "failed download" above is a server that answers 404; this one answers
// nothing. The install must end, and say so: the tile "Failed", the action
// "Retry", nothing installed, nothing left on disk, no dialog left open.
//
// The reason for the failure is not asserted from App Manager: its QML is a
// flake input, not in this tree, and no object the tests know there is known
// to carry it. What its footer and banner read is only noted. Basecamp's own
// "Install Failed" notice is in this tree: where it is open, it must say why.
const connectTo = (port) => new Promise((done) => {
  const socket = tcpConnect({ host: "127.0.0.1", port });
  socket.setTimeout(3000);
  socket.once("connect", () => { socket.destroy(); done("accepted"); });
  socket.once("timeout", () => { socket.destroy(); done("no answer"); });
  socket.once("error", (e) => done(e.code || e.message));
});
const entriesLike = (dir, prefix) =>
  existsSync(dir) ? readdirSync(dir).filter((entry) => entry.startsWith(prefix)) : [];
let noNetwork;
try {
  noNetwork = await matrixRepo("no-network", []);
} catch (e) {
  noNetwork = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("install: catalog install with no network fails visibly",
  async ({ app, userDir, note }) => {
    const { repo } = noNetwork;
    const look = () => appManagerShows(app, "mx_app", MATRIX_PACKAGES);
    await openMatrixAppManager(app, repo, "mx_app");
    const before = await look();
    note(`before: ${JSON.stringify(before)}`);
    assertShown("before", before, AM_ABSENT);

    // The host goes: its port refuses a connection before anything is asked.
    await repo.close();
    noNetwork.closed = true;
    const port = Number(new URL(repo.url).port);
    assertEq(await connectTo(port), "ECONNREFUSED", `a connection to the closed repository (port ${port})`);
    const served = repo.requests.length;
    const partial = snapshotPartialFiles(userDir);

    await clickWhenReady(app, "appManager.details.action");
    const clicked = Date.now();
    // Basecamp's dialog is approved if it opens, as the matrix does. The
    // tile must reach "Failed" within a minute of the click, and the app is
    // at no point installed.
    const badges = [];
    let approved = "";
    let failedAfter = -1;
    while (Date.now() - clicked < 60000) {
      const badge = await badgeOf(app, "mx_app");
      if (badges[badges.length - 1] !== badge) badges.push(badge);
      if (badge === "Failed") {
        failedAfter = Date.now() - clicked;
        break;
      }
      for (const name of MATRIX_PACKAGES)
        assertEq(onDiskVersion(userDir, name), "", `${name} on disk, with no network`);
      if (await app.findByObjectName("sidebar.app.mx_app"))
        throw new Error("mx_app is in the sidebar, with no network to install it from");
      for (const mode of approved ? [] : ["installGate", "upgradeCascade"]) {
        const dialog = await app.findByObjectName(`confirmationDialog.${mode}`);
        if (dialog && await app.evalOn(dialog, "visible")) {
          approved = await approveChange(app);
          break;
        }
      }
      await sleep(300);
    }
    note(`dialog: ${JSON.stringify(approved || "(none opened)")}; the tile: ${JSON.stringify(badges)}`);
    if (failedAfter < 0 || failedAfter > 60000) {
      throw new Error(`mx_app's tile did not read "Failed" within 60 s of the click: ` +
                      `it read ${JSON.stringify(badges)}`);
    }
    note(`"Failed" ${failedAfter} ms after the click`);

    // The same end state as a download that failed.
    await sleep(3000);
    const after = await look();
    note(`after: ${JSON.stringify(after)}`);
    assertShown("after", after, { tile: "Failed", action: "Retry", open: "(hidden)", uninstall: "(hidden)",
                                  mx_app: "Retry", mx_module: "Retry" });

    // Nothing was served, and nothing is on disk.
    assertEq(repo.requests.length, served, "requests the closed repository answered");
    assertEq(await connectTo(port), "ECONNREFUSED", `a connection to the closed repository (port ${port})`);
    assertEq(entriesLike(join(userDir, "plugins"), "mx_app").join(", "), "", "mx_app* under plugins");
    assertEq(entriesLike(join(userDir, "modules"), "mx_module").join(", "), "", "mx_module* under modules");
    if (await app.findByObjectName("sidebar.app.mx_app"))
      throw new Error("mx_app is in the sidebar after its install failed");
    assertNoNewPartialFiles(userDir, partial);

    // No confirmation is left open.
    for (const name of ["confirmationDialog.installGate", "confirmationDialog.upgradeCascade", "uninstallDialog"]) {
      const dialog = await app.findByObjectName(name);
      if (dialog) assertEq(await app.evalOn(dialog, "visible"), false, `${name} visible`);
    }
    // The reason, where this tree can read one.
    const notice = await app.findByObjectName(INSTALL_ERROR);
    if (notice && (await app.evalOn(notice, "visible")) === true) {
      const reason = String(await app.evalOn(notice, "errorMessage") ?? "").trim();
      if (!reason) throw new Error("Basecamp's Install Failed notice is open and gives no reason");
      note(`reason (${INSTALL_ERROR}): ${reason}`);
    } else {
      note("reason: none readable from this tree (no Install Failed notice; App Manager's QML is a flake input)");
    }
    await assertResponsive(app);
  }, noNetwork.skip ? { skip: noNetwork.skip } : { env: noNetwork.repo.env }));
if (noNetwork.repo && !noNetwork.closed) await noNetwork.repo.close();

// basecamp#595: Matrix App 2.0.0 needs an mx_module no repository has yet.
// Its tile offers no upgrade it can't make, and the details say why: the
// tile offered Upgrade, and the details only that something couldn't be
// resolved.
let blocked;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-matrix-blocked-"));
  const lgx = (name, version, extra = {}) => makeLgx({
    outFile: join(dir, `${name}-${version}.lgx`), name, version, variant: process.env.LGX_VARIANT, ...extra });
  const files = {
    app1: lgx("mx_app", "1.0.0", { displayName: "Matrix App", dependencies: ["mx_module"] }),
    app2: lgx("mx_app", "2.0.0", { displayName: "Matrix App",
                                   dependencies: [{ name: "mx_module", version: ">=2.0.0" }] }),
    mod: lgx("mx_module", "1.1.0", { type: "core" }),
  };
  blocked = { files, repo: await serveRepository(dir, Object.values(files),
                                                 { name: "blocked-repo", displayName: "Matrix Repo" }) };
} catch (e) {
  blocked = { skip: `no local HTTPS repository: ${e.message}` };
}
results.push(await runTest("matrix: App Manager upgrade a dependency can't meet says why",
  async ({ app, note }) => {
    await openMatrixAppManager(app, blocked.repo, "mx_app");
    const shown = await appManagerShows(app, "mx_app", MATRIX_PACKAGES);
    note(`shown: ${JSON.stringify(shown)}`);
    assertShown("shown", shown, {
      tile: "Can't upgrade", action: "Upgrade [off]", mx_app: "Upgrade", mx_module: "Conflict",
      banner: "Matrix App 2.0.0 needs mx_module 2.0.0 or newer. The newest in Matrix Repo is 1.1.0.",
    });
  }, blocked.skip ? { skip: blocked.skip }
     : { env: blocked.repo.env, seed: (u) => { seedRelease(u, blocked.files.app1); seedRelease(u, blocked.files.mod); } }));
// Package Manager's row says the same, and offers nothing: it offered an
// Upgrade that Basecamp's dialog then refused unexplained.
results.push(await runTest("matrix: Package Manager upgrade a dependency can't meet says so",
  async ({ app, note }) => {
    await openMatrixPackageManager(app, blocked.repo);
    const shown = await packageManagerShows(app, "mx_app");
    note(`shown: ${JSON.stringify(shown)}`);
    assertShown("shown", shown, { pill: "Can't upgrade [off]" });
  }, blocked.skip ? { skip: blocked.skip }
     : { env: blocked.repo.env, seed: (u) => { seedRelease(u, blocked.files.app1); seedRelease(u, blocked.files.mod); } }));
// Not installed, its newest can't be planned: the release picked in its
// details that can be is what installs, and then the tile says it can't
// upgrade.
results.push(await runTest("matrix: App Manager installs the release that can be planned, then can't upgrade",
  async ({ app, userDir, note }) => {
    await openMatrixAppManager(app, blocked.repo, "mx_app");
    const look = () => appManagerShows(app, "mx_app", MATRIX_PACKAGES);
    const before = await look();
    note(`before: ${JSON.stringify(before)}`);
    assertShown("before", before, { tile: "Not available", action: "Install [off]" });
    await pickVersion(app, await app.requireObject("appManager.details.package.mx_app"), "1.0.0");
    await new Promise((r) => setTimeout(r, 1000));
    const picked = await look();
    note(`picked: ${JSON.stringify(picked)}`);
    assertShown("picked", picked, { action: "Install", banner: "(hidden)", mx_app: "Install", mx_module: "Install" });
    await clickWhenReady(app, "appManager.details.action");
    note(`dialog: ${await approveChange(app)}`);
    await app.waitFor(async () => {
      assertEq(onDiskVersion(userDir, "mx_app"), "1.0.0", "mx_app on disk");
      assertEq(onDiskVersion(userDir, "mx_module"), "1.1.0", "mx_module on disk");
    }, { timeout: 60000, interval: 300, description: "the install to end" });
    await new Promise((r) => setTimeout(r, 3000));
    const after = await look();
    note(`after: ${JSON.stringify(after)}`);
    assertShown("after", after, { tile: "Can't upgrade" });
  }, blocked.skip ? { skip: blocked.skip } : { env: blocked.repo.env }));
// The Welcome page's search says of it what App Manager's tile does.
results.push(await runTest("matrix: the Welcome page's search says an upgrade a dependency can't meet can't be made",
  async ({ app, note }) => {
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
    await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(blocked.repo.url)})`);
    await app.evalOn(await app.requireObject("welcomePage.search"), `(text = "Matrix", "set")`);
    const found = await app.requireObject("welcomePage.results.apps", 30000);
    let badge = "";
    await app.waitFor(async () => {
      badge = await app.evalOn(found, `(() => {
        const walk = (n, test) => { if (!n) return null; if (test(n)) return n;
          for (let i = 0; n.children && i < n.children.length; ++i) { const f = walk(n.children[i], test); if (f) return f; }
          return null; };
        const tile = walk(this, (n) => n.appData && n.appData.name === "mx_app");
        const b = tile && walk(tile, (n) => n.objectName === "appGridStateBadge");
        return b && b.visible ? b.text : "(no badge)"; })()`);
      assertEq(badge, "Can't upgrade", "mx_app's tile");
    }, { timeout: 30000, interval: 300, description: "the Welcome page's tile for mx_app" });
    note(`badge: ${badge}`);
  }, blocked.skip ? { skip: blocked.skip }
     : { env: blocked.repo.env, seed: (u) => { seedRelease(u, blocked.files.app1); seedRelease(u, blocked.files.mod); } }));
if (blocked.repo) await blocked.repo.close();

// basecamp#608: an installed app found in the Welcome page's search opens,
// whatever version or build of it the repository has; its badge offers that.
// It went to App Manager's installer unless the two matched.
let searched;
try {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-searched-"));
  const lgx = (version) => makeLgx({ outFile: join(dir, `searched_app-${version}.lgx`), name: "searched_app",
                                     version, displayName: "Searched App", variant: process.env.LGX_VARIANT });
  // 3.0.0 is newer than anything the repository serves.
  const files = { v1: lgx("1.0.0"), v2: lgx("2.0.0"), v3: lgx("3.0.0") };
  searched = { files, repo: await serveRepository(dir, [files.v1, files.v2],
                                                  { name: "searched-repo", displayName: "Searched Repo" }) };
} catch (e) {
  searched = { skip: `no local HTTPS repository: ${e.message}` };
}
const searchedCases = [
  { installed: "an older version", badge: "Upgrade", opens: "1.0.0", seed: (u, f) => seedRelease(u, f.v1) },
  { installed: "a newer version", badge: "Downgrade", opens: "3.0.0", seed: (u, f) => seedRelease(u, f.v3) },
  { installed: "another build", badge: "Reinstall", opens: "2.0.0",
    seed: (u) => writeInstalledPlugin(u, { name: "searched_app", version: "2.0.0", displayName: "Searched App",
                                           description: "another build" }) },
];
for (const c of searchedCases) {
  results.push(await runTest(`search: an app installed at ${c.installed} opens from the Welcome page`,
    async ({ app, note }) => {
      const greeting = await app.requireObject("welcomePage.greeting");
      await app.evalOn(greeting, `backend.settings.setDownloadSource("http")`);
      await app.evalOn(greeting, `backend.settings.addRepository(${JSON.stringify(searched.repo.url)})`);
      await app.evalOn(await app.requireObject("welcomePage.search"), `(text = "Searched", "set")`);
      const found = await app.requireObject("welcomePage.results.apps", 30000);
      const onTile = (body) => app.evalOn(found, `(() => {
        const walk = (n, test) => { if (!n) return null; if (test(n)) return n;
          for (let i = 0; n.children && i < n.children.length; ++i) { const f = walk(n.children[i], test); if (f) return f; }
          return null; };
        const tile = walk(this, (n) => n.appData && n.appData.name === "searched_app");
        if (!tile) return "(no tile)";
        ${body} })()`);
      await app.waitFor(async () => {
        assertEq(await onTile(`const b = walk(tile, (n) => n.objectName === "appGridStateBadge");
                               return b && b.visible ? b.text : "(no badge)";`),
                 c.badge, "searched_app's badge");
      }, { timeout: 30000, interval: 300, description: "the Welcome page's tile for searched_app" });
      note(`clicked: ${await onTile(`tile.clicked(); return "clicked";`)}`);
      // The installed copy opens and shows itself.
      await app.waitFor(async () => {
        const loadFailed = await app.findByObjectName(LOAD_FAILED);
        if (loadFailed && (await app.evalOn(loadFailed, "visible")) === true)
          throw new Error(`searched_app failed to load: ${await app.evalOn(loadFailed, "errorMessage")}`);
        assertEq(await app.evalOn(greeting, "backend.currentVisibleApp"), "searched_app",
                 "backend.currentVisibleApp");
        await app.expectTexts([`Searched App (searched_app) v${c.opens}`]);
      }, { timeout: 30000, interval: 300, description: "searched_app to open" });
      const gate = await app.findByObjectName(INSTALL_GATE);
      if (gate) assertEq(await app.evalOn(gate, "visible"), false, `${INSTALL_GATE} visible`);
    }, searched.skip ? { skip: searched.skip }
       : { env: searched.repo.env, seed: (u) => c.seed(u, searched.files) }));
}
if (searched.repo) await searched.repo.close();

const pmCases = [
  { title: "install", hold: "/mx_module-1.1.0.lgx", seed: () => {}, expect: { mx_module: "1.1.0" },
    shows: { before: { pill: "Install" }, onItsWay: { pill: "Downloading… [off]" },
             after: { pill: "Installed [off]" } } },
  { title: "upgrade", hold: "/mx_module-1.1.0.lgx", seed: (u, f) => seedRelease(u, f.mod1),
    expect: { mx_module: "1.1.0" },
    shows: { before: { pill: "Upgrade" }, onItsWay: { pill: "Downloading… [off]" },
             after: { pill: "Installed [off]" } } },
  { title: "downgrade", hold: "/mx_module-1.0.0.lgx", pickIndex: 1, seed: (u, f) => seedRelease(u, f.mod2),
    expect: { mx_module: "1.0.0" },
    shows: { before: { pill: "Installed [off]" }, picked: { pill: "Downgrade" },
             onItsWay: { pill: "Downloading… [off]" }, after: { pill: "Installed [off]" } } },
  { title: "uninstall", uninstall: true, approve: approveUninstall, seed: (u, f) => seedRelease(u, f.mod2),
    expect: { mx_module: "" },
    shows: { before: { pill: "Installed [off]" }, after: { pill: "Install" } } },
  { title: "failed download", missing: "mx_module-1.1.0.lgx", seed: () => {},
    done: (app) => async () => assertEq((await packageManagerShows(app, "mx_module")).pill, "Retry",
                                        "mx_module's pill"),
    shows: { before: { pill: "Install" }, after: { pill: "Retry" } } },
];
for (const c of pmCases) {
  let ctx;
  try {
    ctx = await matrixRepo(`pm-${c.title.replace(/\W+/g, "-")}`, c.hold ? [c.hold] : []);
    if (c.missing) rmSync(join(ctx.dir, "www", c.missing));
  } catch (e) {
    ctx = { skip: `no local HTTPS repository: ${e.message}` };
  }
  results.push(await runTest(`matrix: Package Manager ${c.title}`, async ({ app, userDir, note }) => {
    await openMatrixPackageManager(app, ctx.repo);
    const look = () => packageManagerShows(app, "mx_module");
    await observeChange({ app, repo: ctx.repo, userDir, note, look, held: c.hold, expect: c.expect,
      approve: c.approve, done: c.done && c.done(app), shows: c.shows,
      act: async () => {
        const store = await selectInPackageManager(app, "mx_module");
        if (c.pickIndex !== undefined) {
          await app.evalOn(store, `(setSelectedVersion(${c.pickIndex}), "sent")`);
          await new Promise((r) => setTimeout(r, 1000));
          const picked = await look();
          note(`picked: ${JSON.stringify(picked)}`);
          assertShown("picked", picked, c.shows.picked);
        }
        await app.evalOn(store, c.uninstall ? "(uninstallSelected(), 'sent')"
                                            : "(runSelectedAction(selectedRow.rowAction), 'sent')");
      } });
  }, ctx.skip ? { skip: ctx.skip } : { env: ctx.repo.env, seed: (u) => c.seed(u, ctx.files) }));
  if (ctx.repo) await ctx.repo.close();
}

// B27. An update stops what runs on a package to swap its files; once the
// change is over, what was running starts again, as the person had it
// (#596). Storage, updated while it ran, stayed off: downloads went to
// GitHub until Basecamp restarted. What wasn't running stays off. The
// update is the bundled storage_module's own files under a newer version.
let restore = null;
try {
  const bundled = join(dirname(dirname(resolve(APP_BIN))), "modules", "storage_module");
  if (!existsSync(join(bundled, "storage_module_plugin.so")))
    throw new Error(`no bundled storage_module in ${bundled}`);
  const dir = mkdtempSync(join(tmpdir(), "basecamp-lifecycle-restore-"));
  mkdirSync(join(dir, "lgx"));
  restore = { repo: await serveRepository(join(dir, "repo"), [makeLgx({
    outFile: join(dir, "lgx", "storage_module-99.0.0.lgx"), name: "storage_module", version: "99.0.0",
    type: "core", displayName: "Storage Module", variant: process.env.LGX_VARIANT, filesFrom: bundled })]) };
} catch (e) {
  restore = { skip: `no storage_module update: ${e.message}` };
}

// Whether some process has `path` mapped: a module runs from that copy.
function mapped(path) {
  for (const pid of readdirSync("/proc")) {
    if (!/^\d+$/.test(pid)) continue;
    try {
      if (readFileSync(`/proc/${pid}/maps`, "utf-8").includes(path)) return true;
    } catch { /* gone, or not ours */ }
  }
  return false;
}

// A core module as Basecamp's module list has it: whether it runs.
async function coreModuleRunning(app, name) {
  const greeting = await app.requireObject("welcomePage.greeting");
  return app.evalOn(greeting, `(() => {
    const m = backend.settings.modules;
    for (let i = 0; i < m.rowCount(); i += 1)
      if (m.data(m.index(i, 0), Qt.UserRole + 1) === ${JSON.stringify(name)})
        return m.data(m.index(i, 0), Qt.UserRole + 9) === true;
    return false;
  })()`);
}

// Package Manager, on the test's repository only: another (the official
// one, where it's reached) lists storage_module too. Downloads stay as
// Basecamp starts them, with Storage: GitHub only unloads it on purpose.
async function openRestorePackageManager(app) {
  const greeting = await app.requireObject("welcomePage.greeting");
  const url = JSON.stringify(restore.repo.url);
  await app.evalOn(greeting, `backend.settings.addRepository(${url})`);
  await app.waitFor(async () => {
    assertEq(await app.evalOn(greeting, `backend.settings.repositories.some(r => r.url === ${url})`), true,
             "the test's repository");
  }, { timeout: 30000, interval: 300, description: "the test's repository to be added" });
  await app.evalOn(greeting, `(() => {
    for (const r of backend.settings.repositories)
      if (r.url !== ${url} && r.enabled) backend.settings.setRepositoryEnabled(r.url, false);
    return "sent"; })()`);
  await openPackageManager(app);
  await new Promise((r) => setTimeout(r, 1500));
}

// Package Manager updates storage_module to 99.0.0, and the change is over.
async function updateStorage(app, userDir, note) {
  const store = await selectInPackageManager(app, "storage_module");
  await app.waitFor(async () => {
    assertEq(await app.evalOn(store, "selectedRow.repositoryUrl"), restore.repo.url, "the row's repository");
  }, { timeout: 30000, interval: 500, description: "the test's storage_module row" });
  note(`row: ${await app.evalOn(store, `JSON.stringify({ action: selectedRow.rowAction,
    version: selectedRow.version, installed: selectedRow.installedVersion })`)}`);
  await app.evalOn(store, "(runSelectedAction(selectedRow.rowAction), 'sent')");
  await approveChange(app);
  await app.waitFor(async () => {
    assertEq(onDiskVersion(userDir, "storage_module"), "99.0.0", "storage_module on disk");
    assertEq((await packageManagerShows(app, "storage_module")).pill, "Installed [off]", "its pill");
  }, { timeout: 60000, interval: 500, description: "storage_module 99.0.0 to be installed" });
}

async function storageState(app) {
  const greeting = await app.requireObject("welcomePage.greeting");
  return app.evalOn(greeting, "backend.storageState");
}

const RESTARTED = "PackageCoordinator: starting storage_module again";

// The #596 report: Storage running, updated, and running again, so downloads
// go to it again.
results.push(await runTest("restore: a module running before its update runs again after it",
  async ({ app, userDir, log, note }) => {
    await openRestorePackageManager(app);
    const greeting = await app.requireObject("welcomePage.greeting");
    await app.evalOn(greeting, '(backend.settings.loadModule("storage_module"), "sent")');
    await app.waitFor(async () => {
      assertEq(await coreModuleRunning(app, "storage_module"), true, "storage_module running");
      assertEq(await storageState(app), "running", "Storage");
    }, { timeout: 90000, interval: 500, description: "Storage to run" });
    const before = log().length;
    await updateStorage(app, userDir, note);
    await app.waitFor(async () => {
      assertEq(await coreModuleRunning(app, "storage_module"), true, "storage_module running again");
      assertEq(await storageState(app), "running", "Storage");
    }, { timeout: 90000, interval: 500, description: "Storage to run again" });
    // The update's copy, not the bundled one: the core read its folders again.
    if (existsSync("/proc")) {
      const plugin = join(realpathSync(userDir), "modules", "storage_module", "storage_module_plugin.so");
      assertEq(mapped(plugin), true, "the updated copy running");
    }
    // Stopped for the swap, then started again.
    const after = log().slice(before);
    const stopped = after.indexOf("Module unloaded: storage_module");
    const started = after.indexOf(RESTARTED);
    if (stopped < 0 || started < stopped)
      throw new Error(`storage_module stopped at ${stopped}, started again at ${started}`);
  }, restore.skip ? { skip: restore.skip } : { env: restore.repo.env }));

results.push(await runTest("restore: a module not running before its update stays off after it",
  async ({ app, userDir, log, note }) => {
    await openRestorePackageManager(app);
    if (await coreModuleRunning(app, "storage_module")) {
      const greeting = await app.requireObject("welcomePage.greeting");
      await app.evalOn(greeting, '(backend.settings.unloadModule("storage_module"), "sent")');
      await app.evalOn(greeting, '(backend.confirmUnloadCascade("storage_module"), "sent")');
      await app.waitFor(async () => {
        assertEq(await coreModuleRunning(app, "storage_module"), false, "storage_module running");
      }, { timeout: 30000, interval: 300, description: "storage_module to stop" });
    }
    await updateStorage(app, userDir, note);
    // Long enough for a restart to have come.
    await new Promise((r) => setTimeout(r, 3000));
    assertEq(await coreModuleRunning(app, "storage_module"), false, "storage_module running");
    if (log().includes(RESTARTED)) throw new Error("started storage_module, which wasn't running");
  }, restore.skip ? { skip: restore.skip } : { env: restore.repo.env }));
if (restore.repo) await restore.repo.close();

const ran = results.filter((r) => r !== null);
const passed = ran.filter((r) => r === "pass").length;
const failed = ran.filter((r) => r === "fail").length;
const skipped = ran.filter((r) => r === "skip").length;
console.log(`\n${passed} passed, ${failed} failed, ${skipped} skipped`);
console.log(`Total elapsed: ${((Date.now() - suiteStart) / 1000).toFixed(1)}s`);
process.exit(failed > 0 ? 1 : 0);

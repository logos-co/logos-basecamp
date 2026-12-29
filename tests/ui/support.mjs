// Helpers shared by the live UI suite. A screen's own helpers stay in its file.
// prepare() is what the shared session runs before every test.

import {
  assertNoNewQmlErrors,
  assertResponsive,
  expectAbsent,
  findByObjectName,
  markQmlErrorBaseline,
  pollProperty,
  sleep,
} from "../fixtures/harness.mjs";
import { FIXTURE_A } from "../fixtures/lgx.mjs";
import {
  APPLICATIONS_TEXTS,
  DEPSVC_NAME,
  PMUI_NAME,
  PMUI_PLACEHOLDER,
  PMUI_TEXTS,
  SEARCH_POLL_MS,
  SEARCH_QUERY,
  SEARCH_TIMEOUT_MS,
  SECTION,
  SETTINGS_ENTRIES,
  SETTINGS_SEARCH,
  FAST_POLL_MS,
  POLL_INTERVAL_MS,
  SLOW_UI_TIMEOUT_MS,
  UI_TIMEOUT_MS,
} from "./constants.mjs";

export {
  assertNoNewQmlErrors,
  assertResponsive,
  expectAbsent,
  findByObjectName,
  markQmlErrorBaseline,
  pollProperty,
  sleep,
};
export { FIXTURE_A };
export {
  APPLICATIONS_TEXTS,
  DEPSVC_NAME,
  PMUI_NAME,
  PMUI_PLACEHOLDER,
  PMUI_TEXTS,
  SECTION,
  SETTINGS_ENTRIES,
};

// Helper: click a plugin's sidebar icon and wait for its UI to load.
// Plugins load asynchronously after clicking, so we wait for expected
// content to appear before proceeding.
//
// `opts` is now forwarded to app.click(). It used to be declared and then
// silently dropped; no caller passed anything, so nothing visibly broke — but
// it meant a caller could not disambiguate its click even if it wanted to,
// which is exactly what the package_manager_ui test needed. See sidebarSection.
export async function openPlugin(app, name, expectedTexts, opts = {}) {
  const { timeout = UI_TIMEOUT_MS, ...clickOpts } = opts;
  await app.click(name, clickOpts);
  await app.waitFor(
    async () => { await app.expectTexts(expectedTexts); },
    { timeout, interval: POLL_INTERVAL_MS, description: `"${name}" UI to load` }
  );
}

export const openApplications = (app) =>
  openPlugin(app, SECTION.applications, APPLICATIONS_TEXTS);

// --- Shared helpers ---------------------------------------------------------
//
// Clicks are signal-level (callMethod "clicked" / evaluate "clicked()"): the
// QML lives in offscreen QQuickWindows where coordinate hit-testing is
// unreliable, and the onClicked handler chain is the same. callMethod cannot
// marshal QString arguments, so methods taking one (closeDock, openFor) go
// through evaluate. evaluate round-trips primitives only: one property per
// call, JSON for anything structured.

export const CI_MODE = process.argv.includes("--ci");

// Pins a click to a sidebar SECTION button. findAndClick substring-matches
// `text` breadth-first and a QWidget click never fails, so a bare
// app.click("Package Manager") lands on LegacyFrame's shallower
// "Loading Package Manager…" placeholder label and reports success.
export const sidebarSection = { exact: true, type: "SidebarCircleButton" };

// A line under the running test, indented like the framework's own output.
export function logLine(text) {
  console.log(`    ${text}`);
}

// "SKIP: <id> — <reason>" and "<id>: <text>": CI logs and the MCP test plan
// quote these lines verbatim, so every skip and note goes through here.
export const skip = (id, reason) => logLine(`SKIP: ${id} — ${reason}`);
export const note = (id, text) => logLine(`${id}: ${text}`);

// Evaluate expects a primitive result — object literals come back as
// opaque "<QJSValue>". So we do one call per property. Small wrapper
// keeps call sites readable.
export async function evalOn(app, objectId, expression) {
  const res = await app.inspector.send("evaluate", { objectId, expression });
  if (res.error) throw new Error(`evaluate("${expression}") failed: ${res.error}`);
  return res.result;
}

// Several primitives of one object in one round trip, so they are of one
// moment: `fields` maps keys to expressions in the object's scope.
export async function evalFields(app, objectId, fields) {
  const body = Object.entries(fields)
    .map(([key, expr]) => `${JSON.stringify(key)}: (${expr})`).join(", ");
  return JSON.parse(await evalOn(app, objectId, `JSON.stringify({ ${body} })`));
}

export async function invoke(app, objectId, method, what = `callMethod(${method})`) {
  const res = await app.inspector.send("callMethod", { objectId, method });
  if (res.error) throw new Error(`${what} failed: ${res.error}`);
}

// Text a test types when the characters themselves are not the point.
export function uniqueText(prefix = "t") {
  const alphabet = "abcdefghijklmnopqrstuvwxyz0123456789";
  let body = "";
  for (let i = 0; i < 10; i += 1) {
    body += alphabet[Math.floor(Math.random() * alphabet.length)];
  }
  return `${prefix}-${body}`;
}

export function assertEq(actual, expected, what) {
  if (actual !== expected) {
    throw new Error(
      `${what}=${JSON.stringify(actual)} (expected ${JSON.stringify(expected)})`);
  }
}

export function assertType(value, type, what) {
  if (typeof value !== type) {
    throw new Error(`${what}=${JSON.stringify(value)} (expected ${type})`);
  }
  return value;
}

export async function findByType(app, typeName) {
  const res = await app.inspector.send("findByType", { typeName });
  if (res.error) throw new Error(`findByType(${typeName}) failed: ${res.error}`);
  return res.matches ?? [];
}

// Waits for an objectName to appear; returns the match.
export async function requireObject(app, objectName, timeout = UI_TIMEOUT_MS) {
  let obj = null;
  await app.waitFor(async () => {
    obj = await findByObjectName(app.inspector, objectName);
    if (!obj) throw new Error(`${objectName} not in the QML tree`);
  }, { timeout, interval: POLL_INTERVAL_MS, description: `${objectName} to exist` });
  return obj;
}

// Retries app.expectTexts until every text renders.
export function waitForTexts(app, texts, description, timeout = UI_TIMEOUT_MS) {
  return app.waitFor(async () => { await app.expectTexts(texts); },
    { timeout, interval: POLL_INTERVAL_MS, description });
}

// Eagerly instantiated views (the inspectors' StackLayout pages): only
// `visible` proves one is selected. Returns the view.
export async function requireVisibleView(app, objectName, description) {
  const view = await requireObject(app, objectName);
  await app.waitFor(async () => {
    assertEq(await evalOn(app, view.id, "visible"), true, `${objectName} visible`);
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description });
  return view;
}

// The one subtree walker, as evaluate-side JS: `walk(root, visit)` visits a
// QML object's `children` subtree depth-first in tree order; a visit that
// returns false prunes that subtree.
export const WALK_JS = `
    const walk = (node, visit) => {
      if (!node || visit(node) === false) return;
      const kids = node.children;
      if (!kids || typeof kids.length !== "number") return;
      for (let i = 0; i < kids.length; i += 1) walk(kids[i], visit);
    };`;

// Every descendant of `rootExpr` (in the object's own scope) that renders a
// string `text` or carries an objectName, in tree order, as
// { text, visible, objectName }. `visible` is the item's effective
// visibility (QQuickItem.visible folds in ancestors) and is absent on
// non-items. One round trip; callers filter in Node.
export async function collectTextNodes(app, objectId, rootExpr = "this") {
  return JSON.parse(await evalOn(app, objectId, `(() => {${WALK_JS}
    const out = [];
    walk(${rootExpr}, (node) => {
      const hasText = typeof node.text === "string";
      const hasName = typeof node.objectName === "string" && node.objectName.length > 0;
      if (!hasText && !hasName) return;
      out.push({
        text: hasText ? node.text : null,
        visible: node.visible,
        objectName: hasName ? node.objectName : null,
      });
    });
    return JSON.stringify(out);
  })()`));
}

// Which of `texts` no descendant of `rootExpr` renders.
export async function missingTexts(app, objectId, rootExpr, texts) {
  const rendered = (await collectTextNodes(app, objectId, rootExpr))
    .map((n) => n.text).filter((t) => typeof t === "string");
  return texts.filter((t) => !rendered.some((r) => r.includes(t)));
}

// Whether a descendant renders `text` exactly, and whether one of those is
// shown.
export async function textState(app, objectId, text) {
  const hits = (await collectTextNodes(app, objectId)).filter((n) => n.text === text);
  return { found: hits.length > 0, shown: hits.some((n) => n.visible === true) };
}

export const textShown = async (app, objectId, text) => (await textState(app, objectId, text)).shown;

// QQuickWidget hosts carry no objectName; identify them by source URL.
export async function quickWidgetHosts(app) {
  const hosts = [];
  for (const m of await findByType(app, "QQuickWidget")) {
    const props = await app.inspector.send("getProperties", { objectId: m.id });
    const prop = (name) => props.properties?.find((p) => p.name === name)?.value;
    hosts.push({ id: m.id, source: prop("source"), visible: prop("visible") });
  }
  return hosts;
}

export async function findWelcomePage(app) {
  return (await findByType(app, "WelcomeTab"))[0] || null;
}

// The welcome page is the evaluate anchor with `backend` in scope that
// survives dock teardown and sidebar delegate churn.
export async function requireWelcomePage(app) {
  let welcome = null;
  await app.waitFor(async () => {
    welcome = await findWelcomePage(app);
    if (!welcome) throw new Error("no WelcomeTab instance in the QML tree");
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description: "WelcomeTab instance to exist" });
  return welcome;
}

export const requireWorkspace = (app) => requireObject(app, "workspace");

// Welcome visibility lives on the hosting QQuickWidget, not the QML item: the
// page is a permanent tab, and QMainWindow hides its widget when another
// dock is raised. Falls back to the item's Window attached property.
export async function welcomePageHidden(app, welcomeItemId) {
  for (const host of await quickWidgetHosts(app)) {
    if (typeof host.source === "string" && host.source.includes("WelcomeTab.qml")
        && typeof host.visible === "boolean") {
      return !host.visible;
    }
  }
  const winVisible = await evalOn(app, welcomeItemId, "Window.visible");
  if (typeof winVisible === "boolean") return !winVisible;
  throw new Error(
    "cannot determine welcome-page visibility: no QQuickWidget sourced from " +
    "WelcomeTab.qml, and Window.visible is not a boolean");
}

// A seeded precondition (nix/integration-test.nix pre-seeds fixture A and
// the depsvc core module), so in --ci its absence is a failure. Against a
// local app it is a skip: logs and returns null.
export async function requireSeeded(app, label, what, probe, description) {
  let value = null;
  try {
    await app.waitFor(async () => { value = await probe(); },
      { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description });
  } catch (e) {
    if (!CI_MODE) {
      skip(label, `${what} precondition not met: ${e.message}`);
      return null;
    }
    throw new Error(
      `${label} precondition failed (${what} is pre-seeded in --ci): ${e.message}`);
  }
  return value;
}

export const requireFixtureA = (app, label, probe, description) =>
  requireSeeded(app, label, "fixture A", probe, description);

export const FIXTURE_A_TILE = `sidebar.app.${FIXTURE_A.name}`;

// Launching moves the tile from the unloaded to the loaded Repeater (same
// objectName, new object), so callers re-find it instead of caching.
export async function findFixtureATile(app) {
  const tile = await findByObjectName(app.inspector, FIXTURE_A_TILE);
  if (!tile) throw new Error(`${FIXTURE_A_TILE} not in the tree`);
  return tile;
}

export const clickFixtureATile = async (app) =>
  invoke(app, (await findFixtureATile(app)).id, "clicked", `clicking ${FIXTURE_A_TILE}`);

// Payload text rendered by fixture A's Main.qml (qmlViewFor in lgx.mjs).
export const FIXTURE_A_TEXT =
  `${FIXTURE_A.displayName} (${FIXTURE_A.name}) v${FIXTURE_A.version}`;

export async function waitForDockCount(app, workspaceId, expected, description, timeout = UI_TIMEOUT_MS) {
  await app.waitFor(async () => {
    assertEq(await evalOn(app, workspaceId, "dockCount"), expected, "WorkspaceArea.dockCount");
  }, { timeout, interval: FAST_POLL_MS, description });
}

export async function waitForVisibleApp(app, anchorId, expected, description) {
  await app.waitFor(async () => {
    assertEq(await evalOn(app, anchorId, "backend.frame.front"), expected,
             "backend.frame.front");
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description });
}

// Clicks fixture A's tile and waits for its dock to be open and front-most.
// Returns false when the fixture is absent outside --ci (already logged).
export async function openFixtureA(app, label, welcomeId, workspaceId) {
  const tile = await requireFixtureA(app, label, () => findFixtureATile(app),
                                     "fixture A sidebar tile to appear");
  if (tile === null) return false;
  await invoke(app, tile.id, "clicked", `clicking ${FIXTURE_A_TILE}`);
  await waitForDockCount(app, workspaceId, 1, "fixture A dock to open");
  await waitForVisibleApp(app, welcomeId, FIXTURE_A.name, "fixture A to become front-most");
  return true;
}

// Closing the last dock also unloads the module (WorkspaceArea::pluginClosed).
export async function closeFixtureADock(app, workspaceId, description) {
  await evalOn(app, workspaceId, `closeDock(${JSON.stringify(FIXTURE_A.name)})`);
  await waitForDockCount(app, workspaceId, 0, description, 5000);
}

// Fixture A's dock open and front-most. Opens it when prepare() left it
// closed. Returns the dock count found at the start, or null when the
// fixture is absent outside --ci (already logged).
export async function ensureFixtureAOpen(app, label, welcomeId, workspaceId) {
  const startDockCount = await evalOn(app, workspaceId, "dockCount");
  if (startDockCount !== 1) {
    if (!(await openFixtureA(app, label, welcomeId, workspaceId))) return null;
  } else {
    await waitForVisibleApp(app, welcomeId, FIXTURE_A.name, "fixture A to be front-most");
  }
  return startDockCount;
}

// Leaves the workspace as found: the dock is closed only if it was closed at
// the start.
export async function restoreFixtureADock(app, workspaceId, startDockCount, description) {
  if (startDockCount === 0) await closeFixtureADock(app, workspaceId, description);
}

// Set a QML property through the inspector. `evaluate` runs in the object's
// scope, so an assignment is the portable way to poke one.
export async function setQmlProperty(app, objectName, expression) {
  const obj = await findByObjectName(app.inspector, objectName);
  if (!obj) throw new Error(`no object named "${objectName}"`);
  const res = await app.inspector.send("evaluate", { objectId: obj.id, expression });
  if (res.error) throw new Error(`evaluate("${expression}") failed: ${res.error}`);
  return obj;
}

export async function visibilityOf(app, objectName) {
  const obj = await findByObjectName(app.inspector, objectName);
  if (!obj) return null;
  const res = await app.inspector.send("evaluate", {
    objectId: obj.id, expression: "visible",
  });
  if (res.error) throw new Error(`evaluate(visible) on ${objectName}: ${res.error}`);
  return res.result;
}

export async function searchFieldOn(app, objectName) {
  const field = await requireObject(app, objectName);
  const get = () => evalOn(app, field.id, "text");
  const set = (value) => evalOn(app, field.id, `text = ${JSON.stringify(value)}`);
  const expectText = async (expected) => assertEq(await get(), expected, `${objectName} text`);
  // Clears leftover text so a recorded baseline is unfiltered.
  const normalize = async () => {
    if (assertType(await get(), "string", `${objectName} text`) === "") return;
    await set("");
    await app.waitFor(() => expectText(""),
      { timeout: SEARCH_TIMEOUT_MS, interval: FAST_POLL_MS, description: `${objectName} to clear` });
  };
  return { id: field.id, get, set, expectText, normalize };
}

// --- Settings helpers --------------------------------------------------------

// The Settings section with its entries rendered.
export async function openSettings(app) {
  await app.click(SECTION.settings, sidebarSection);
  await waitForTexts(app, SETTINGS_ENTRIES, "Settings entries to render");
}

export async function openSettingsEntry(app, entry, expectedTexts = []) {
  await openSettings(app);
  await app.click(entry, { type: "LogosItemDelegate" });
  if (expectedTexts.length > 0) {
    await waitForTexts(app, expectedTexts, `${entry} to become active`);
  }
}

// The old "Settings → Modules" sub-tab (with UI Modules + Core Modules
// nested tabs) was split into two top-level Settings sections:
// "Apps Inspector" (UI plugins) and "Module Inspector" (core modules,
// with live CPU/memory + Interface drilldown).
export const openAppsInspector = (app) =>
  openSettingsEntry(app, "Apps Inspector", ["UI plugins available in this installation."]);

export const openModuleInspector = (app) =>
  openSettingsEntry(app, "Module Inspector",
                    ["Core modules known to the runtime, with live resource usage."]);

// Module Inspector with at least one loaded row rendered: "Package Manager"
// is always present and bootstrap-loaded.
export async function openModuleInspectorWithLoadedRows(app) {
  await openModuleInspector(app);
  await waitForTexts(app, ["Package Manager", "Loaded"], "Module Inspector to show loaded modules");
}

// ModuleInstanceRoles (app/interfaces/BasecampModelRoles.h) as evaluate
// expressions. MODULE_SEARCH_ROLES are the ones ModulesFilterProxy's search
// matches; MODULE_ROLE adds the ones the load-state gates read.
export const MODULE_SEARCH_ROLES = {
  name: "Qt.UserRole + 1",
  label: "Qt.UserRole + 2",
  description: "Qt.UserRole + 3",
  version: "Qt.UserRole + 6",
  statusText: "Qt.UserRole + 12", // StatusTextRole — the badge's text
};
export const MODULE_ROLE = { ...MODULE_SEARCH_ROLES, isLoaded: "Qt.UserRole + 9" };

// Waits for an inspector table's ModulesFilterProxy to hold every row (the
// search is empty); returns the row count.
export async function waitForModuleTable(app, tableId, description) {
  let total = 0;
  await app.waitFor(async () => {
    const got = await evalOn(app, tableId, "model.totalCount");
    if (typeof got !== "number" || got < 1) {
      throw new Error(`model.totalCount=${JSON.stringify(got)} (expected ≥ 1)`);
    }
    assertEq(await evalOn(app, tableId, "model.visibleCount"), got,
             "model.visibleCount with an empty search");
    total = got;
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description });
  return total;
}

// The roles the search matches, for the first `count` proxy rows, in one
// round trip; unset roles coerce to "".
export async function snapshotModuleSearchRows(app, tableId, count) {
  const fields = Object.entries(MODULE_SEARCH_ROLES)
    .map(([key, role]) => `${JSON.stringify(key)}: String(model.data(idx, ${role}) || "")`)
    .join(", ");
  return JSON.parse(await evalOn(app, tableId, `(() => {
    const rows = [];
    for (let i = 0; i < ${count}; i += 1) {
      const idx = model.index(i, 0);
      rows.push({ ${fields} });
    }
    return JSON.stringify(rows);
  })()`));
}

// How many snapshot rows contain `query` in any search role.
export function countSearchMatches(rows, query = SEARCH_QUERY) {
  const needle = query.toLowerCase();
  return rows.filter((row) =>
    Object.values(row).some((value) => String(value).toLowerCase().includes(needle))).length;
}

// Both inspectors: type a query, assert the proxy count, type a query nothing
// matches, assert the table is empty, then clear it and assert the old count.
// `onNoMatch` runs inside the empty-table retry (badges gone, empty text shown).
export async function expectSearchRoundTrip(app, {
  tableId, initialCount, rows, expectedMatches, query = SEARCH_QUERY, onNoMatch,
}) {
  const visibleCount = () => evalOn(app, tableId, "model.visibleCount");
  const search = await searchFieldOn(app, SETTINGS_SEARCH);
  await search.normalize();
  const wait = (check, description) => app.waitFor(check, {
    timeout: SEARCH_TIMEOUT_MS, interval: SEARCH_POLL_MS, description,
  });

  await search.set(query);
  await wait(async () => {
    await search.expectText(query);
    assertEq(await visibleCount(), expectedMatches,
             `model.visibleCount for "${query}" (of ${initialCount} rows)`);
  }, `"${query}" search to keep exactly the matching rows`);

  let noMatch = uniqueText("zzz");
  while (rows.some((row) => Object.values(row).some(
    (value) => String(value).toLowerCase().includes(noMatch)))) {
    noMatch += "z";
  }
  await search.set(noMatch);
  await wait(async () => {
    await search.expectText(noMatch);
    assertEq(await visibleCount(), 0, `model.visibleCount for ${JSON.stringify(noMatch)}`);
    if (onNoMatch) await onNoMatch(noMatch);
  }, "no-match search to empty the table");

  await search.set("");
  await wait(async () => {
    await search.expectText("");
    assertEq(await visibleCount(), initialCount, "model.visibleCount after clearing the search");
  }, "cleared search to restore every row");
}

// Evaluate-side expression for `name`'s row in `modelExpr` — a source model
// (backend.settings.apps, backend.settings.modules) or a table's proxy
// (`model`) — as { isLoaded, statusText }, or null when absent.
export const moduleRowExpr = (modelExpr, name) => `(() => {
    const m = ${modelExpr};
    for (let i = 0; i < m.rowCount(); i += 1) {
      const idx = m.index(i, 0);
      if (String(m.data(idx, ${MODULE_ROLE.name})) === ${JSON.stringify(name)}) {
        return {
          isLoaded: m.data(idx, ${MODULE_ROLE.isLoaded}),
          statusText: String(m.data(idx, ${MODULE_ROLE.statusText})),
        };
      }
    }
    return null;
  })()`;

// `name`'s row in `modelExpr`, evaluated on `objectId` (where the model is in
// scope: `backend.*` on any shell item, `model` on the table).
export async function moduleModelRow(app, objectId, modelExpr, name) {
  return JSON.parse(
    await evalOn(app, objectId, `JSON.stringify(${moduleRowExpr(modelExpr, name)})`));
}

// One gate bundle per state on backend.settings.apps, read on the welcome
// anchor (`backend` in scope there, whatever section is current): badge text
// (StatusTextRole, what the row's ModuleStatusBadge renders) and isLoaded.
// `also` runs inside the same retry for the extra checks a test bundles in.
export async function expectUiModuleRow(app, welcomeId, name, loaded, when, also = null) {
  await app.waitFor(async () => {
    const row = await moduleModelRow(app, welcomeId, "backend.settings.apps", name);
    if (row === null) throw new Error(`${name} not in backend.settings.apps`);
    assertEq(row.statusText, loaded ? "Loaded" : "Not loaded", `status badge text ${when}`);
    assertEq(row.isLoaded, loaded, `uiModulesModel isLoaded ${when}`);
    if (also) await also();
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS,
       description: `row to read ${loaded ? '"Loaded"' : '"Not loaded"'} ${when}` });
}

export const loadToggleName = (moduleName) => `moduleRow.loadToggle.${moduleName}`;

// A row's load toggle (ModuleRowActions). A load flip rebuilds the row's
// delegate, so the toggle is re-found on every read rather than cached, and
// text + enabled come from one evaluate so they are of one moment.
export async function loadToggleState(app, moduleName) {
  const name = loadToggleName(moduleName);
  const t = await findByObjectName(app.inspector, name);
  if (!t) throw new Error(`${name} not in the QML tree`);
  return { id: t.id, ...(await evalFields(app, t.id, { text: "text", enabled: "enabled" })) };
}

// Signal-level click (see "Shared helpers"): callMethod ignores `enabled`, so
// the not-busy check is part of the click, not just politeness. The table
// populates asynchronously, so find, check and click are one retried step.
export function clickLoadToggle(app, moduleName, expectedText, what) {
  const name = loadToggleName(moduleName);
  return app.waitFor(async () => {
    const t = await loadToggleState(app, moduleName);
    assertEq(t.text, expectedText, `${name} text`);
    assertEq(t.enabled, true, `${name} enabled`);
    await invoke(app, t.id, "clicked", what);
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description: what });
}

// The interface page for a core module: moduleInspectorView.openInterface,
// the hook the view exposes for automation, takes a QString, which callMethod
// cannot marshal, hence evalOn. PluginInterfaceView carries no objectName of
// its own and is reached by type; returned once it shows `moduleName`.
export async function openInterfaceView(app, viewId, moduleName) {
  await evalOn(app, viewId, `openInterface(${JSON.stringify(moduleName)})`);
  let iface = null;
  await app.waitFor(async () => {
    iface = (await findByType(app, "PluginInterfaceView"))[0] || null;
    if (!iface) throw new Error("no PluginInterfaceView in the QML tree");
    assertEq(await evalOn(app, iface.id, "pluginName"), moduleName,
             "PluginInterfaceView.pluginName");
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS,
       description: `interface view to open for ${moduleName}` });
  return iface;
}

// Settings' back row ("‹ Module Inspector", at the top of the section's card),
// and the module table is on screen again — left as found. Ends with an
// explicit 2 s inspector round-trip (makeTest's epilogue allows 5 s; this gate
// guards a UI-thread stall harder).
export async function backToModuleTable(app, viewId) {
  const back = await requireObject(app, "settings.sectionBack");
  await invoke(app, back.id, "clicked", 'clicking "‹ Module Inspector"');
  await app.waitFor(async () => {
    assertEq(await evalOn(app, viewId, "showingInterface"), false,
             "moduleInspectorView.showingInterface after Back");
    const table = await findByObjectName(app.inspector, "moduleInspector.table");
    if (!table) throw new Error("moduleInspector.table not in the QML tree");
    assertEq(await evalOn(app, table.id, "visible"), true,
             "moduleInspector.table visible after Back");
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS,
       description: "Module Inspector table to be visible after Back" });
  await assertResponsive(app, { timeoutMs: 2000 });
}


// close() on an install, upgrade or unload gate is the dialog's own cancel
// (ConfirmationDialog onClosed). reject() is the uninstall dialog's Cancel.
// The chooser and the install offer close without choosing. The two remove
// confirms are clicked, because their Cancel also drops the pending row.
const DISMISS_BY_CLOSE = [
  ["confirmationDialog.installGate", '(close(), "closed")'],
  ["confirmationDialog.upgradeCascade", '(close(), "closed")'],
  ["confirmationDialog.unloadCascade", '(close(), "closed")'],
  ["confirmationDialog.missingDeps", '(close(), "closed")'],
  ["confirmationDialog.installError", '(close(), "closed")'],
  ["confirmationDialog.loadFailed", '(close(), "closed")'],
  ["uninstallDialog", '(reject(), "rejected")'],
  ["intentChooserDialog", '(close(), "closed")'],
  ["intentInstallDialog", '(close(), "closed")'],
  ["intents.revokeAllConfirm", '(close(), "closed")'],
];

const DISMISS_BY_CANCEL = [
  ["repositories.removeConfirm", "repositories.removeConfirm.cancel"],
  ["trustedPublishers.removeConfirm", "trustedPublishers.removeConfirm.cancel"],
];

async function visibleObject(app, objectName) {
  const obj = await findByObjectName(app.inspector, objectName);
  if (!obj) return null;
  if ((await evalOn(app, obj.id, "visible")) !== true) return null;
  return obj;
}

async function waitUntilHidden(app, objectName, id) {
  await app.waitFor(async () => {
    if ((await evalOn(app, id, "visible")) === true)
      throw new Error(`${objectName} still open`);
  }, { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS,
       description: `prepare: ${objectName} to close` });
}

async function dismissOpenDialogs(app) {
  for (const [objectName, expression] of DISMISS_BY_CLOSE) {
    const obj = await visibleObject(app, objectName);
    if (!obj) continue;
    await evalOn(app, obj.id, expression);
    await waitUntilHidden(app, objectName, obj.id);
  }
  for (const [dialogName, cancelName] of DISMISS_BY_CANCEL) {
    const dialog = await visibleObject(app, dialogName);
    if (!dialog) continue;
    const cancel = await findByObjectName(app.inspector, cancelName);
    if (!cancel) throw new Error(`prepare: ${dialogName} is open and has no ${cancelName}`);
    await invoke(app, cancel.id, "clicked", `prepare: cancel ${dialogName}`);
    await waitUntilHidden(app, dialogName, dialog.id);
  }
}

// Settings keeps both inspectors alive in its stack. A failed case can leave
// Module Inspector on a module's interface, or either inspector on a detail.
// goBack climbs one level; two calls cover interface-over-detail. The views
// are not in the tree until Settings has been built, and then this is a no-op.
async function resetInspectors(app) {
  for (const objectName of ["appsInspectorView", "moduleInspectorView"]) {
    const view = await findByObjectName(app.inspector, objectName);
    if (!view) continue;
    for (let level = 0; level < 2; level += 1) {
      if ((await evalOn(app, view.id, "canGoBack")) !== true) break;
      await evalOn(app, view.id, '(goBack(), "back")');
    }
    if ((await evalOn(app, view.id, "canGoBack")) === true) {
      throw new Error(`prepare: ${objectName} still has a level open`);
    }
  }
}

// One screen for every shared-session test: no dialog left up, both inspectors
// back on their tables, welcome on section 0, no docks, both search fields
// empty, the welcome filter chip cleared, depsvc not loaded. Irreversible session facts
// (catalog already fetched, Recently Closed already populated, the default
// repository removed) are not rewound here — those cases run on their own
// process.
export async function prepare(app) {
  await dismissOpenDialogs(app);

  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);

  const joined = await evalOn(app, workspace.id, "dockOrder.join('\\n')");
  const names = typeof joined === "string" && joined.length > 0
    ? joined.split("\n").filter((name) => name !== "")
    : [];
  for (const name of names) {
    await evalOn(app, workspace.id, `closeDock(${JSON.stringify(name)})`);
  }
  if (names.length > 0) {
    await waitForDockCount(app, workspace.id, 0, "prepare: docks to close", SLOW_UI_TIMEOUT_MS);
  }

  await resetInspectors(app);

  await evalOn(app, welcome.id, 'backend.frame.go("workspace")');

  // A choice remembered for a fixture's intent (test.*) would answer the next
  // case's request without the chooser. The person's own choices stay.
  await evalOn(app, welcome.id,
    '(backend.settings.intentChoices.filter((c) => c.intent.startsWith("test."))' +
    '.forEach((c) => backend.settings.revokeIntentChoice(c.intent, c.requester)), "forgotten")');

  // clearSearch also drops the chip filter. Emptying the field leaves that
  // filter set when a test stops after selecting a chip.
  await evalOn(app, welcome.id, "clearSearch()");

  const settingsSearch = await findByObjectName(app.inspector, SETTINGS_SEARCH);
  if (settingsSearch) {
    const text = await evalOn(app, settingsSearch.id, "text");
    if (typeof text === "string" && text !== "") {
      await evalOn(app, settingsSearch.id, 'text = ""');
    }
  }

  let row = null;
  try {
    row = await moduleModelRow(app, welcome.id, "backend.settings.modules", DEPSVC_NAME);
  } catch {
    row = null;
  }
  if (row && row.isLoaded === true) {
    await openModuleInspector(app);
    const search = await searchFieldOn(app, SETTINGS_SEARCH);
    await search.normalize();
    await clickLoadToggle(app, DEPSVC_NAME, "Unload", "prepare: unload depsvc");
    await app.waitFor(async () => {
      const again = await moduleModelRow(app, welcome.id, "backend.settings.modules", DEPSVC_NAME);
      assertEq(again && again.isLoaded, false, "depsvc isLoaded after prepare");
    }, { timeout: SLOW_UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description: "prepare: depsvc to unload" });
    await evalOn(app, welcome.id, 'backend.frame.go("workspace")');
  }
}

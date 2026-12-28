import {
  WALK_JS,
  assertEq,
  assertType,
  evalOn,
  findByType,
  openSettings,
  openSettingsEntry,
  requireObject,
} from "./support.mjs";
import { UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'settings: Dashboard shows version, build type and commit list',
  'settings: Dashboard shows the user directory and its Open button',
  'settings: shows Dashboard, Apps Inspector, Module Inspector entries',
  'settings: clicking Dashboard renders the Dashboard view',
];

export function register(test) {
// --- Settings (A16) — Dashboard shows version, build type and commits ---
//
// Every expectation is derived from the backend. DashboardView has no
// objectNames, so the gates run as one JS walk scoped to the view, which also
// keeps the sidebar footer's build-type token out of the never-both check.
// Commit rows are the children of the "Commits" column holding exactly two
// text nodes: name, then commit.

test("settings: Dashboard shows version, build type and commit list", async (app) => {
  await openSettingsEntry(app, "Dashboard");

  // DashboardView is instantiated eagerly; only `visible` proves it is selected.
  let dashboard = null;
  await app.waitFor(async () => {
    dashboard = (await findByType(app, "DashboardView"))[0] || null;
    if (!dashboard) throw new Error("no DashboardView instance in the QML tree");
    assertEq(await evalOn(app, dashboard.id, "visible"), true, "DashboardView visible");
  }, { timeout: UI_TIMEOUT_MS, interval: 500, description: "Dashboard view to become visible" });

  // An empty buildVersion is valid (dirty local builds bake "").
  const buildVersion = assertType(await evalOn(app, dashboard.id, "backend.settings.buildVersion"),
                                  "string", "backend.settings.buildVersion");
  const commitCount = await evalOn(app, dashboard.id, "backend.settings.buildCommits.length");
  if (typeof commitCount !== "number" || commitCount < 1) {
    throw new Error(`backend.settings.buildCommits.length=${JSON.stringify(commitCount)} (expected ≥ 1)`);
  }
  const firstName = await evalOn(app, dashboard.id, "backend.settings.buildCommits[0].name");
  const firstCommit = await evalOn(app, dashboard.id, "backend.settings.buildCommits[0].commit");
  if (typeof firstName !== "string" || firstName.length === 0 ||
      typeof firstCommit !== "string" || firstCommit.length === 0) {
    throw new Error(
      `backend.settings.buildCommits[0] name=${JSON.stringify(firstName)} ` +
      `commit=${JSON.stringify(firstCommit)} (expected non-empty strings)`);
  }
  const isPortable = assertType(await evalOn(app, dashboard.id, "backend.settings.portableBuild"),
                                "boolean", "backend.settings.portableBuild");
  const isDevPortable = assertType(await evalOn(app, dashboard.id, "backend.settings.devPortableBuild"),
                                   "boolean", "backend.settings.devPortableBuild");
  // Same order as DashboardView: a dev portable build is also a portable build.
  const expectedType = isDevPortable ? "Dev portable build"
    : isPortable ? "Portable build" : "Dev build";

  // One walk over the view: flat text flags, plus each commit row's name and
  // hash, by their objectNames, in order, wherever the row's layout puts them.
  // The three build-type strings are compared whole, so "Dev portable build"
  // does not also count as "Dev build" or "Portable build".
  const snapshotDashboard = async () => JSON.parse(await evalOn(app, dashboard.id, `(() => {${WALK_JS}
    const out = {
      hasVersion: false, versionLabelVisible: false, hasCommits: false,
      hasDevPortable: false, hasPortable: false, hasDev: false, rows: [],
    };
    const names = [], hashes = [];
    walk(this, (node) => {
      if (node.text === ${JSON.stringify(buildVersion)}) out.hasVersion = true;
      // Item.visible is effective visibility, so it tracks the hidden row.
      if (node.text === "Version" && node.visible === true) out.versionLabelVisible = true;
      if (node.text === "Dev portable build") out.hasDevPortable = true;
      if (node.text === "Portable build") out.hasPortable = true;
      if (node.text === "Dev build") out.hasDev = true;
      if (node.text === "Commits") out.hasCommits = true;
      if (node.objectName === "dashboard.commitName") names.push(node.text);
      if (node.objectName === "dashboard.commitHash") hashes.push(node.text);
    });
    for (let i = 0; i < Math.min(names.length, hashes.length); i += 1)
      out.rows.push({ name: names[i], commit: hashes[i] });
    return JSON.stringify(out);
  })()`));

  await app.waitFor(async () => {
    const snap = await snapshotDashboard();
    if (buildVersion.length > 0) {
      if (snap.hasVersion !== true) {
        throw new Error(
          `no text equal to buildVersion=${JSON.stringify(buildVersion)} in the Dashboard view`);
      }
    } else if (snap.versionLabelVisible !== false) {
      throw new Error('the "Version" row is visible although backend.settings.buildVersion is empty');
    }
    if (snap.hasCommits !== true) {
      throw new Error('"Commits" heading not found in the Dashboard view');
    }
    if (!Array.isArray(snap.rows) || snap.rows.length !== commitCount) {
      throw new Error(
        `${Array.isArray(snap.rows) ? snap.rows.length : "no"} commit rows rendered ` +
        `(expected backend.settings.buildCommits.length=${commitCount})`);
    }
    if (snap.rows[0].name !== firstName || snap.rows[0].commit !== firstCommit) {
      throw new Error(
        `first commit row=${JSON.stringify(snap.rows[0])} (expected ` +
        `name=${JSON.stringify(firstName)} commit=${JSON.stringify(firstCommit)})`);
    }
    const shown = {
      "Dev portable build": snap.hasDevPortable === true,
      "Portable build": snap.hasPortable === true,
      "Dev build": snap.hasDev === true,
    };
    const present = Object.entries(shown).filter(([, on]) => on).map(([label]) => label);
    if (present.length !== 1 || present[0] !== expectedType) {
      throw new Error(
        `build-type texts: ${Object.entries(shown).map(([label, on]) => `"${label}"=${on}`).join(" ")} ` +
        `(isPortableBuild=${isPortable}, isDevPortableBuild=${isDevPortable}; ` +
        `expected "${expectedType}" alone)`);
    }
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: "Dashboard to render version, build type and commit rows" });
});

// --- Settings — Dashboard names the user dir this instance uses ---
//
// The button is not clicked: it would open the host's file manager.

test("settings: Dashboard shows the user directory and its Open button", async (app) => {
  await openSettingsEntry(app, "Dashboard");
  const path = await requireObject(app, "dashboard.userDirectory");
  const expected = assertType(await evalOn(app, path.id, "backend.settings.userDirectory"),
                              "string", "backend.settings.userDirectory");
  if (expected.length === 0) throw new Error("backend.settings.userDirectory is empty");
  await app.waitFor(async () => {
    assertEq(await evalOn(app, path.id, "text"), expected, "dashboard.userDirectory text");
    assertEq(await evalOn(app, path.id, "visible"), true, "dashboard.userDirectory visible");
  }, { timeout: UI_TIMEOUT_MS, interval: 500, description: "Dashboard to show the user directory" });
  const button = await requireObject(app, "dashboard.openUserDirectory");
  assertEq(await evalOn(app, button.id, "visible"), true, "dashboard.openUserDirectory visible");
});
test("settings: shows Dashboard, Apps Inspector, Module Inspector entries", async (app) => {
  await openSettings(app);
});

test("settings: clicking Dashboard renders the Dashboard view", async (app) => {
  await openSettingsEntry(app, "Dashboard", ["Commits"]);
});
}

import {
  FIXTURE_A,
  FIXTURE_A_TEXT,
  FIXTURE_A_TILE,
  PMUI_NAME,
  PMUI_PLACEHOLDER,
  PMUI_TEXTS,
  assertEq,
  clickLoadToggle,
  closeFixtureADock,
  collectTextNodes,
  countSearchMatches,
  ensureFixtureAOpen,
  evalOn,
  expectSearchRoundTrip,
  expectUiModuleRow,
  findFixtureATile,
  loadToggleName,
  loadToggleState,
  moduleModelRow,
  openAppsInspector,
  openFixtureA,
  openPlugin,
  prepare,
  requireFixtureA,
  requireObject,
  requireVisibleView,
  requireWelcomePage,
  requireWorkspace,
  restoreFixtureADock,
  searchFieldOn,
  sidebarSection,
  snapshotModuleSearchRows,
  waitForDockCount,
  waitForModuleTable,
  waitForTexts,
  waitForVisibleApp,
  welcomePageHidden,
} from "./support.mjs";
import { SECTION, SETTINGS_SEARCH, SLOW_LOAD_TIMEOUT_MS, UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'apps inspector: search filters the table',
  'apps inspector: unload/reload of a non-visible UI plugin',
  'apps inspector: unload/reload of package_manager_ui restores the Package Manager view',
  'apps inspector: shows installed UI plugins',
  'apps inspector: unloading the visible app closes its dock',
];

export function register(test) {
// --- Settings (A17) — Apps Inspector search filters the table ---
//
// settings.searchField is the Settings page's search (LogosSections'), shared
// by both inspectors and cleared on every section switch. Counts come from
// appsInspector.table's ModulesFilterProxy; the expected "package" count is
// derived from a snapshot of the roles the proxy matches. The "zzz" absence
// walk is first proven against the rendered badges with the search empty,
// so an empty result cannot pass vacuously.

test("apps inspector: search filters the table", async (app) => {
  await openAppsInspector(app);
  await requireVisibleView(app, "appsInspectorView", "Apps Inspector view to become visible");

  const table = await requireObject(app, "appsInspector.table");
  const search = await searchFieldOn(app, SETTINGS_SEARCH);
  await search.normalize();

  const initialCount = await waitForModuleTable(app, table.id, "apps table to populate");
  const rows = await snapshotModuleSearchRows(app, table.id, initialCount);
  const expectedMatches = countSearchMatches(rows);
  if (expectedMatches < 1) {
    throw new Error(
      'no snapshot row matches "package" although package_manager_ui is always ' +
      `installed (rows=${JSON.stringify(rows)})`);
  }

  // Rendered "Loaded" / "Not loaded" badge texts under the table.
  const isBadgeText = (text) => {
    const t = text.replace(/[()]/g, "").trim().toLowerCase();
    return t === "loaded" || t === "not loaded";
  };
  const collectStatusTexts = async () => (await collectTextNodes(app, table.id))
    .map((n) => n.text).filter((t) => typeof t === "string" && isBadgeText(t));

  // Positive control: other rows carry "Main UI" / dependency wording, hence at-least.
  const badgeRows = rows.filter((row) => {
    const t = row.statusText.trim().toLowerCase();
    return t === "loaded" || t === "not loaded";
  }).length;
  if (badgeRows >= 1) {
    await app.waitFor(async () => {
      const found = await collectStatusTexts();
      if (found.length < badgeRows) {
        throw new Error(
          `status-text walk found ${found.length} badge texts (${JSON.stringify(found)}) ` +
          `with the search empty, but the snapshot has ${badgeRows} badge rows`);
      }
    }, { timeout: 5000, interval: 250, description: "status-text walk to see the rendered badges" });
  }

  await expectSearchRoundTrip(app, {
    tableId: table.id,
    initialCount,
    rows,
    expectedMatches,
    onNoMatch: async () => {
      const leftovers = await collectStatusTexts();
      if (leftovers.length !== 0) {
        throw new Error(
          `status texts still rendered with zero matches: ${JSON.stringify(leftovers)}`);
      }
    },
  });
});

// --- Settings (A18) — Apps Inspector unload/reload of a non-visible UI plugin ---
//
// "Non-visible" means loaded but not on screen: for a UI plugin, loaded and
// docked are one state (UIPluginManager::onPluginLoaded always opens the
// dock), so the test keeps the Settings section current while fixture A's
// dock sits behind it. The reload is not silent either — loading reopens the
// dock and flips the shell to the workspace section
// (MainContainer::onPluginWindowRequested / onNavigateToApps) — so every
// read goes through backend.uiModulesModel and the row's toggle, which stay
// instantiated whatever section is current, never through what is on screen.

test("apps inspector: unload/reload of a non-visible UI plugin", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);
  if (await requireFixtureA(app, "A18", () => findFixtureATile(app),
                            "fixture A sidebar tile to appear") === null) {
    return;
  }

  // Fixture A's row in the source model, read on the welcome anchor
  // (`backend` in scope there).
  const modelRow = () => moduleModelRow(app, welcome.id, "backend.uiModulesModel", FIXTURE_A.name);

  // The tile moves between the loaded/unloaded Repeaters on every flip (same
  // objectName, new object), so presence is a retried re-find.
  const requireTile = (when) => app.waitFor(() => findFixtureATile(app),
    { timeout: UI_TIMEOUT_MS, interval: 250, description: `fixture A tile to be present ${when}` });

  // One gate bundle per state: badge text (StatusTextRole, what the row's
  // ModuleStatusBadge renders), source-model isLoaded, toggle text, tile.
  const expectState = async (loaded, when) => {
    await expectUiModuleRow(app, welcome.id, FIXTURE_A.name, loaded, when, async () => {
      assertEq((await loadToggleState(app, FIXTURE_A.name)).text,
               loaded ? "Unload" : "Load", `toggle text ${when}`);
    });
    await requireTile(when);
  };

  // Setup: load fixture A. prepare() closes docks; a local run may already have it open.
  const before = await modelRow();
  if (before === null || before.isLoaded !== true) {
    if (!(await openFixtureA(app, "A18", welcome.id, workspace.id))) return;
  }

  // Settings → Apps Inspector. Clear the search so the row is in the proxy.
  await openAppsInspector(app);
  const search = await searchFieldOn(app, SETTINGS_SEARCH);
  await search.normalize();
  await requireObject(app, "appsInspector.table");

  // Before the unload: proves the setup, so the unload is not vacuous.
  await expectState(true, "before unload");

  // The unload is queued behind the click (UIPluginManager::unloadUiModule).
  await clickLoadToggle(app, FIXTURE_A.name, "Unload", "clicking the toggle to unload");
  await expectState(false, "after unload");

  await clickLoadToggle(app, FIXTURE_A.name, "Load", "clicking the toggle to reload");
  await expectState(true, "after reload");

  // Restore: the reload reopened the dock; closing it unloads again, ending
  // with dock count 0, the row "Not loaded" and the search empty — the
  // defined state the tests that follow start from.
  await waitForDockCount(app, workspace.id, 1, "reload to reopen fixture A's dock");
  await closeFixtureADock(app, workspace.id, "restore: fixture A dock to close");
  await expectUiModuleRow(app, welcome.id, FIXTURE_A.name, false, "after restore");
  await search.expectText("");
});
// --- Package Manager (A19) — unload/reload restores the Package Manager view ---
//
// Regression guard for the M1 fix (da5da84). PMUI renders in a fixed stack
// page, not a dock (the dock-close case is A32), so unload/reload exercises
// MainContainer's two intercepts: onPluginWindowRemoveRequested swaps the
// stale page for a fresh placeholder and nulls m_pmuiWidget, and a reload's
// onPluginWindowRequested re-intercepts package_manager_ui while
// !m_pmuiWidget — folded back into the stack, never a dock (dockCount stays
// 0 throughout; `workspace.dock.<name>` objectNames do not exist). PMUI live
// is proven only by its own two strings ("Reload" is the shell's own chrome);
// absence after the unload is asserted
// as the exact negation of that same presence witness.

const PMUI_TOGGLE = loadToggleName(PMUI_NAME);

test("apps inspector: unload/reload of package_manager_ui restores the Package Manager view", async (app) => {
  const workspace = await requireWorkspace(app);
  const expectNoDock = async (when) =>
    assertEq(await evalOn(app, workspace.id, "dockCount"), 0,
             `WorkspaceArea.dockCount ${when}`);
  const placeholderCount = async () =>
    ((await app.findByProperty("text", PMUI_PLACEHOLDER)).matches || []).length;

  // Section click: lazy-loads PMUI on a cold start, re-shows it if this
  // process already loaded it. 45s — a cold load spawns a ui-host process
  // and waits on its ready handshake.
  await openPlugin(app, SECTION.packageManager, PMUI_TEXTS,
                   { ...sidebarSection, timeout: SLOW_LOAD_TIMEOUT_MS });
  await expectNoDock("after the Package Manager section click");

  // Settings → Apps Inspector. Clear the search so PMUI's row is in the proxy.
  await openAppsInspector(app);
  const search = await searchFieldOn(app, SETTINGS_SEARCH);
  await search.normalize();
  const table = await requireObject(app, "appsInspector.table");

  // PMUI's badge text (StatusTextRole), read from the table's proxy.
  const pmuiStatus = async () =>
    (await moduleModelRow(app, table.id, "model", PMUI_NAME))?.statusText ?? null;
  const toggleText = async () => (await loadToggleState(app, PMUI_NAME)).text;

  // Absence as the negation of the presence witness: the expectTexts call
  // that proved a string live must now fail for it. (A dead app would also
  // read as "absent", but G-ALIVE catches that in the epilogue.)
  const textPresent = async (text) => {
    try { await app.expectTexts([text]); return true; } catch { return false; }
  };

  // Before the unload: proves the setup, so the unload is not vacuous.
  await app.waitFor(async () => {
    assertEq(await pmuiStatus(), "Loaded", "PMUI status badge before unload");
    assertEq(await toggleText(), "Unload", `${PMUI_TOGGLE} text before unload`);
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: 'PMUI row to read "Loaded" before unload' });

  // Unload. Queued behind the click (UIPluginManager::unloadUiModule); stops
  // PMUI's ui-host and emits pluginWindowRemoveRequested — the Package
  // Manager page must fall back to the placeholder, never keep the stale
  // previously-shown view.
  await clickLoadToggle(app, PMUI_NAME, "Unload",
                        "clicking the toggle to unload package_manager_ui");
  await app.waitFor(async () => {
    assertEq(await pmuiStatus(), "Not loaded", "PMUI status badge after unload");
    assertEq(await toggleText(), "Load", `${PMUI_TOGGLE} text after unload`);
    assertEq(await placeholderCount(), 1, "placeholder labels after unload");
    for (const text of PMUI_TEXTS) {
      if (await textPresent(text)) {
        throw new Error(`PMUI string ${JSON.stringify(text)} still rendered after unload`);
      }
    }
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: "unload to restore the placeholder and drop PMUI's QML" });
  await expectNoDock("after the unload");

  // Reload. onPluginLoaded emits pluginWindowRequested; the intercept folds
  // the widget back into the stack and suppresses the navigate-to-workspace
  // that normally follows a load. 45s — fresh ui-host process again.
  await clickLoadToggle(app, PMUI_NAME, "Load",
                        "clicking the toggle to reload package_manager_ui");
  await app.waitFor(async () => {
    assertEq(await pmuiStatus(), "Loaded", "PMUI status badge after reload");
  }, { timeout: SLOW_LOAD_TIMEOUT_MS, interval: 500,
       description: 'PMUI row to read "Loaded" after reload' });
  await expectNoDock("after the reload");

  // Second section click shows the restored page: PMUI's own strings render
  // and the placeholder is gone. Ends with PMUI loaded and the Package
  // Manager section current — the state the section-click test establishes.
  await openPlugin(app, SECTION.packageManager, PMUI_TEXTS,
                   { ...sidebarSection, timeout: SLOW_LOAD_TIMEOUT_MS });
  assertEq(await placeholderCount(), 0, "placeholder labels after reload + click");
  await expectNoDock("after the reload + section click");
});
// --- Inspectors (Apps + Module) ---
//
// Regression test: navigating to Module Inspector must show auto-loaded core
// modules (package_manager, capability_module) with a "Loaded" status badge,
// not "Not loaded". The bug we hit was that
// MainUIBackend::refreshCoreModules() called logos_core_refresh_modules(),
// which re-ran ModuleRegistry::discoverInstalledModules() and wiped the
// `loaded` flag of every module via `m_modules.insert(qName, freshInfo)`.
// The whole list then rendered as Not loaded with no CPU/Mem stats.

test("apps inspector: shows installed UI plugins", async (app) => {
  await openAppsInspector(app);
  // Asserting ["Package Manager"] alone is vacuous: the sidebar's own
  // section button carries exactly that text, so it holds with the table
  // completely empty. Assert the RAW module name, which
  // AppsInspectorView.qml:187-192 renders in the row
  // (`visible: rowItem.label !== rowItem.name`). Measured on a fresh app:
  //   findByProperty(text,"Package Manager")   -> 2  (SidebarCircleButton, row)
  //   findByProperty(text,"package_manager_ui")-> 1  (the row's LogosText)
  //   findByProperty(text,"Main UI")           -> 0  (not an installed plugin)
  await waitForTexts(app, ["package_manager_ui"], "Apps Inspector list to populate");
});
// --- Settings (A32) — Apps Inspector unload of the visible app closes its dock
//
// Unloading the visible app closes its dock. This test opens fixture A and
// renders its payload first. The row's toggle ends in
// UIPluginManager::unloadUiModule (deferred through the event loop) →
// pluginWindowRemoveRequested → MainContainer::removePluginDock, the removal
// A4's closeDock takes, so the dock count drops to 0 and the active app
// clears. Nothing on that path switches the section: Settings stays current
// and the welcome page's host QQuickWidget sits hidden behind it, so the test
// switches to the workspace (backend index 0, the C++ WorkspaceArea —
// ContentViews.qml) before asserting the greeting. The reload goes through
// the sidebar tile, as the gate says; loading reopens the dock and flips the
// shell to the workspace by itself (MainContainer::onPluginWindowRequested /
// onNavigateToApps). Fixture A has no dependents, so no unload-cascade dialog
// is expected — one would hold the dock count at 1 and fail the first gate.
// Closes the dock again when this test opened it.

test("apps inspector: unloading the visible app closes its dock", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);

  // Open fixture A unless its dock is already open, and prove the payload
  // renders, so the unload closes a dock that is really on screen.
  const startDockCount = await ensureFixtureAOpen(app, "A32", welcome.id, workspace.id);
  if (startDockCount === null) return;
  await waitForTexts(app, [FIXTURE_A_TEXT], "fixture A payload text to render");

  // Settings → Apps Inspector. Clear the search so the row is in the proxy.
  await openAppsInspector(app);
  await (await searchFieldOn(app, SETTINGS_SEARCH)).normalize();
  await requireObject(app, "appsInspector.table");

  await clickLoadToggle(app, FIXTURE_A.name, "Unload", "clicking the toggle to unload fixture A");

  // Gate, after the unload: dock gone, active app cleared, badge "Not loaded"
  // — the badge read from the source model (StatusTextRole is what the row's
  // ModuleStatusBadge renders) rather than from the table's text: the model
  // is instantiated whatever section is current.
  await waitForDockCount(app, workspace.id, 0, "unload to close fixture A's dock");
  await waitForVisibleApp(app, welcome.id, "", "currentVisibleApp to clear after unload");
  await expectUiModuleRow(app, welcome.id, FIXTURE_A.name, false, "after unload");

  // The welcome page is back once the workspace section is current again.
  await evalOn(app, welcome.id, "backend.setCurrentActiveSectionIndex(0)");
  await app.waitFor(async () => {
    if (await welcomePageHidden(app, welcome.id)) {
      throw new Error("welcome page is still hidden after the unload");
    }
  }, { timeout: UI_TIMEOUT_MS, interval: 250, description: "welcome page to show after unload" });
  await waitForTexts(app, ["Welcome to Basecamp"], '"Welcome to Basecamp" greeting to render');

  // Reload through the tile: the unload moved it to the unloaded Repeater
  // (same objectName, new object), so presence is a retried re-find.
  await app.waitFor(() => findFixtureATile(app),
    { timeout: UI_TIMEOUT_MS, interval: 250, description: "fixture A tile to be present after unload" });
  if (!(await openFixtureA(app, "A32", welcome.id, workspace.id))) {
    throw new Error(`${FIXTURE_A_TILE} was present a moment ago but openFixtureA gave up`);
  }
  await waitForTexts(app, [FIXTURE_A_TEXT], "fixture A payload text to render after reload");

  await restoreFixtureADock(app, workspace.id, startDockCount, "fixture A dock to close after A32");
});
}

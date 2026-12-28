import {
  DEPSVC_NAME,
  FIXTURE_A,
  WALK_JS,
  assertEq,
  assertResponsive,
  backToModuleTable,
  clickLoadToggle,
  collectTextNodes,
  countSearchMatches,
  evalFields,
  evalOn,
  expectSearchRoundTrip,
  findByObjectName,
  invoke,
  loadToggleName,
  loadToggleState,
  moduleModelRow,
  moduleRowExpr,
  note,
  openApplications,
  openInterfaceView,
  openModuleInspector,
  openModuleInspectorWithLoadedRows,
  pollProperty,
  prepare,
  requireObject,
  requireSeeded,
  requireVisibleView,
  searchFieldOn,
  skip,
  snapshotModuleSearchRows,
  textShown,
  textState,
  waitForModuleTable,
  waitForTexts,
} from "./support.mjs";
import { SETTINGS_SEARCH, SLOW_UI_TIMEOUT_MS, UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'module inspector: auto-loaded modules show as Loaded with Unload action',
  'module inspector: loaded modules render CPU and memory stats',
  'module inspector: leaving and returning preserves loaded state',
  'module inspector: search filters the table',
  'module inspector: unloading a leaf module and reloading it',
  'module inspector: interface view lists methods/events and calls a method',
  'module inspector: interface view for a method-less module',
  'module inspector: asking again to unload a module others need waits for the answer',
  'recent apps: opened again it is recent; unloading what it runs on keeps its history',
];

export function register(test) {
test("module inspector: auto-loaded modules show as Loaded with Unload action", async (app) => {
  await openModuleInspectorWithLoadedRows(app);

  // ModuleStatusBadge renders "Loaded" for loaded modules and "Not loaded"
  // for unloaded ones (no parens). ModuleRowActions renders "Unload" (or
  // "Load"). With the refreshCoreModules bug, every module showed
  // "Not loaded" and only "Load" buttons appeared, so neither "Loaded" nor
  // "Unload" appeared anywhere in the Module Inspector table.
  await waitForTexts(app, ["Loaded", "Unload"], "loaded status and Unload button to appear");
});

test("module inspector: loaded modules render CPU and memory stats", async (app) => {
  await openModuleInspectorWithLoadedRows(app);

  // Live stats update every 2s. The current Module Inspector cell format
  // is "<num>%" for CPU and "<num> MB" for memory (the "CPU:" / "Mem:"
  // prefixes moved to the column headers). Verify the two column headers
  // are present AND that at least one numeric-with-unit value has rendered
  // — proof that the stats poll is actually populating rows.
  await waitForTexts(app, ["CPU", "Memory"], "CPU and Memory column headers to render", SLOW_UI_TIMEOUT_MS);
  await app.waitFor(
    async () => {
      const tree = await app.getTree({ depth: 40 });
      const treeStr = JSON.stringify(tree);
      // Same shape as the per-row cells: one or more digits, a decimal
      // point, then the fractional digit. A single \d misses 10.0% and
      // anything from 100.0 MB up.
      if (!/\d+\.\d%/.test(treeStr)) {
        throw new Error("No CPU percentage rendered for loaded modules");
      }
      if (!/\d+\.\d MB/.test(treeStr)) {
        throw new Error("No memory-in-MB rendered for loaded modules");
      }
    },
    { timeout: SLOW_UI_TIMEOUT_MS, interval: 2000, description: "CPU % and Memory MB values to appear" }
  );
});

test("module inspector: leaving and returning preserves loaded state", async (app) => {
  // Navigate to Settings → Module Inspector and wait for loaded modules.
  await openModuleInspectorWithLoadedRows(app);

  // Navigate away to a different top-level section (Applications).
  await openApplications(app);

  // Navigate back to Settings → Module Inspector.
  await openModuleInspector(app);

  // The previously-loaded modules must still show as "Loaded" with the Unload action.
  await waitForTexts(app, ["Package Manager", "Loaded", "Unload"],
                     "loaded state to be preserved after returning");
});

// --- Settings (A20) — Module Inspector search filters the table ---
//
// A17's sibling on the core-modules view: the same page-level
// settings.searchField drives moduleInspector.table's ModulesFilterProxy,
// which matches name / label / statusText / description / version — so a row
// can match "package" through its description, and the expected count is
// derived from a snapshot of those five roles, never hard-coded. It must be
// ≥ 2: package_manager and package_downloader are always present (they are
// among ModuleInspectorView's protectedModules). LogosTable's emptyText
// rendering is external to this repo and its text item may exist while
// hidden, so the "zzz" bullet checks *visible* text, with an empty-search
// control first proving the walk can tell shown from hidden.

test("module inspector: search filters the table", async (app) => {
  await openModuleInspector(app);
  await requireVisibleView(app, "moduleInspectorView", "Module Inspector view to become visible");

  const table = await requireObject(app, "moduleInspector.table");
  const search = await searchFieldOn(app, SETTINGS_SEARCH);
  await search.normalize();

  const initialCount = await waitForModuleTable(app, table.id, "modules table to populate");

  // Core-module rows expose the same ModuleInstanceRoles as the Apps table.
  const rows = await snapshotModuleSearchRows(app, table.id, initialCount);
  const expectedMatches = countSearchMatches(rows);
  if (expectedMatches < 2) {
    throw new Error(
      `only ${expectedMatches} snapshot rows match "package" although ` +
      "package_manager and package_downloader are always present " +
      `(rows=${JSON.stringify(rows)})`);
  }

  // Whether any *visible* descendant of the table renders the filtered-empty
  // text. QQuickItem.visible already folds in ancestor visibility.
  const emptyText = "No modules match the current filter.";
  const emptyTextShown = async () => (await collectTextNodes(app, table.id))
    .some((n) => typeof n.text === "string" && n.text.includes(emptyText) && n.visible === true);

  // Control: with rows present the empty text must not be shown, so the
  // no-match assertion below cannot hold vacuously.
  assertEq(await emptyTextShown(), false, "filtered-empty text shown with an empty search");

  await expectSearchRoundTrip(app, {
    tableId: table.id,
    initialCount,
    rows,
    expectedMatches,
    onNoMatch: async (noMatch) => {
      assertEq(await emptyTextShown(), true,
               `filtered-empty text shown for ${JSON.stringify(noMatch)}`);
    },
  });
});

// --- Settings (A21) — Module Inspector unload/reload of a leaf core module ---
//
// A18's sibling on the core-modules view, against the seeded fixture module
// depsvc (tests/fixtures/depsvc/, "Dep Service") — installed but NOT loaded
// at boot (nix/integration-test.nix), and the one kind of Module Inspector
// row whose toggle is not locked: the three bundled modules in
// ModuleInspectorView's protectedModules render theirs disabled, which is why
// this test cannot target them and instead asserts the lock at every
// checkpoint. depsvc declares no dependencies, so its unload takes
// UIPluginManager::unloadCoreModule's fast path: the cascade confirmation
// must never OPEN — its closed instance keeps its objectName in the tree
// (see OverlayDialogs.qml / installViaPmu), so the gate watches `visible`
// for the full 3 s rather than probing for absence. The test loads depsvc
// first as setup so the unload is not vacuous, and unloads it again at the
// end. prepare() also unloads depsvc if a test leaves it loaded.

const DEPSVC_TOGGLE = loadToggleName(DEPSVC_NAME);
const DEPSVC_STATUS = `moduleInspector.status.${DEPSVC_NAME}`;
const PROTECTED_MODULE_TOGGLES =
  ["package_manager", "package_downloader", "capability_module"].map(loadToggleName);

test("module inspector: unloading a leaf module and reloading it", async (app) => {
  await openModuleInspector(app);

  // Search cleared so depsvc's row is in the proxy.
  const search = await searchFieldOn(app, SETTINGS_SEARCH);
  await search.normalize();
  await requireObject(app, "moduleInspector.table");

  // depsvc is pre-seeded by nix/integration-test.nix, so in --ci its absence
  // is a failure; against a local app it is a skip (fixture A's policy).
  if (await requireSeeded(app, "A21", "depsvc fixture", async () => {
    const t = await findByObjectName(app.inspector, DEPSVC_TOGGLE);
    if (!t) throw new Error(`${DEPSVC_TOGGLE} not in the QML tree`);
    return t;
  }, "depsvc row to appear") === null) {
    return;
  }

  // A load flip rebuilds the row's delegate, so the badge is re-found on
  // every read rather than cached (as in A18/A19). Its rendered text and
  // depsvc's source-model row (`backend` is in scope on any shell item)
  // come from one evaluate, so they are of one moment.
  const badgeState = async () => {
    const b = await findByObjectName(app.inspector, DEPSVC_STATUS);
    if (!b) throw new Error(`${DEPSVC_STATUS} not in the QML tree`);
    return evalFields(app, b.id, {
      status: "text",
      row: moduleRowExpr("backend.settings.modules", DEPSVC_NAME),
    });
  };

  const expectProtectedLocked = async (when) => {
    for (const name of PROTECTED_MODULE_TOGGLES) {
      const t = await findByObjectName(app.inspector, name);
      if (!t) throw new Error(`${name} not in the QML tree ${when}`);
      assertEq(await evalOn(app, t.id, "enabled"), false, `${name} enabled ${when}`);
    }
  };

  // The CPU / memory cells carry no objectNames (ModuleInspectorView's
  // cpuCellComponent / memoryCellComponent), so they are read by climbing
  // from depsvc's status badge to the first ancestor whose subtree renders
  // the raw name "depsvc" (the module cell's second line — shown because the
  // label "Dep Service" differs) — that ancestor is the row container
  // spanning all five cells — then collecting every text under it. Scoping
  // to depsvc's OWN row matters: the stats test matches the
  // whole tree and is satisfied by any loaded module's numbers.
  const rowCellTexts = async () => {
    const b = await findByObjectName(app.inspector, DEPSVC_STATUS);
    if (!b) throw new Error(`${DEPSVC_STATUS} not in the QML tree`);
    return JSON.parse(await evalOn(app, b.id, `(() => {${WALK_JS}
      const hasName = (node) => {
        let hit = false;
        walk(node, (n) => {
          if (n.text === ${JSON.stringify(DEPSVC_NAME)}) hit = true;
          return !hit;
        });
        return hit;
      };
      let row = this;
      for (let up = 0; up < 15 && row && !hasName(row); up += 1) row = row.parent;
      if (!row || !hasName(row)) return "null";
      const texts = [];
      walk(row, (n) => { if (typeof n.text === "string") texts.push(n.text); });
      return JSON.stringify(texts);
    })()`));
  };

  const expectRowCells = (what, timeout, pred) => app.waitFor(async () => {
    const texts = await rowCellTexts();
    if (texts === null) {
      throw new Error("depsvc's row not reachable from its status badge");
    }
    if (!pred(texts)) {
      throw new Error(`${what}: row cell texts=${JSON.stringify(texts)}`);
    }
  }, { timeout, interval: 500, description: what });

  const cpuTextRe = /^\d+\.\d%$/;
  const memTextRe = /^\d+\.\d MB$/;

  // One gate bundle per state: badge text, source-model isLoaded, toggle
  // text — then the protected rows' lock, which must hold throughout.
  const expectState = async (loaded, when, timeout = UI_TIMEOUT_MS) => {
    await app.waitFor(async () => {
      const { status, row } = await badgeState();
      assertEq(status, loaded ? "Loaded" : "Not loaded", `depsvc status badge ${when}`);
      if (row === null) throw new Error(`${DEPSVC_NAME} not in backend.settings.modules`);
      assertEq(row.isLoaded, loaded, `coreModulesModel isLoaded ${when}`);
      assertEq((await loadToggleState(app, DEPSVC_NAME)).text, loaded ? "Unload" : "Load",
               `toggle text ${when}`);
    }, { timeout, interval: 500,
         description: `depsvc row to read ${loaded ? '"Loaded"' : '"Not loaded"'} ${when}` });
    await expectProtectedLocked(when);
  };

  // Signal-level click; the enabled check inside clickLoadToggle is here
  // also the proof that depsvc's toggle is NOT locked, unlike the protected
  // rows'.
  const clickToggle = (expectedText, what) =>
    clickLoadToggle(app, DEPSVC_NAME, expectedText, what);

  // Setup: depsvc is seeded installed-but-not-loaded, so load it first —
  // the unload below must not pass vacuously against a never-loaded row.
  // Tolerates a local run that already left it loaded.
  const before = (await badgeState()).row;
  if (before === null || before.isLoaded !== true) {
    await clickToggle("Load", "clicking the toggle to load depsvc (setup)");
  }
  await expectState(true, "after setup load", 20000);

  // Unload. Queued behind the click (UIPluginManager::unloadCoreModule);
  // nothing depends on depsvc, so no cascade dialog may OPEN — watched on
  // `visible` for the full 3 s, because the closed instance stays in the
  // tree under the same objectName.
  const cascade = await requireObject(app, "confirmationDialog.unloadCascade");
  await clickToggle("Unload", "clicking the toggle to unload depsvc");
  const cascadeSamples = await pollProperty(app, cascade.id, "visible", 3000,
    { until: (v) => v === true });
  if (cascadeSamples.some((s) => s.value === true)) {
    throw new Error(
      "unloadCascade dialog became visible for a leaf unload " +
      `(samples=${JSON.stringify(cascadeSamples)})`);
  }
  await expectState(false, "after unload");
  // Stats only mean something for a running module: both cells em-dash, and
  // no numeric cell may remain anywhere in the row.
  await expectRowCells("unloaded row to render em-dash CPU and memory cells", UI_TIMEOUT_MS,
    (texts) => texts.filter((t) => t === "—").length >= 2
            && !texts.some((t) => cpuTextRe.test(t))
            && !texts.some((t) => memTextRe.test(t)));

  // Reload.
  await clickToggle("Load", "clicking the toggle to reload depsvc");
  await expectState(true, "after reload", 20000);
  // Stats resumed: depsvc's own cells numeric within 15 s (stats poll ~2 s).
  await expectRowCells("reloaded row to render numeric CPU and memory cells", SLOW_UI_TIMEOUT_MS,
    (texts) => texts.some((t) => cpuTextRe.test(t))
            && texts.some((t) => memTextRe.test(t)));

  // Restore: unload again. prepare() does the same if this test leaves it loaded.
  await clickToggle("Unload", "clicking the toggle to unload depsvc (restore)");
  await expectState(false, "after restore");
});

// --- Settings (A22) — Module Inspector interface view lists and calls ---
//
// Against package_manager, bootstrap-loaded and holding a capability token —
// NOT the runtime-loaded depsvc, whose interface queries are the plan's open
// defect M3 (possible UI-thread stalls). The per-row "Interface" label
// repeats, so the page is opened via moduleInspectorView.openInterface, the
// hook the view exposes for automation; it takes a QString, which callMethod
// cannot marshal, hence evalOn. PluginInterfaceView carries no objectName of
// its own and is reached by type. Its "Methods"/"Events" headers exist in the
// tree even when hidden (`visible` binds on the list lengths), so the gate
// asserts visible text, not presence. The method to Call is picked from the
// view's own `methods` list by signature — zero-arg only, preferring the
// first query-style name (get/list/is/has prefix, e.g. package_manager's
// getInstalledPackages) over the first zero-arg, never by trial — because
// clicking runs backend.settings.callModuleMethod(name, method, "[]", "[]")
// synchronously against the real module in this process. The chosen
// name is logged and carried in every failure message. The call and Back each
// end with an explicit 2 s inspector round-trip (makeTest's epilogue allows
// 5 s; this gate guards a UI-thread stall harder).

test("module inspector: interface view lists methods/events and calls a method", async (app) => {
  const INTERFACE_MODULE = "package_manager";

  await openModuleInspector(app);
  const view = await requireVisibleView(app, "moduleInspectorView",
                                        "Module Inspector view to become visible");

  // Open the interface page: sets selectedPlugin + showingInterface, and the
  // StackLayout flips to the PluginInterfaceView.
  const iface = await openInterfaceView(app, view.id, INTERFACE_MODULE);
  await waitForTexts(app, [`Interface: ${INTERFACE_MODULE}`], "interface title to render");

  // Methods/events come back from the module over IPC as parsed JSON; an
  // entry is { name, signature?, description? } or a bare string.
  const nameOf = (m) => (typeof m === "string" ? m : String(m?.name ?? ""));
  const listOn = async (prop) =>
    JSON.parse(await evalOn(app, iface.id, `JSON.stringify(${prop})`));

  let methods = [];
  await app.waitFor(async () => {
    methods = await listOn("methods");
    if (!methods.some((m) => nameOf(m).length > 0)) {
      throw new Error(
        `no method with a non-empty name (methods=${JSON.stringify(methods)})`);
    }
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: `${INTERFACE_MODULE} methods to populate` });

  // Whether any *visible* descendant of the interface view renders `text`
  // exactly. QQuickItem.visible already folds in ancestor visibility.
  const headerShown = (text) => textShown(app, iface.id, text);

  // The headers are visible iff their lists are non-empty, so an empty
  // events list fails here, not silently.
  await app.waitFor(async () => {
    const events = await listOn("events");
    const eventName = events.map(nameOf).find((name) => name.length > 0);
    if (!eventName) {
      throw new Error(`no event with a non-empty name (events=${JSON.stringify(events)})`);
    }
    assertEq(await headerShown("Methods"), true,
             `"Methods" header visible (${methods.length} methods)`);
    assertEq(await headerShown("Events"), true,
             `"Events" header visible (events=${JSON.stringify(events)})`);
    assertEq(await headerShown(eventName), true,
             `event ${JSON.stringify(eventName)} visibly rendered`);
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: 'method/event lists to render' });

  // Zero-arg by signature, never by trial: only entries whose signature shows
  // an empty parameter list qualify (bare strings carry no arity and are
  // excluded). Prefer the first query-style name.
  const zeroArg = methods.filter((m) =>
    typeof m !== "string" && typeof m.signature === "string"
    && /\(\s*\)/.test(m.signature) && nameOf(m).length > 0);
  const chosen = zeroArg.find((m) => /^(get|list|is|has)/i.test(nameOf(m))) || zeroArg[0];
  if (!chosen) {
    throw new Error(
      `no zero-arg method on ${INTERFACE_MODULE} to call ` +
      `(methods=${JSON.stringify(methods)})`);
  }
  const methodName = nameOf(chosen);
  note("A22", `calling ${INTERFACE_MODULE}.${methodName}${chosen.signature}`);

  const call = await requireObject(app, `pluginInterface.call.${methodName}`);
  await evalOn(app, iface.id, 'resultText = ""');
  await invoke(app, call.id, "clicked", `clicking Call on ${methodName}`);

  // The result TextArea exists before the call (its enclosing box hides on
  // empty text), so the gate is its text, not its presence.
  const result = await requireObject(app, "pluginInterface.result");
  let resultText = "";
  await app.waitFor(async () => {
    resultText = await evalOn(app, result.id, "text");
    if (typeof resultText !== "string" || resultText.length === 0) {
      throw new Error(
        `pluginInterface.result=${JSON.stringify(resultText)} ` +
        `(expected non-empty after calling ${methodName})`);
    }
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: `result of ${methodName} to render` });
  if (/^error/i.test(resultText)) {
    throw new Error(
      `${methodName} result reads as an error: ${JSON.stringify(resultText.slice(0, 200))}`);
  }
  // The gate's prefix check alone cannot see the product's real failure
  // shape: CoreModuleManager::callMethod wraps success as {"result": ...}
  // and failure as {"error": "..."} (CoreModuleManager.cpp:160-196), so a
  // dead IPC path would render non-empty text starting with "{". Reject a
  // top-level "error" key too — "result" is the only key a success carries.
  try {
    const parsed = JSON.parse(resultText);
    if (parsed && typeof parsed === "object" && "error" in parsed) {
      throw new Error(
        `${methodName} call failed: ${JSON.stringify(resultText.slice(0, 200))}`);
    }
  } catch (e) {
    if (!(e instanceof SyntaxError)) throw e;
    // Non-JSON text is fine — the gate only forbids error results.
  }
  await assertResponsive(app, { timeoutMs: 2000 });

  await backToModuleTable(app, view.id);
});

// --- Settings (A23) — Module Inspector interface view, method-less module ---
//
// A22's empty complement: a module whose moduleMethods returns []
// must render the "No methods available for this plugin." empty state, no
// "Methods" header and no Call buttons. The plan keeps method-less fixtures
// out of the PR gate (skip-if-absent), so the module is found among what the
// process already runs: ONLY the three boot-loaded core modules
// (ModuleInspectorView's protectedModules) are probed, in order. Nothing
// else is safe to touch — the backend call is unguarded, and against an
// unloaded module QtRO still reports connected and the remote call blocks
// the GUI thread ~20 s per attempt (PackageCoordinator.cpp documents this);
// runtime-loaded modules are the plan's open defect M3. If every candidate
// reports methods, the skip line carries each count so the plan can grow a
// fixture. The empty-state LogosText and the "Methods" header both exist in
// the tree regardless (`visible` binds on methods.length), so the gate walks
// the view's descendants and asserts found/shown, never bare text presence.

test("module inspector: interface view for a method-less module", async (app) => {
  // Boot-loaded core modules, in probe order (ModuleInspectorView.qml's
  // protectedModules).
  const CANDIDATES = ["package_manager", "package_downloader", "capability_module"];

  await openModuleInspector(app);
  const view = await requireVisibleView(app, "moduleInspectorView",
                                        "Module Inspector view to become visible");

  // The same call PluginInterfaceView makes from QML: a JSON array string,
  // "[]" when the module reports no methods. Evaluated in the view's scope,
  // where `backend` is available.
  let chosen = null;
  const counts = [];
  for (const name of CANDIDATES) {
    const raw = await evalOn(
      app, view.id, `backend.settings.moduleMethods(${JSON.stringify(name)})`);
    let methods = null;
    try { methods = JSON.parse(raw); } catch { /* non-JSON caught below */ }
    if (!Array.isArray(methods)) {
      throw new Error(
        `moduleMethods(${name}) did not return a JSON array: `
        + JSON.stringify(String(raw).slice(0, 200)));
    }
    counts.push({ name, count: methods.length });
    if (!chosen && methods.length === 0) chosen = name;
  }
  if (chosen === null) {
    const summary = counts
      .map(({ name, count }, i) => `${name}: ${count}${i === 0 ? " methods" : ""}`)
      .join(", ");
    skip("A23", `no method-less module among the boot-loaded modules (${summary})`);
    return;
  }
  note("A23", `method-less module ${chosen}`);

  // Open the interface page the same way A22 does.
  const iface = await openInterfaceView(app, view.id, chosen);
  await assertResponsive(app, { timeoutMs: 2000 });
  await waitForTexts(app, [`Interface: ${chosen}`], "interface title to render");

  // Whether any descendant of the interface view carries `text` exactly, and
  // whether one of those is shown. QQuickItem.visible already folds in
  // ancestor visibility.
  const EMPTY_TEXT = "No methods available for this plugin.";
  await app.waitFor(async () => {
    const methods = JSON.parse(await evalOn(app, iface.id, "JSON.stringify(methods)"));
    assertEq(methods.length, 0, `${chosen} methods.length in the interface view`);

    // Empty state shown; "Methods" header present in the tree but hidden
    // (its complement: `visible` binds on methods.length > 0).
    const empty = await textState(app, iface.id, EMPTY_TEXT);
    assertEq(empty.found, true, `empty-state text ${JSON.stringify(EMPTY_TEXT)} in the tree`);
    assertEq(empty.shown, true, `empty-state text ${JSON.stringify(EMPTY_TEXT)} visible`);
    const header = await textState(app, iface.id, "Methods");
    assertEq(header.found, true, '"Methods" header in the tree');
    assertEq(header.shown, false, '"Methods" header visible');
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: `empty state to render for ${chosen}` });

  // No Call button anywhere under the view: each method row's Button is named
  // pluginInterface.call.<method>, and findByObjectName matches exact names,
  // so walk the descendants for the prefix instead.
  const callButtons = (await collectTextNodes(app, iface.id))
    .map((n) => n.objectName)
    .filter((name) => typeof name === "string" && name.startsWith("pluginInterface.call."));
  assertEq(callButtons.length, 0,
           `pluginInterface.call.* buttons in the view (${JSON.stringify(callButtons)})`);

  await backToModuleTable(app, view.id);
});

// --- Settings (A21b) — asking again to unload waits for the answer ---
//
// dep_user_app (FIXTURE_DEPENDENT, seeded by nix/integration-test.nix) needs
// depsvc, so with it open, unloading depsvc asks the person first
// (UIPluginManager's unload cascade). A second request for depsvc while that
// question is open must wait for the answer, not unload depsvc behind it.
// Cancelling keeps depsvc loaded. Ends in the boot state: neither loaded.

test("module inspector: asking again to unload a module others need waits for the answer", async (app) => {
  const welcome = await requireObject(app, "welcomePage.greeting");
  const row = (model, name) => moduleModelRow(app, welcome.id, model, name);
  const loaded = async (model, name) => (await row(model, name))?.isLoaded === true;
  if (await requireSeeded(app, "A21b", "dep_user_app fixture", async () => {
    if ((await row("backend.settings.apps", "dep_user_app")) === null)
      throw new Error("dep_user_app not in backend.settings.apps");
    return true;
  }, "dep_user_app row to appear") === null) {
    return;
  }

  const dialog = await requireObject(app, "confirmationDialog.unloadCascade");
  const open = async () => (await evalOn(app, dialog.id, "visible")) === true;
  const cancel = await requireObject(app, "confirmationDialog.unloadCascade.cancel");
  try {
    await evalOn(app, welcome.id, `backend.loadUiModule("dep_user_app")`);
    await app.waitFor(async () => {
      if (!(await loaded("backend.settings.apps", "dep_user_app"))) throw new Error("dep_user_app not loaded");
      if (!(await loaded("backend.settings.modules", "depsvc"))) throw new Error("depsvc not loaded");
    }, { timeout: 30000, interval: 500, description: "dep_user_app and depsvc to load" });
    assertEq(await open(), false, "unloadCascade visible before any unload");

    await evalOn(app, welcome.id, `backend.settings.unloadModule("depsvc")`);
    await app.waitFor(async () => { if (!(await open())) throw new Error("not open"); },
      { timeout: 15000, interval: 250, description: "the unload confirmation to open" });

    await evalOn(app, welcome.id, `backend.settings.unloadModule("depsvc")`);
    await new Promise((resolve) => setTimeout(resolve, 3000));
    assertEq(await loaded("backend.settings.modules", "depsvc"), true, "depsvc loaded after asking again");
    assertEq(await open(), true, "unloadCascade open after asking again");

    await app.inspector.send("click", { objectId: cancel.id });
    await app.waitFor(async () => { if (await open()) throw new Error("still open"); },
      { timeout: 15000, interval: 250, description: "the confirmation to close" });
    assertEq(await loaded("backend.settings.modules", "depsvc"), true, "depsvc loaded after cancelling");
  } finally {
    // The tests after this one share the instance: leave it as booted.
    if (await open()) await invoke(app, cancel.id, "clicked", "cancelling the unload (restore)");
    await evalOn(app, welcome.id, `backend.unloadUiModule("dep_user_app")`);
    await app.waitFor(async () => {
      if (await loaded("backend.settings.apps", "dep_user_app")) throw new Error("dep_user_app loaded");
    }, { timeout: 15000, interval: 500, description: "dep_user_app to unload" });
    await evalOn(app, welcome.id, `backend.settings.unloadModule("depsvc")`);
    await app.waitFor(async () => {
      if (await loaded("backend.settings.modules", "depsvc")) throw new Error("depsvc loaded");
    }, { timeout: 15000, interval: 500, description: "depsvc to unload" });
  }
});

// --- Recent apps — opened again, and what an app runs on unloaded ---
//
// An app opened again while it runs is recent again (it went through
// activateApp, which recorded nothing). Unloading depsvc, which dep_user_app
// runs on, tears dep_user_app's widget down while it stays installed: its
// recent and recently-closed history stays (teardown used to drop both).
// Ends in the boot state: neither app nor depsvc loaded.

test("recent apps: opened again it is recent; unloading what it runs on keeps its history", async (app) => {
  const welcome = await requireObject(app, "welcomePage.greeting");
  const row = (model, name) => moduleModelRow(app, welcome.id, model, name);
  const loaded = async (model, name) => (await row(model, name))?.isLoaded === true;
  const names = async (list) =>
    JSON.parse(await evalOn(app, welcome.id, `JSON.stringify(backend.home.${list}.map((a) => a.name))`));
  const waitLoaded = (model, name, want, description) => app.waitFor(async () => {
    if ((await loaded(model, name)) !== want) throw new Error(`${name} loaded: ${!want}`);
  }, { timeout: 30000, interval: 500, description });
  if (await requireSeeded(app, "recent", "dep_user_app fixture", async () => {
    if ((await row("backend.settings.apps", "dep_user_app")) === null)
      throw new Error("dep_user_app not in backend.settings.apps");
    return true;
  }, "dep_user_app row to appear") === null) {
    return;
  }

  const dialog = await requireObject(app, "confirmationDialog.unloadCascade");
  const open = async () => (await evalOn(app, dialog.id, "visible")) === true;
  // Its buttons, not the backend: only they close it.
  const confirm = await requireObject(app, "confirmationDialog.unloadCascade.confirm");
  const cancel = await requireObject(app, "confirmationDialog.unloadCascade.cancel");
  try {
    // Closed once, so Recently Closed has it; then open again.
    await evalOn(app, welcome.id, `backend.loadUiModule("dep_user_app")`);
    await waitLoaded("backend.settings.apps", "dep_user_app", true, "dep_user_app to load");
    await evalOn(app, welcome.id, `backend.unloadUiModule("dep_user_app")`);
    await waitLoaded("backend.settings.apps", "dep_user_app", false, "dep_user_app to close");
    await evalOn(app, welcome.id, `backend.loadUiModule("dep_user_app")`);
    await waitLoaded("backend.settings.apps", "dep_user_app", true, "dep_user_app to load again");
    await evalOn(app, welcome.id, `backend.loadUiModule(${JSON.stringify(FIXTURE_A.name)})`);
    await waitLoaded("backend.settings.apps", FIXTURE_A.name, true, "fixture A to load");
    await app.waitFor(async () => {
      assertEq((await names("recentApps")).slice(0, 2).join(), `${FIXTURE_A.name},dep_user_app`, "recent apps");
    }, { timeout: 10000, interval: 300, description: "fixture A, then dep_user_app, recent" });

    // Opened again while it runs: in front again.
    await evalOn(app, welcome.id, `backend.frame.open("dep_user_app")`);
    await app.waitFor(async () => {
      assertEq((await names("recentApps"))[0], "dep_user_app", "the most recent app");
    }, { timeout: 10000, interval: 300, description: "dep_user_app recent again" });

    // depsvc unloaded, and dep_user_app with it: still installed, its history stays.
    await evalOn(app, welcome.id, `backend.settings.unloadModule("depsvc")`);
    await app.waitFor(async () => { if (!(await open())) throw new Error("not open"); },
      { timeout: 15000, interval: 250, description: "the unload confirmation to open" });
    await app.inspector.send("click", { objectId: confirm.id });
    await app.waitFor(async () => { if (await open()) throw new Error("still open"); },
      { timeout: 15000, interval: 250, description: "the confirmation to close" });
    await waitLoaded("backend.settings.apps", "dep_user_app", false, "dep_user_app to go with depsvc");
    await waitLoaded("backend.settings.modules", "depsvc", false, "depsvc to unload");
    assertEq((await names("recentApps")).includes("dep_user_app"), true, "dep_user_app in recentApps");
    assertEq((await names("recentlyClosedApps")).includes("dep_user_app"), true,
             "dep_user_app in recentlyClosedApps");
  } finally {
    // The tests after this one share the instance: leave it as booted.
    if (await open()) await invoke(app, cancel.id, "clicked", "cancelling the unload (restore)");
    for (const name of [FIXTURE_A.name, "dep_user_app"]) {
      if (await loaded("backend.settings.apps", name))
        await evalOn(app, welcome.id, `backend.unloadUiModule(${JSON.stringify(name)})`);
    }
    await waitLoaded("backend.settings.apps", "dep_user_app", false, "dep_user_app to unload (restore)");
    if (await loaded("backend.settings.modules", "depsvc"))
      await evalOn(app, welcome.id, `backend.settings.unloadModule("depsvc")`);
    await waitLoaded("backend.settings.modules", "depsvc", false, "depsvc to unload (restore)");
  }
});
}

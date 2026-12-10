import {
  APPLICATIONS_TEXTS,
  assertEq,
  evalOn,
  findByObjectName,
  findByType,
  invoke,
  requireObject,
  requireWelcomePage,
  requireWorkspace,
  setQmlProperty,
  uniqueText,
  visibilityOf,
  waitForTexts,
} from "./support.mjs";
import { UI_TIMEOUT_MS, WELCOME_SEARCH } from "./constants.mjs";

export const names = [
  'welcome: first launch shows the welcome page',
  'welcome: a query swaps Recently Closed for results',
  'welcome: a query with no matches explains itself',
  'welcome: the filter chips scope which result rows show',
  'welcome: the page declares a ⌘K shortcut for the bridge to mirror',
  'welcome: "Discover Applications" navigates to Applications',
];

export function register(test) {
// Welcome page is up, greeting rendered. prepare() has already brought the shell here.

test("welcome: first launch shows the welcome page", async (app) => {
  const welcome = await requireWelcomePage(app);
  assertEq(await evalOn(app, welcome.id, "visible"), true, "WelcomePage visible");

  // One greeting for everyone: no name to address, so no "Welcome Back,".
  await waitForTexts(app, ["Welcome to Basecamp"], "greeting to render");
});
test("welcome: a query swaps Recently Closed for results", async (app) => {
  await setQmlProperty(app, WELCOME_SEARCH, 'text = "a"');

  await app.waitFor(async () => {
    if (await visibilityOf(app, "welcomePage.searchResults") !== true) {
      throw new Error("results section did not appear");
    }
    if (await visibilityOf(app, "welcomePage.recentlyClosed") === true) {
      throw new Error("Recently Closed still visible while searching");
    }
  }, { timeout: 5000, interval: 200, description: "results to replace Recently Closed" });

  // Clearing restores the resting state.
  await setQmlProperty(app, WELCOME_SEARCH, 'text = ""');
  await app.waitFor(async () => {
    if (await visibilityOf(app, "welcomePage.searchResults") === true) {
      throw new Error("results still visible after clearing the query");
    }
  }, { timeout: 5000, interval: 200, description: "results to clear" });
});

test("welcome: a query with no matches explains itself", async (app) => {
  const query = uniqueText("nomatch");
  await setQmlProperty(app, WELCOME_SEARCH, `text = ${JSON.stringify(query)}`);

  // A first query fetches the catalog, and the notice waits for that to end.
  await app.waitFor(async () => {
    if (await visibilityOf(app, "welcomePage.noResults") !== true) {
      throw new Error("no-results notice did not appear");
    }
  }, { timeout: 30000, interval: 200, description: "no-results notice" });

  await setQmlProperty(app, WELCOME_SEARCH, 'text = ""');
});

test("welcome: the filter chips scope which result rows show", async (app) => {
  await setQmlProperty(app, WELCOME_SEARCH, 'text = "a"');

  let chip = null;
  await app.waitFor(async () => {
    chip = await findByObjectName(app.inspector, "welcomePage.filterPackages");
    if (!chip) throw new Error("packages filter chip not found yet");
  }, { timeout: UI_TIMEOUT_MS, interval: 200, description: "packages filter chip" });
  const clicked = await app.inspector.send("callMethod", {
    objectId: chip.id, method: "clicked",
  });
  if (clicked.error) throw new Error(`callMethod(clicked) failed: ${clicked.error}`);

  // The apps row must yield to the active chip. The packages row may still be
  // empty on a bare install, so only the exclusion is asserted.
  await app.waitFor(async () => {
    if (await visibilityOf(app, "welcomePage.results.apps") === true) {
      throw new Error("applications row still visible under the packages filter");
    }
  }, { timeout: 5000, interval: 200, description: "apps row to hide" });

  await app.inspector.send("callMethod", { objectId: chip.id, method: "clicked" });
  await setQmlProperty(app, WELCOME_SEARCH, 'text = ""');
});

// ⌘K cannot be driven end-to-end here: the inspector cannot synthesise a key
// event into the offscreen QQuickWindow, and that window is never "active", so
// activeFocus is false for every item no matter what has focus. What IS
// assertable is the half that regressed before — that the page still declares
// the shortcut for ShortcutBridge to mirror onto the host. The bridge logs
// "bound N QML shortcut(s)" for the welcome pane when it picks it up.
test("welcome: the page declares a ⌘K shortcut for the bridge to mirror", async (app) => {
  // By objectName: AppManager, Settings and package_manager_ui declare Ctrl+K too.
  const sc = (await findByType(app, "QQuickShortcut"))
    .find((m) => m.objectName === "welcomePage.searchShortcut");
  if (!sc) throw new Error("no Shortcut declared on the welcome page");

  const info = JSON.parse(
    await evalOn(app, sc.id, "JSON.stringify({ s: nativeText, on: enabled })"));
  if (typeof info.s !== "string" || !/K$/i.test(info.s)) {
    throw new Error(
      `welcome page Shortcut nativeText=${JSON.stringify(info.s)} (expected ⌘K or Ctrl+K)`);
  }
  if (info.on !== true) throw new Error(`⌘K shortcut present but enabled=${info.on}`);
});

// Navigating away clears the welcome search.

test('welcome: "Discover Applications" navigates to Applications', async (app) => {
  // Typed before navigating, asserted cleared after: the welcome search must
  // not survive the page going away. WorkspaceArea clears it from hideEvent
  // because the root Item's `visible` stays true inside the offscreen host,
  // so only a real app can catch this regression.
  const typed = uniqueText("search");
  await setQmlProperty(app, WELCOME_SEARCH, `text = ${JSON.stringify(typed)}`);

  const button = await requireObject(app, "welcomePage.discoverApplications");
  await invoke(app, button.id, "clicked", 'clicking "Discover Applications"');
  await waitForTexts(app, APPLICATIONS_TEXTS, "Applications view to render");

  // The sidebar "Applications" delegate knows the section index it activates
  // (onClicked passes _d.workspaceSections.length + index); only objects in
  // SidebarPanel's delegate scope resolve that expression, which also tells
  // the button apart from same-text headers.
  const sidebarHits = await app.findByProperty("text", "Applications");
  let appsButtonId = null;
  let applicationsIndex = null;
  for (const m of sidebarHits.matches ?? []) {
    const res = await app.inspector.send("evaluate", {
      objectId: m.id, expression: "_d.workspaceSections.length + index",
    });
    if (!res.error && typeof res.result === "number") {
      appsButtonId = m.id;
      applicationsIndex = res.result;
      break;
    }
  }
  if (appsButtonId === null) {
    throw new Error('sidebar "Applications" button (with section index in scope) not found');
  }
  await app.waitFor(async () => {
    assertEq(await evalOn(app, appsButtonId, "backend.currentActiveSectionIndex"),
             applicationsIndex, "backend.currentActiveSectionIndex");
  }, { timeout: UI_TIMEOUT_MS, interval: 500, description: "active section to become Applications" });

  // What observably hides the welcome page is its host, WorkspaceArea.
  const workspace = await requireWorkspace(app);
  assertEq(await evalOn(app, workspace.id, "visible"), false, "workspace visible");

  const field = await requireObject(app, WELCOME_SEARCH);
  const text = await evalOn(app, field.id, "text");
  if (text !== "") {
    throw new Error(
      `welcome search still holds ${JSON.stringify(text)} after navigating away ` +
      `(typed ${JSON.stringify(typed)}; WorkspaceArea::clearWelcomeSearch did not run)`);
  }
});
}

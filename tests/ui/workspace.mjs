import {
  FIXTURE_A,
  FIXTURE_A_TEXT,
  assertEq,
  clickFixtureATile,
  closeFixtureADock,
  ensureFixtureAOpen,
  evalOn,
  openFixtureA,
  quickWidgetHosts,
  requireWelcomePage,
  requireWorkspace,
  sleep,
  waitForTexts,
  waitForVisibleApp,
  welcomePageHidden,
} from "./support.mjs";
import { UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'workspace: opening an app replaces the welcome page with a dock',
  'workspace: closing the last dock brings the welcome page back',
  'workspace: re-clicking an open app does not create a second dock',
];

export function register(test) {
// Opening an app replaces the welcome page with a dock.

test("workspace: opening an app replaces the welcome page with a dock", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);
  if (!(await openFixtureA(app, "A3", welcome.id, workspace.id))) return;

  await app.waitFor(async () => {
    if (!(await welcomePageHidden(app, welcome.id))) {
      throw new Error("welcome page is still visible after the dock opened");
    }
  }, { timeout: 5000, interval: 250, description: "welcome page to hide" });

  await waitForTexts(app, [FIXTURE_A_TEXT], "fixture A payload text to render");
});

// --- Workspace (A4) — closing the last dock brings the welcome page back ---

test("workspace: closing the last dock brings the welcome page back", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);

  // Opens fixture A itself.
  if ((await ensureFixtureAOpen(app, "A4", welcome.id, workspace.id)) === null) return;

  await closeFixtureADock(app, workspace.id, "workspace dockCount to reach 0");

  await app.waitFor(async () => {
    if (await welcomePageHidden(app, welcome.id)) {
      throw new Error("welcome page is still hidden after closing the last dock");
    }
  }, { timeout: 5000, interval: 250, description: "welcome page to reappear" });

  await waitForTexts(app, ["Welcome to Basecamp"], "greeting to render", 5000);
  await waitForVisibleApp(app, welcome.id, "", "currentVisibleApp to clear");
});

// --- Workspace (A5) — re-clicking an open app does not create a second dock ---

test("workspace: re-clicking an open app does not create a second dock", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);
  if (!(await openFixtureA(app, "A5", welcome.id, workspace.id))) return;

  // The dock is already open and front-most. Re-found inside the retry:
  // the delegate may be mid-move between Repeaters, and a duplicate
  // activation click is harmless.
  await app.waitFor(() => clickFixtureATile(app),
    { timeout: UI_TIMEOUT_MS, interval: 500, description: "second click on fixture A tile" });

  // dockCount must stay 1 across a settle window: the load path defers
  // through singleShot timers, so a single read could miss a second dock.
  const settleDeadline = Date.now() + 2000;
  for (;;) {
    assertEq(await evalOn(app, workspace.id, "dockCount"), 1,
             "WorkspaceArea.dockCount after re-click");
    if (Date.now() >= settleDeadline) break;
    await sleep(250);
  }
  assertEq(await evalOn(app, welcome.id, "backend.currentVisibleApp"), FIXTURE_A.name,
           "backend.currentVisibleApp after re-click");

  // Fixture A's root is a plain Rectangle, so "one instance" is checked via
  // its host QQuickWidget's source and its unique payload text.
  const fixtureHosts = (await quickWidgetHosts(app))
    .map((h) => h.source)
    .filter((s) => typeof s === "string"
                   && s.includes(`/${FIXTURE_A.name}/`) && s.endsWith("Main.qml"));
  if (fixtureHosts.length !== 1) {
    throw new Error(
      `${fixtureHosts.length} QQuickWidget(s) sourced from fixture A's Main.qml ` +
      `(expected exactly 1): ${JSON.stringify(fixtureHosts)}`);
  }
  const textHits = await app.findByProperty("text", FIXTURE_A_TEXT);
  if (textHits.error) throw new Error(`findByProperty(text=payload) failed: ${textHits.error}`);
  assertEq((textHits.matches ?? []).length, 1, "instances of fixture A's payload text");

  await closeFixtureADock(app, workspace.id, "cleanup: fixture A dock to close");
});
}

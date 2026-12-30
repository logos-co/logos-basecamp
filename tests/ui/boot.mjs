import { existsSync, writeFileSync } from "node:fs";
import { resolve } from "node:path";
import {
  CI_MODE,
  assertEq,
  evalOn,
  openSettingsEntry,
  requireObject,
  requireWelcomePage,
  skip,
  visibilityOf,
} from "./support.mjs";
import { UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'welcome: nothing fetches the catalog before a view needs it',
  'welcome: Recently Closed is hidden until an app has been closed',
  'settings: a choice remembered in an earlier run names its apps',
];

// What the profile holds before Basecamp starts: a choice remembered in an
// earlier run, between two of the intent fixtures, where those are installed.
let seeded = false;
export function seed(userDir) {
  if (!existsSync(resolve(userDir, "plugins", "intent_requester_demo"))) return;
  writeFileSync(resolve(userDir, "intent-choices.json"), JSON.stringify({ rules: [{
    intent: "test.echo", requester: "intent_requester_demo", requesterId: "build:seeded",
    provider: "intent_provider_b", providerId: "build:seeded", createdAt: "2026-12-30T10:00:00Z",
  }] }));
  seeded = true;
}

export function register(test) {
// Nothing at launch reads the catalog, so nothing fetches it: no repository
// list yet, nothing loading. package_downloader is started at launch, but the
// first view that needs the catalog (a search below, or the App Manager)
// fetches both.
test("welcome: nothing fetches the catalog before a view needs it", async (app) => {
  const welcome = await requireWelcomePage(app);
  assertEq(await evalOn(app, welcome.id, "backend.appsLoading"), false, "backend.appsLoading");
  assertEq(await evalOn(app, welcome.id, "backend.settings.repositories.length"), 0,
           "backend.settings.repositories.length");
});
test("welcome: Recently Closed is hidden until an app has been closed", async (app) => {
  const page = await requireWelcomePage(app);
  const count = await evalOn(app, page.id, "backend.home.recentlyClosedApps.length");
  if (typeof count !== "number") {
    throw new Error(`recentlyClosedApps.length=${JSON.stringify(count)} (expected number)`);
  }

  // The section is bound to the list being non-empty, both ways round: an
  // empty heading over blank space is as wrong as a populated list not showing.
  const visible = await visibilityOf(app, "welcomePage.recentlyClosed");
  if (count === 0 && visible === true) {
    throw new Error("Recently Closed is visible with an empty list");
  }
  if (count > 0 && visible !== true) {
    throw new Error(`Recently Closed hidden with ${count} entries — the list is `
                  + "restored from disk, so this is the startup-race regression");
  }
});

// The rows are up before the installed packages, and so the apps' names, have
// been read (#612): until then a row has only the modules' names. Last here:
// what it opens in Settings is no longer a process that just started.
test("settings: a choice remembered in an earlier run names its apps", async (app) => {
  if (!seeded) {
    if (CI_MODE) throw new Error("intent fixtures missing (staged by build-installed.sh in --ci)");
    skip("settings", "the intent fixtures aren't installed");
    return;
  }
  await openSettingsEntry(app, "Intents", ["Remembered choices"]);
  await app.waitFor(async () => {
    // Looked up each time: rows are made anew when the list changes.
    const row = await requireObject(app, "intents.choice.test.echo.intent_requester_demo");
    assertEq(await evalOn(app, row.id, "subtitle"),
             "When Intent Requester asks, Provider B answers", "the row");
  }, { timeout: UI_TIMEOUT_MS, interval: 300, description: "the apps' names on the row" });
});
}

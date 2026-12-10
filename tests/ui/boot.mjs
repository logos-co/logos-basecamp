import {
  assertEq,
  evalOn,
  requireWelcomePage,
  visibilityOf,
} from "./support.mjs";

export const names = [
  'welcome: nothing fetches the catalog before a view needs it',
  'welcome: Recently Closed is hidden until an app has been closed',
];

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
}

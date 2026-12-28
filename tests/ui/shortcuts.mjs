import {
  assertEq,
  evalOn,
  openAppsInspector,
  openPlugin,
  requireObject,
} from "./support.mjs";
import { APP_MANAGER_SEARCH, SECTION, SETTINGS_SEARCH, SLOW_UI_TIMEOUT_MS, WELCOME_SEARCH } from "./constants.mjs";

export const names = [
  'shortcut bridge: ⌘K in AppManager focuses the search bar',
  "search chips show the platform's shortcut text (⌘K on macOS, Ctrl+K elsewhere)",
];

export function register(test) {
// ---------------------------------------------------------------------------
// ShortcutBridge end-to-end
// ---------------------------------------------------------------------------
test("shortcut bridge: ⌘K in AppManager focuses the search bar", async (app) => {
  await openPlugin(app, SECTION.applications, ["Not Installed", "Categories"],
                   { timeout: SLOW_UI_TIMEOUT_MS });

  // QML declares sequence: "Ctrl+K". QShortcut.key stringifies as NativeText
  // — "⌘K" on macOS, "Ctrl+K" elsewhere — so try both.
  const keyForms = ["Ctrl+K", "⌘K"];
  let mirrors = [];
  for (const value of keyForms) {
    const mirrorSearch = await app.inspector.send("findByProperty", {
      property: "key", value,
    });
    mirrors = (mirrorSearch.matches ?? []).filter(
      m => (m.type ?? "").startsWith("QShortcut")
    );
    if (mirrors.length > 0) break;
  }
  if (mirrors.length === 0) {
    throw new Error(
      `ShortcutBridge did not mirror Ctrl+K on the host (tried ${keyForms.join(", ")})`
    );
  }

  const activated = await app.inspector.send("callMethod", {
    objectId: mirrors[0].id, method: "activated",
  });
  if (activated.error) {
    throw new Error(`callMethod(activated) failed: ${activated.error}`);
  }

  // The page header's search, a toggle around the bar that takes the input.
  const search = await requireObject(app, APP_MANAGER_SEARCH);
  await app.waitFor(async () => {
    const focused = await evalOn(app, search.id, "searchBarItem.textInput.activeFocus");
    if (focused !== true)
      throw new Error(`searchBarItem.textInput.activeFocus = ${focused}, expected true`);
  }, { timeout: 3000, interval: 200, description: "search bar to focus" });
});

// A hardcoded "⌘K" chip drew tofu on Windows and named the wrong key on Linux.
test("search chips show the platform's shortcut text (⌘K on macOS, Ctrl+K elsewhere)", async (app) => {
  await app.click(SECTION.applications);
  const expected = process.platform === "darwin" ? "⌘K" : "Ctrl+K";
  for (const name of [WELCOME_SEARCH, APP_MANAGER_SEARCH]) {
    const bar = await requireObject(app, name);
    assertEq(await evalOn(app, bar.id, "shortcutHint"), expected, `${name} shortcutHint`);
  }
  // Settings' search is in the page only while an inspector is open.
  await openAppsInspector(app);
  const settingsBar = await requireObject(app, SETTINGS_SEARCH);
  assertEq(await evalOn(app, settingsBar.id, "shortcutHint"), expected, "settings.searchField shortcutHint");
});
}

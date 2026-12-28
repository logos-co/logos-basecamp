import {
  FIXTURE_A,
  PMUI_TEXTS,
  APPLICATIONS_TEXTS,
  assertEq,
  assertType,
  clickFixtureATile,
  evalOn,
  findFixtureATile,
  invoke,
  openFixtureA,
  openPlugin,
  requireObject,
  requireWelcomePage,
  requireWorkspace,
  sidebarSection,
} from "./support.mjs";
import { SECTION, SETTINGS_HOME_TEXTS, SLOW_LOAD_TIMEOUT_MS, UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'sidebar: footer shows the build type, with the version when present',
  "sidebar: active tile follows the frame's front across section switches",
  'sidebar: open multiple sections sequentially without failure',
];

export function register(test) {
// --- Sidebar (A6) — footer shows the build type, with the version when present ---
//
// Expectations are derived from backend.settings.buildVersion / backend.settings.portableBuild:
// nix builds bake "0.0.0-dev" when VERSION is absent, but a non-nix build can
// have an empty buildVersion, leaving the build-type token alone. Scoped to
// sidebar.buildLabel because DashboardView renders its own "Dev build".

test("sidebar: footer shows the build type, with the version when present", async (app) => {
  const footer = await requireObject(app, "sidebar.buildLabel");
  const buildVersion = assertType(await evalOn(app, footer.id, "backend.settings.buildVersion"),
                                  "string", "backend.settings.buildVersion");
  const isPortable = assertType(await evalOn(app, footer.id, "backend.settings.portableBuild"),
                                "boolean", "backend.settings.portableBuild");
  const isDevPortable = assertType(await evalOn(app, footer.id, "backend.settings.devPortableBuild"),
                                   "boolean", "backend.settings.devPortableBuild");
  const text = assertType(await evalOn(app, footer.id, "text"), "string", "footer text");

  // Exact comparison pins the " · " separator and rejects stray suffixes.
  const token = isDevPortable ? "Dev portable" : isPortable ? "Portable" : "Dev";
  assertEq(text, buildVersion.length > 0 ? `${buildVersion} · ${token}` : token,
           `footer text (buildVersion=${JSON.stringify(buildVersion)}, ` +
           `isPortableBuild=${isPortable}, isDevPortableBuild=${isDevPortable})`);
});

// --- Sidebar (A7) — the active tile follows the frame's front ---
//
// The tile's highlight binds `checked: modelData.name === frame.front` and a
// section click only flips the content stack, so the tile stays lit while
// Settings is front-most. Re-clicking it goes through launchUIModule →
// frame.open, which presents the open app: back to the workspace. Ends with
// the dock open.

test("sidebar: active tile follows the frame's front across section switches", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);
  const evalOnWelcome = (expression) => evalOn(app, welcome.id, expression);
  // Only the loaded Repeater's delegate carries the checked binding, so
  // every read re-finds the tile.
  const tileChecked = async () => evalOn(app, (await findFixtureATile(app)).id, "checked");

  if (!(await openFixtureA(app, "A7", welcome.id, workspace.id))) return;
  await app.waitFor(async () => {
    assertEq(await evalOnWelcome("backend.frame.section"), "workspace",
             "backend.frame.section after open");
    assertEq(await tileChecked(), true, "tile checked after open");
  }, { timeout: 5000, interval: 250, description: "workspace section active and tile lit" });

  // Section buttons carry no objectName: locate Settings by text + type.
  let settingsButton = null;
  await app.waitFor(async () => {
    const hits = await app.findByProperty("text", "Settings");
    settingsButton = (hits.matches ?? [])
      .find((m) => (m.type ?? "").includes("SidebarCircleButton")) || null;
    if (!settingsButton) throw new Error('sidebar "Settings" SidebarCircleButton not found');
  }, { timeout: UI_TIMEOUT_MS, interval: 500, description: '"Settings" sidebar button to exist' });
  const settingsChecked = () => evalOn(app, settingsButton.id, "checked");

  await invoke(app, settingsButton.id, "clicked", "clicking the Settings button");
  await app.waitFor(async () => {
    if ((await evalOnWelcome("backend.frame.section")) === "workspace") {
      throw new Error("still on the workspace after the Settings click");
    }
    assertEq(await settingsChecked(), true, "Settings button checked");
  }, { timeout: UI_TIMEOUT_MS, interval: 500, description: "Settings section to become active" });

  // Single-shot reads: a retried wait would mask a transient un-light.
  assertEq(await evalOnWelcome("backend.frame.front"), FIXTURE_A.name,
           "backend.frame.front while Settings is active");
  assertEq(await tileChecked(), true, "tile checked while Settings is active");

  await app.waitFor(() => clickFixtureATile(app),
    { timeout: UI_TIMEOUT_MS, interval: 500, description: "re-click on fixture A tile" });
  await app.waitFor(async () => {
    assertEq(await evalOnWelcome("backend.frame.section"), "workspace",
             "backend.frame.section after re-click");
  }, { timeout: UI_TIMEOUT_MS, interval: 500, description: "workspace section to reactivate" });

  assertEq(await tileChecked(), true, "tile checked after returning to the workspace");
  assertEq(await settingsChecked(), false, "Settings button checked after returning");
  assertEq(await evalOn(app, workspace.id, "dockCount"), 1, "WorkspaceArea.dockCount at end");
  assertEq(await evalOnWelcome("backend.frame.front"), FIXTURE_A.name,
           "backend.frame.front at end");
});
// --- Sidebar: sequential section opening ---
//
// Regression guard: opening multiple sidebar sections one after another
// must not crash, hang, or leave the sidebar in an inconsistent state.
// Each section is opened via its sidebar button, we wait for expected
// content to render, then move on to the next. Finally we verify each
// section is still reachable by switching back to it.
//
// (Previously this iterated launcher-installed plugins, but PMUI is now
// the only one and it lives behind a section button rather than the
// launcher, so this is now a section walk.)
test("sidebar: open multiple sections sequentially without failure", async (app) => {
  const sections = [
    { name: SECTION.applications, expect: APPLICATIONS_TEXTS },
    // Was ["Reload"] — rendered by basecamp's own panel headers regardless of
    // PMUI, so this leg of the walk asserted nothing. PMUI's header subtitle
    // can only come from PMUI. Every click here goes through sidebarSection
    // for the reason documented at the top of this file.
    { name: SECTION.packageManager, expect: [PMUI_TEXTS[0]] },
    { name: SECTION.settings, expect: SETTINGS_HOME_TEXTS },
  ];

  for (const section of sections) {
    await openPlugin(app, section.name, section.expect,
                     { ...sidebarSection, timeout: SLOW_LOAD_TIMEOUT_MS });
  }

  for (const section of sections) {
    await app.click(section.name, sidebarSection);
    await app.waitFor(
      async () => { await app.expectTexts(section.expect); },
      { timeout: UI_TIMEOUT_MS, interval: 500, description: `"${section.name}" still accessible` }
    );
  }
});
}

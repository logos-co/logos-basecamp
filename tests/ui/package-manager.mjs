import {
  PMUI_NAME,
  PMUI_PLACEHOLDER,
  PMUI_TEXTS,
  assertEq,
  evalOn,
  openPlugin,
  requireObject,
  requireWelcomePage,
  sidebarSection,
} from "./support.mjs";
import { SECTION, SLOW_LOAD_TIMEOUT_MS, UI_TIMEOUT_MS, PACKAGE_MANAGER_PAGE } from "./constants.mjs";
import { assertHostServicesGrantReached } from "../host-services-assert.mjs";

export const names = [
  "package_manager_ui: section click loads PMUI's own QML",
  'host-services: package_manager_ui completes a capability-gated call chain',
  'package manager: a reload while it is on screen keeps it on screen',
];

export function register(test) {
// --- Package Manager ---
//
// PMUI is no longer launched from the sidebar app launcher (filtered out
// in UIPluginManager::launcherApps); it now lives behind the dedicated
// "Package Manager" sidebar section button, which lazy-loads PMUI into
// MainContainer's QStackedWidget slot 2 on first click.
test("package_manager_ui: section click loads PMUI's own QML", async (app) => {
  // This used to assert ["Reload"], which is NOT evidence of anything: the
  // Reload button is rendered by basecamp's OWN InspectorPanelHeader.qml:85
  // and AppManagerPanelHeader.qml:71, inside ContentViews.qml, whose
  // StackLayout instantiates every page whether or not it is visible. So
  // "Reload" was in the object tree from startup, and the assertion held even
  // though PMUI had never been loaded, its dylib had never been mapped and
  // ui-host had never been spawned — see sidebarSection above.
  //
  // These two strings come from PMUI itself and from nowhere else:
  //   "Manage your plugins and packages." — logos-package-manager-ui
  //                                         src/qml/Panels/HeaderBar.qml
  //   "Types"                             — src/qml/Panels/CategorySidebar.qml
  // Neither appears anywhere in basecamp's own QML, so neither can be
  // satisfied unless PMUI's QML is live in MainContainer's stack slot 2 —
  // which requires the plugin to have loaded and its ui-host to be up.
  //
  // 45s, not the default 10s: the load spawns a ui-host process, waits on its
  // ready handshake (PluginLoader gives that 30s) and only then compiles the
  // QML.
  //
  // The click is a load only while the section page is still the placeholder.
  // prepare() does not unload a section app, and earlier cases (the sidebar
  // walk, the Apps Inspector reload) have already put PMUI in the stack. An
  // unload puts the placeholder back; the click then has to load it again.
  const welcome = await requireWelcomePage(app);
  const placeholderCount = async () =>
    ((await app.findByProperty("text", PMUI_PLACEHOLDER)).matches || []).length;
  const textPresent = async (text) => {
    try { await app.expectTexts([text]); return true; } catch { return false; }
  };
  await evalOn(app, welcome.id, `(backend.unloadUiModule(${JSON.stringify(PMUI_NAME)}), "unloaded")`);
  await app.waitFor(async () => {
    assertEq(await placeholderCount(), 1, "placeholder before the section click");
    for (const text of PMUI_TEXTS) {
      if (await textPresent(text)) {
        throw new Error(`PMUI string ${JSON.stringify(text)} still rendered before the click`);
      }
    }
  }, { timeout: UI_TIMEOUT_MS, interval: 500,
       description: "PMUI to unload back to its placeholder" });

  await openPlugin(app, SECTION.packageManager, PMUI_TEXTS,
                   { ...sidebarSection, timeout: SLOW_LOAD_TIMEOUT_MS });

  // The placeholder QLabel is removed from the stack the moment PMUI's real
  // widget is inserted (MainContainer's pluginWindowRequested intercept), so
  // its absence is a second, independent witness that the swap happened —
  // and it is exactly the object the old bare click was hitting.
  const stillPlaceholder = await app.findByProperty("text", PMUI_PLACEHOLDER);
  if ((stillPlaceholder.matches || []).length > 0) {
    throw new Error("PMUI placeholder is still in the stack — the real widget never arrived");
  }
});

// --- Host-services grant ---
//
// Loading PMUI proves its QML is live. It says nothing about whether PMUI
// can actually TALK to anything, and that gap is why this suite certified a
// build in which capability_module had been denied its token_registry /
// token_delivery grant: ui-host's every call came back
// "ModuleProxy: rejecting unauthorized call" (34 of them), PMUI rendered its
// chrome over an empty backend, and all 16 tests still passed.
//
// This one asserts the opposite direction — an outcome only a SUCCESSFUL
// privileged operation can produce. See tests/host-services-assert.mjs.
test("host-services: package_manager_ui completes a capability-gated call chain", async (app) => {
  await assertHostServicesGrantReached(app, { timeout: 90000, log: console.log });
});
// Reopen on a stopped Package Manager page is restartUiModule: the page must
// still be the one on screen once PMUI is back, not whatever the stack showed
// when the old page was taken out (the App Manager).
test("package manager: a reload while it is on screen keeps it on screen", async (app) => {
  await openPlugin(app, SECTION.packageManager, PMUI_TEXTS, { ...sidebarSection, timeout: SLOW_LOAD_TIMEOUT_MS });
  const stack = await requireObject(app, "contentStack");
  const pageShown = async () => {
    const res = await app.inspector.send("getProperties", { objectId: stack.id });
    const props = res.properties ?? res.result?.properties ?? [];
    return props.find((p) => p.name === "currentIndex")?.value;
  };
  assertEq(await pageShown(), PACKAGE_MANAGER_PAGE, "page shown before the reload");

  const welcome = await requireWelcomePage(app);
  await evalOn(app, welcome.id, `backend.restartUiModule(${JSON.stringify(PMUI_NAME)})`);
  await app.waitFor(async () => {
    assertEq(((await app.findByProperty("text", PMUI_PLACEHOLDER)).matches || []).length, 0,
             "placeholder after the reload");
    await app.expectTexts(PMUI_TEXTS);
    assertEq(await pageShown(), PACKAGE_MANAGER_PAGE, "page shown after the reload");
  }, { timeout: SLOW_LOAD_TIMEOUT_MS, interval: 500, description: "PMUI back, on screen" });
});
}

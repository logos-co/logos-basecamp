import {
  assertEq,
  assertType,
  evalFields,
  evalOn,
  findByObjectName,
  findByType,
  requireObject,
  sidebarSection,
  visibilityOf,
} from "./support.mjs";
import { UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  "overlay: hidden at launch, the dialog layer already has the window's size",
  "shell views: the welcome page and the overlay follow their width",
  "overlay: hidden, the dialog layer follows the window's size",
  "overlay: an install confirmation opens centred, as a sheet on a phone, and centred again",
];

async function setProp(app, objectId, property, value) {
  const res = await app.inspector.send("setProperty", { objectId, property, value });
  if (res.error) throw new Error(`setProperty(${property}) failed: ${res.error}`);
}

// The QQuickWidget the overlay dialogs live in (MainContainer's overlay):
// whether it shows, and its size.
async function overlayHost(app) {
  for (const m of await findByType(app, "QQuickWidget")) {
    const props = await app.inspector.send("getProperties", { objectId: m.id });
    const source = props.properties?.find((p) => p.name === "source")?.value;
    if (String(source).includes("/OverlayDialogs.qml"))
      return { visible: m.visible, width: m.geometry.width, height: m.geometry.height };
  }
  throw new Error("the overlay dialogs' QQuickWidget was not found");
}

// The overlay's root is the size of its widget, shown or not.
async function expectOverlaySized(app, overlay, what) {
  const host = await overlayHost(app);
  const root = await evalFields(app, overlay.id, { width: "width", height: "height" });
  if (!(host.width > 0 && host.height > 0))
    throw new Error(`${what}: the overlay's widget is ${host.width}×${host.height}`);
  assertEq(`${root.width}×${root.height}`, `${host.width}×${host.height}`,
           `${what}: the overlay root's size (its widget ${host.visible ? "shown" : "hidden"})`);
  return host;
}

// Registered before every other shared-session case. A hidden QQuickWidget
// gets no resize, so the overlay root stayed 0×0 until a dialog first showed
// it; once shown, it is sized for good and this check would no longer be
// about startup.
export function registerAtLaunch(test) {
  test("overlay: hidden at launch, the dialog layer already has the window's size", async (app) => {
    const overlay = await requireObject(app, "overlayDialogs");
    const host = await expectOverlaySized(app, overlay, "at launch");
    assertEq(host.visible, false, "the overlay's widget shown at launch");
  });
}

export function register(test) {
// --- Shell views follow their width ---
//
// Each full-window shell view tells its engine's Logos.Theme how wide it is,
// as the content views do, so the design system's phone type and touch sizes
// follow the window there too. The welcome page and the dialogs' overlay
// didn't: their Theme.viewWidth stayed 0, a desktop's, on any window.
test("shell views: the welcome page and the overlay follow their width", async (app) => {
  // The overlay is sized once it shows: a dialog first.
  const overlay = await requireObject(app, "overlayDialogs");
  await evalOn(app, overlay.id, '(loadFailedDialog.openWithLoadError("width_probe", "A width probe."), "opened")');
  await app.waitFor(async () => {
    if (!((await evalOn(app, overlay.id, "Window.width")) > 0)) throw new Error("the overlay is not shown yet");
  }, { timeout: UI_TIMEOUT_MS, interval: 250, description: "the overlay to show" });
  try {
    for (const name of ["welcomePage.greeting", "overlayDialogs"]) {
      const item = await requireObject(app, name);
      const seen = await evalOn(app, item.id, "Theme.viewWidth");
      const width = await evalOn(app, item.id, "Window.width");
      if (!(typeof seen === "number" && seen > 0 && Math.abs(seen - width) < 1)) {
        throw new Error(`${name}: Theme.viewWidth ${seen}, its window ${width}`);
      }
    }
  } finally {
    await evalOn(app, overlay.id, '(loadFailedDialog.close(), "closed")');
  }
});

// While hidden, the overlay follows the window: a dialog opening next lays out
// in the window it shows in. Shorter by 40 px, so no width class changes.
test("overlay: hidden, the dialog layer follows the window's size", async (app) => {
  const overlay = await requireObject(app, "overlayDialogs");
  const win = (await findByType(app, "Window")).find((m) => m.type === "Window");
  if (!win) throw new Error("the main window was not found");
  await app.waitFor(async () => {
    if ((await overlayHost(app)).visible) throw new Error("the overlay is showing");
  }, { timeout: 10000, interval: 250, description: "the overlay to be hidden" });
  const before = await expectOverlaySized(app, overlay, "before the resize");
  const props = await app.inspector.send("getProperties", { objectId: win.id });
  const minimumHeight = props.properties?.find((p) => p.name === "minimumHeight")?.value;
  assertType(minimumHeight, "number", "the window's minimumHeight");
  const height = win.geometry.height;
  if (height - 40 < minimumHeight)
    throw new Error(`the window can't be 40 px shorter (${height}, minimum ${minimumHeight})`);

  await setProp(app, win.id, "maximumHeight", height - 40);
  try {
    await app.waitFor(async () => {
      const host = await expectOverlaySized(app, overlay, "40 px shorter");
      if (host.height !== before.height - 40)
        throw new Error(`the overlay's widget is ${host.height} px high, not ${before.height - 40}`);
      assertEq(host.visible, false, "the overlay's widget shown by the resize");
    }, { timeout: 10000, interval: 250, description: "the hidden overlay to follow the window" });
  } finally {
    await setProp(app, win.id, "maximumHeight", 16777215);
    await setProp(app, win.id, "minimumHeight", height);
    await setProp(app, win.id, "minimumHeight", minimumHeight);
  }
  await app.waitFor(async () => {
    const host = await expectOverlaySized(app, overlay, "back to its height");
    if (host.height !== before.height)
      throw new Error(`the overlay's widget is ${host.height} px high, not ${before.height}`);
  }, { timeout: 10000, interval: 250, description: "the window back to its height" });
});

// The install confirmation: centred in the window, across and down (it opened
// at the top since #624); a sheet when the window is a phone's; and centred
// again once it is wide. A dialog closed as a sheet used to come back where
// the sheet slid out to, below the window.
test("overlay: an install confirmation opens centred, as a sheet on a phone, and centred again", async (app) => {
  const win = (await findByType(app, "Window")).find((m) => m.type === "Window");
  if (!win) throw new Error("the main window was not found");
  const props = await app.inspector.send("getProperties", { objectId: win.id });
  const minimumWidth = props.properties?.find((p) => p.name === "minimumWidth")?.value;
  assertType(minimumWidth, "number", "the window's minimumWidth");
  const width = win.geometry.width;
  if (minimumWidth > 390) throw new Error(`the window can't be 390 px wide (minimum ${minimumWidth})`);

  await app.click("Package Manager", sidebarSection);
  let store = null;
  await app.waitFor(async () => {
    store = await findByObjectName(app.inspector, "pmui.BackendStore");
    if (!store) throw new Error("Package Manager's view is not up yet");
  }, { timeout: 30000, interval: 500, description: "Package Manager's view" });
  const gate = await requireObject(app, "confirmationDialog.installGate");

  const opened = async (expect) => {
    await evalOn(app, store.id, '(logos.request("basecamp.packages.confirm_install", ' +
                                '{ name: "probe_centred" }, function () {}), "sent")');
    await app.waitFor(async () => {
      if ((await visibilityOf(app, "confirmationDialog.installGate")) !== true)
        throw new Error("no install confirmation yet");
    }, { timeout: 20000, interval: 250, description: `the install confirmation (${expect})` });
    try {
      await app.waitFor(async () => {
        const g = await evalFields(app, gate.id, {
          x: "x", y: "y", width: "width", height: "height",
          parentWidth: "parent.width", parentHeight: "parent.height", sheet: "sheet",
          footerBottom: "footer.mapToItem(parent, 0, footer.height).y",
        });
        const at = `at ${g.x},${g.y} (${g.width}×${g.height}) in ${g.parentWidth}×${g.parentHeight}`;
        if (g.footerBottom > g.parentHeight + 0.5)
          throw new Error(`its buttons end at ${g.footerBottom}, below the window: ${at}`);
        if (expect === "sheet") {
          if (!g.sheet || Math.abs(g.y + g.height - g.parentHeight) > 1)
            throw new Error(`not a sheet at the bottom: ${at}`);
        } else if (g.sheet || Math.abs(g.x - (g.parentWidth - g.width) / 2) > 1
                   || Math.abs(g.y - (g.parentHeight - g.height) / 2) > 1) {
          throw new Error(`not centred: ${at}${g.sheet ? " (a sheet)" : ""}`);
        }
      }, { timeout: 10000, interval: 250, description: `the confirmation ${expect}` });
    } finally {
      await evalOn(app, gate.id, '(close(), "closed")');
      await app.waitFor(async () => {
        if ((await visibilityOf(app, "confirmationDialog.installGate")) !== false)
          throw new Error("the confirmation is still up");
      }, { timeout: 15000, interval: 250, description: "the confirmation to close" });
    }
  };
  const widthIs = (w) => app.waitFor(async () => {
    const g = (await findByType(app, "Window")).find((m) => m.type === "Window").geometry;
    if (g.width !== w) throw new Error(`the window is ${g.width} px wide`);
  }, { timeout: 10000, interval: 250, description: `the window ${w} px wide` });

  await opened("centred");
  await setProp(app, win.id, "maximumWidth", 390);
  try {
    await widthIs(390);
    await opened("sheet");
  } finally {
    await setProp(app, win.id, "maximumWidth", 16777215);
    await setProp(app, win.id, "minimumWidth", width);
    await setProp(app, win.id, "minimumWidth", minimumWidth);
  }
  await widthIs(width);
  await opened("centred");
});
}

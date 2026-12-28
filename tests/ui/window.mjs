import { execFile } from "node:child_process";
import {
  FIXTURE_A,
  FIXTURE_A_TEXT,
  ensureFixtureAOpen,
  findByObjectName,
  invoke,
  requireWelcomePage,
  requireWorkspace,
  restoreFixtureADock,
  skip,
  sleep,
  waitForDockCount,
  waitForTexts,
  waitForVisibleApp,
} from "./support.mjs";
import { FAST_POLL_MS, UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'window: tray toggle restores a minimized window on the first click',
  'window: tray toggle hides a shown window',
  'window: Cmd+M minimize action is wired (macOS only)',
  'window: hide-to-tray and restore preserves open docks',
];

export function register(test) {
// --- Tray Show/Hide (issue #268) ---
//
// Drives the real Window through the inspector: showHideWindow is a private
// slot, so QMetaObject::invokeMethod reaches it without needing a system tray
// (headless CI has no tray daemon). The unit tests cover Qt's window-state
// semantics; these cover our state machine on top of them.

async function windowObject(app) {
  const win = await findByObjectName(app.inspector, "logosMainWindow");
  if (!win) throw new Error("objectName=logosMainWindow not found");
  return win.id;
}

async function windowProps(app, objectId) {
  const res = await app.inspector.send("getProperties", { objectId });
  const read = (name) => {
    const value = res.properties?.find(p => p.name === name)?.value;
    if (typeof value !== "boolean") {
      throw new Error(
        `property "${name}" missing or not a boolean (got ${JSON.stringify(value)}) ` +
        `— the inspector contract changed and these assertions no longer guard anything`);
    }
    return value;
  };
  return { visible: read("visible"), minimized: read("minimized") };
}

function stateLine(got) {
  return `visible=${got.visible} minimized=${got.minimized}`;
}

function stateMatches(got, expected) {
  return Object.entries(expected).every(([key, want]) => got[key] === want);
}

function expectedText(expected) {
  return Object.entries(expected).map(([k, v]) => `${k}=${v}`).join(" ");
}

// One read. Retrying a transition that went the wrong way and then corrected
// itself would hide it; waitForWindow only retries while the window is still
// on the way to `expected`.
async function assertWindowState(app, win, expected, when) {
  const got = await windowProps(app, win);
  if (!stateMatches(got, expected)) {
    throw new Error(`${when}: ${stateLine(got)} (expected ${expectedText(expected)})`);
  }
  return got;
}

// On X11 the minimized bit is advisory: Qt reports the old value until the
// window manager applies it. Poll for `want`, but a hide while we are waiting
// to be restored is #268 and fails at once — that must not be polled away.
async function waitForWindow(app, win, { want, forbidHidden = false, description }) {
  const started = Date.now();
  const deadline = started + UI_TIMEOUT_MS;
  const seen = [];
  let got = await windowProps(app, win);
  for (;;) {
    seen.push(`+${Date.now() - started}ms ${stateLine(got)}`);
    if (forbidHidden && got.visible === false) {
      throw new Error(
        `${description}: the window was hidden (${stateLine(got)}). ` +
        "A minimized window must be restored, not hidden again");
    }
    // Same sample assertWindowState would check. A second read can land back
    // on the advisory X11 bit and fail a transition that already happened.
    if (stateMatches(got, want)) return;
    if (Date.now() >= deadline) break;
    await sleep(FAST_POLL_MS);
    got = await windowProps(app, win);
  }
  try {
    await assertWindowState(app, win, want, description);
  } catch (err) {
    throw new Error(`${err.message}; saw ${seen.join(", ")}`);
  }
}

// show() does not clear minimized on X11. showHideWindow restores a window
// that is hidden or minimized, and would hide one that is already shown.
async function ensureWindowShown(app, win, description = "window shown again after the test") {
  const got = await windowProps(app, win);
  if (got.visible !== true || got.minimized !== false) {
    await invoke(app, win, "showHideWindow");
  }
  await waitForWindow(app, win, {
    want: { visible: true, minimized: false },
    description,
  });
}

function execOut(cmd, args) {
  return new Promise((resolve) => {
    execFile(cmd, args, { timeout: 2000, maxBuffer: 8 * 1024 * 1024 }, (err, stdout) => {
      resolve({
        missing: Boolean(err && err.code === "ENOENT"),
        failed: Boolean(err),
        stdout: stdout || "",
      });
    });
  });
}

// Offscreen has no window manager. A native Linux session on Wayland neither:
// the app picks Wayland when WAYLAND_DISPLAY is set. xcb, and a native X11
// session, do. There a missing xwininfo must not be treated as "already iconic".
function x11ProbeRequired() {
  if (process.platform !== "linux") return false;
  const platform = process.env.QT_QPA_PLATFORM;
  if (platform === "xcb") return true;
  if (platform) return false;
  return Boolean(process.env.DISPLAY) && !process.env.WAYLAND_DISPLAY;
}

function requireX11Tool(result, tool) {
  if (!x11ProbeRequired() || (!result.missing && !result.failed)) return;
  throw new Error(
    `${tool} failed, so a minimized window on X11 cannot be told from Qt's advisory bit. ` +
    "Install x11-utils (xwininfo and xprop).");
}

// Qt's minimized bit flips before the window manager has iconified the
// window. A restore sent in that gap only clears the bit, and the minimize
// still in flight sets it again. Mutter keeps the client mapped, so the
// signal is WM_STATE Iconic / _NET_WM_STATE_HIDDEN, not an unmap. Offscreen
// has no such window; the bit there is already the real state.
async function waitUntilIconic() {
  const deadline = Date.now() + UI_TIMEOUT_MS;
  while (Date.now() < deadline) {
    const tree = await execOut("xwininfo", ["-root", "-tree"]);
    requireX11Tool(tree, "xwininfo");
    if (tree.failed || !tree.stdout) return;
    const client = tree.stdout.split("\n").find((line) => line.includes('"Logos Basecamp": ("LogosBasecamp"'));
    const id = client?.match(/0x[0-9a-fA-F]+/)?.[0];
    // No client window: offscreen (the bit is already the real state), or the
    // window manager unmapped it and the minimize has landed.
    if (!id) return;
    const prop = await execOut("xprop", ["-id", id, "_NET_WM_STATE", "WM_STATE"]);
    requireX11Tool(prop, "xprop");
    if (prop.failed) return;
    if (prop.stdout.includes("_NET_WM_STATE_HIDDEN") || prop.stdout.includes("Iconic")) return;
    await sleep(FAST_POLL_MS);
  }
  throw new Error("X window was not iconic after minimize");
}

// Runs `body` against the main window, and leaves it shown afterwards so the
// next test does not inherit a minimized X11 window.
async function withMainWindow(app, body) {
  const win = await windowObject(app);
  try {
    await body(win);
  } finally {
    await ensureWindowShown(app, win);
  }
}

test("window: tray toggle restores a minimized window on the first click", async (app) => {
  await withMainWindow(app, async (win) => {
    await invoke(app, win, "showMinimized");
    await waitForWindow(app, win, {
      want: { minimized: true },
      description: "window minimized before the toggle",
    });
    await waitUntilIconic();
    await invoke(app, win, "showHideWindow");

    // Regression guard for #268: a minimized window is still visible() to Qt,
    // so a visibility-only toggle hid it again and the click did nothing.
    await waitForWindow(app, win, {
      want: { visible: true, minimized: false },
      forbidHidden: true,
      description: "after one toggle",
    });
  });
});

test("window: tray toggle hides a shown window", async (app) => {
  await withMainWindow(app, async (win) => {
    await ensureWindowShown(app, win, "window shown before the hide");
    await invoke(app, win, "showHideWindow");

    // Offscreen CI reports the window as active, so this can't cover the
    // background-window case: gating Hide on activation makes it unreachable
    // from the tray menu, and that stays a manual check.
    await waitForWindow(app, win, {
      want: { visible: false },
      description: "toggle left the window",
    });
  });
});

// --- Window (A30) — Cmd+M minimize action is wired (macOS only) -------------
//
// Window::createMenuBar (app/window.cpp) is compiled under Q_OS_MAC only: it
// adds a "Window" menu with a "Minimize" QAction, objectName
// logosMinimizeAction, shortcut Ctrl+M (Cmd+M on macOS), connected to
// QWidget::showMinimized. The test triggers the action itself through the
// inspector (QAction::trigger() is a public slot, reachable via callMethod)
// rather than injecting the key — the inspector has no reliable key
// injection, and the shortcut is the action's; the wiring is what is under
// test. Calling showMinimized directly would only test Qt.
//
// On Linux the action does not exist, so the test is a skip by construction
// and the Linux integration-test gate passes through this branch. The real
// run is the repository's test-macos CI job (same file, offscreen platform).
// There a missing action is a failure — the menu bar was not built — not a
// skip. The restore goes through showHideWindow, the tray's path, so the
// minimized→shown transition is asserted on this entry path too (#268).

test("window: Cmd+M minimize action is wired (macOS only)", async (app) => {
  if (process.platform !== "darwin") {
    skip("A30", "macOS only (logosMinimizeAction exists only in Q_OS_MAC builds)");
    return;
  }

  const action = await findByObjectName(app.inspector, "logosMinimizeAction");
  if (!action) {
    throw new Error(
      "QAction objectName=logosMinimizeAction not found on darwin (menu bar not created)");
  }
  if (!(action.type || "").startsWith("QAction")) {
    throw new Error(`logosMinimizeAction object is ${action.type}, expected QAction`);
  }

  await withMainWindow(app, async (win) => {
    // A defined start: shown and not minimized, so a later minimized=true can
    // only have come from the action.
    const start = await windowProps(app, win);
    if (start.minimized !== false || start.visible !== true) {
      await invoke(app, win, "showHideWindow");
    }
    await waitForWindow(app, win, {
      want: { visible: true, minimized: false },
      description: "window not in start state",
    });

    // QAction::trigger emits triggered() synchronously into showMinimized.
    await invoke(app, action.id, "trigger", "triggering logosMinimizeAction");
    await waitForWindow(app, win, {
      want: { minimized: true },
      description: "after trigger",
    });
    await waitUntilIconic();

    await invoke(app, win, "showHideWindow");
    await waitForWindow(app, win, {
      want: { visible: true, minimized: false },
      forbidHidden: true,
      description: "after tray toggle",
    });
  });
});

// --- Window (A31) — hide-to-tray and restore preserves open docks ------------
//
// Window::showHideWindow hides the QMainWindow only: the WorkspaceArea and its
// dock widgets stay alive, so a hidden-then-restored window still shows the
// app that was open. A hide that tore the docks down would read dockCount 0
// and currentVisibleApp "" after the restore (what closing looks like, A4).
// Closes the dock again when this test opened it.

test("window: hide-to-tray and restore preserves open docks", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);

  // Open fixture A unless its dock is already open, so the test stands alone.
  const startDockCount = await ensureFixtureAOpen(app, "A31", welcome.id, workspace.id);
  if (startDockCount === null) return;
  await waitForTexts(app, [FIXTURE_A_TEXT], "fixture A payload text to render");

  try {
    await withMainWindow(app, async (win) => {
      await ensureWindowShown(app, win, "window shown before the hide");
      await invoke(app, win, "showHideWindow");
      await waitForWindow(app, win, {
        want: { visible: false },
        description: "after hide toggle",
      });

      await invoke(app, win, "showHideWindow");
      await waitForWindow(app, win, {
        want: { visible: true, minimized: false },
        description: "after show toggle",
      });

      // The docks survived the hide: still one dock, fixture A still
      // front-most and its payload still rendered.
      await waitForDockCount(app, workspace.id, 1, "fixture A's dock to survive the restore");
      await waitForVisibleApp(app, welcome.id, FIXTURE_A.name,
                              "fixture A to be front-most after restore");
      await waitForTexts(app, [FIXTURE_A_TEXT], "fixture A payload text to render after restore");
    });
  } finally {
    await restoreFixtureADock(app, workspace.id, startDockCount,
                              "fixture A dock to close after A31");
  }
});
}

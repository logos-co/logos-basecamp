import {
  FIXTURE_A,
  assertEq,
  ensureFixtureAOpen,
  evalOn,
  findByObjectName,
  requireObject,
  requireWelcomePage,
  requireWorkspace,
  restoreFixtureADock,
  sleep,
} from "./support.mjs";
import { UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'open app: opening an installed app presents it once',
];

export function register(test) {
// --- Opening an app (A33) — an installed app is presented once ---
//
// The open request reached the launcher twice, through QML and through a
// queued call in C++, so an open app was presented twice per click.

test("open app: opening an installed app presents it once", async (app) => {
  const welcome = await requireWelcomePage(app);
  const workspace = await requireWorkspace(app);
  const startDockCount = await ensureFixtureAOpen(app, "A33", welcome.id, workspace.id);
  if (startDockCount === null) return;

  // Evaluated on the greeting, in WelcomePage.qml, where `root` is the page.
  // Basecamp's frame announces the app in front each time it presents one.
  const greeting = await requireObject(app, "welcomePage.greeting");
  await evalOn(app, greeting.id,
    `Qt.createQmlObject('import QtQuick; Connections { objectName: "test.presentProbe"; ' +
                        'target: backend.frame; property int presented: 0; ' +
                        'function onFrontChanged() { presented++ } }', root) !== null`);
  const probe = await findByObjectName(app.inspector, "test.presentProbe");
  if (!probe) throw new Error("the frontChanged probe was not created");

  await evalOn(app, welcome.id,
    `backend.openApp(${JSON.stringify(FIXTURE_A.name)}, "", true)`);
  await app.waitFor(async () => {
    if ((await evalOn(app, probe.id, "presented")) < 1) throw new Error("not presented yet");
  }, { timeout: UI_TIMEOUT_MS, interval: 250, description: "fixture A to be presented" });
  // The second presentation was a queued call: give it time to land.
  await sleep(1500);
  assertEq(await evalOn(app, probe.id, "presented"), 1, "times fixture A was presented");

  await evalOn(app, probe.id, "destroy()");
  await restoreFixtureADock(app, workspace.id, startDockCount, "cleanup: fixture A dock to close");
});
}

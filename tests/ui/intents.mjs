import { mkdirSync, readFileSync, renameSync, rmdirSync } from "node:fs";
import { resolve } from "node:path";
import {
  CI_MODE,
  assertEq,
  evalFields,
  evalOn,
  findByObjectName,
  invoke,
  openPlugin,
  openSettingsEntry,
  requireObject,
  sidebarSection,
  skip,
  sleep,
  visibilityOf,
} from "./support.mjs";
import { SLOW_UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'intents: an undeclared intent is refused without asking anyone',
  'intents: two providers raise the chooser, and only the chosen one hears',
  'intents: a single provider still asks before dispatching',
  'intents: the chooser opens once per request, and closes once',
  'intents: answering a request returns the user to the caller',
  'intents: cancelling also returns the user to the caller',
  'intents: a package confirmation closes when its request ends, and the next one shows',
  'intents: a hand-off leaves the user where it took them',
  'intents: a payload the provider declared unusable never reaches it',
  'intents: every permitted data shape survives the round trip',
  'intents: the word ambiguous never reaches a requester',
  'intents: a remembered choice answers without the chooser, and says so',
  'intents: a remembered choice survives its provider going and coming back',
  'intents: a revoked choice asks again',
];

export function register(test) {
// --- App-to-app intents -----------------------------------------------------
//
// These need the fixtures in tests/fixtures/intents staged into the app's
// --user-dir (see stage.sh). They are skipped when the fixtures are absent so a
// plain `node tests/ui-tests.mjs` against a normal install still runs green.

// The raw lookup behind the two anchors below: the requester view's root, or
// null while it is not up. Only openIntentRequester's retry may act on null.
async function findRequesterAnchor(app) {
  const found = await findByObjectName(app.inspector, "requesterRoot");
  return found ? found.id : null;
}

// ALWAYS resolve an objectId from the requester's own view before evaluating.
// The inspector falls back to the FIRST QQuickWidget's root when no objectId is
// given, and with several apps loaded that is very likely the wrong app — the
// assertion would then read a property that does not exist and pass vacuously.
//
// THROWS rather than returning null when the view has no root. openIntentRequester
// skips only when the sidebar tile itself is absent (and this is not --ci). A
// tile that is installed but never comes up must still fail: returning here
// used to turn "staged, never launched" into a green tick that asserted nothing.
async function requesterAnchor(app) {
  const anchor = await findRequesterAnchor(app);
  if (anchor === null) {
    throw new Error(
      "intent fixture not loaded — expected an item with objectName " +
      "'requesterRoot'. Stage tests/fixtures/intents via stage.sh into the " +
      "--user-dir, and make sure the test opened the app first.");
  }
  return anchor;
}

// The fixtures are staged on disk but not loaded until something opens them.
//
// Deliberately NOT openPlugin(): its expectTexts gate searches the shell's own
// QML tree and does not traverse into a plugin's separate engine, so it times
// out even after the app has loaded successfully. findByProperty does cross
// that boundary, so wait on the anchor itself.
const REQUESTER_TILE = "sidebar.app.intent_requester_demo";

async function openIntentRequester(app) {
  const tile = await findByObjectName(app.inspector, REQUESTER_TILE);
  if (!tile) {
    if (!CI_MODE) {
      skip("intents", `${REQUESTER_TILE} not installed`);
      return null;
    }
    throw new Error(
      `${REQUESTER_TILE} missing (tests/fixtures/intents is staged by ` +
      "build-installed.sh in --ci)");
  }
  await invoke(app, tile.id, "clicked", `clicking ${REQUESTER_TILE}`);
  let anchor = null;
  await app.waitFor(async () => {
    anchor = await findRequesterAnchor(app);
    if (anchor === null) throw new Error("requester view not up yet");
  }, { timeout: 20000, interval: 500, description: "intent requester view" });
  return anchor;
}

// The chooser (confirmation) dialog; `missing` names what its absence means.
// The dialog is there while closed too, so only `visible` says it opened.
function waitForIntentChooser(app, description, missing) {
  return app.waitFor(async () => {
    if (await visibilityOf(app, "intentChooserDialog") !== true) throw new Error(missing);
  }, { timeout: 8000, interval: 250, description });
}

// Clicks a provider's chooser delegate BY OBJECT ID, never by text.
//
// app.click() is a breadth-first substring walk that stops at the first
// clickable match, and "Provider B" also labels the app's SIDEBAR launcher.
// Clicking that launches the app directly and leaves the request unresolved —
// which looked exactly like a broken dispatch, and is the same trap this file
// already documents for "Package Manager". Throws before clicking when the
// delegate is absent, so it is safe to retry.
async function chooseProvider(app, provider, missing = `chooser has no delegate for ${provider}`) {
  const delegate = await findByObjectName(app.inspector, `intentProvider_${provider}`);
  if (!delegate) throw new Error(missing);
  await app.inspector.send("click", { objectId: delegate.id });
  // A row only selects (#612); Open is the answer.
  const confirm = await findByObjectName(app.inspector, "intentChooserConfirm");
  if (!confirm) throw new Error("chooser has no Open button");
  await app.inspector.send("click", { objectId: confirm.id });
}

// The dialog object exists before its ListView has built a row, so a single
// lookup races the delegate. Retrying is safe: chooseProvider clicks nothing
// until the row is there.
function chooseShownProvider(app, provider, missing, description) {
  return app.waitFor(
    () => chooseProvider(app, provider, missing),
    { timeout: 8000, interval: 250,
      description: description || `chooser to offer ${provider}` },
  );
}

// Returns null when that provider has no view up at all, and its lastHandled
// (possibly "") when it does. The distinction matters: "not loaded" and "loaded
// but silent" are different failures, and the old version conflated them by
// returning the first match's value regardless of which provider it belonged to.
async function providerMarker(app, which) {
  // Each provider root carries a UNIQUE objectName (providerRootA / …B) so
  // both harnesses can address one directly. Returns null when that provider
  // has no view up at all, and its lastHandled (possibly "") when it does —
  // "not loaded" and "loaded but silent" are different failures.
  const suffix = which.replace("intent_provider_", "").toUpperCase();
  const found = await app.inspector.send("findByProperty", {
    property: "objectName", value: `providerRoot${suffix}`,
  });
  if (!found.matches || !found.matches.length) return null;
  const r = await app.inspector.send("evaluate", {
    objectId: found.matches[0].id, expression: "root.lastHandled",
  });
  return typeof r.result === "string" ? r.result : "";
}

// backend.frame.front — "which app is the user actually looking at".
//
// Read through the overlay root because it lives in the SHELL's engine, where
// `backend` is a context property; a fixture's anchor is in the plugin's own
// engine and has no `backend` at all. This is the observable auto-return moves,
// so every assertion below turns on it.
async function currentVisibleApp(app) {
  const overlay = await app.inspector.send("findByProperty", {
    property: "objectName", value: "overlayDialogs",
  });
  if (!overlay.matches || !overlay.matches.length)
    throw new Error("shell overlay not found — cannot read backend state");
  const r = await app.inspector.send("evaluate", {
    objectId: overlay.matches[0].id, expression: "backend.frame.front",
  });
  return typeof r.result === "string" ? r.result : "";
}

// Ask for `intent`, then answer the confirmation with intent_provider_manual.
// Returns once the provider's view is up and the shell has actually moved
// there — the precondition every auto-return assertion needs, and the one that
// makes "it never returned" distinguishable from "it never left".
async function dispatchToManualProvider(app, anchor, intent) {
  await app.inspector.send("evaluate", {
    objectId: anchor, expression: `root.request("${intent}")`,
  });

  await chooseShownProvider(app, "intent_provider_manual", undefined, "confirmation dialog");

  await app.waitFor(async () => {
    const visible = await currentVisibleApp(app);
    if (visible !== "intent_provider_manual")
      throw new Error(`shell is on "${visible}", not the provider`);
  }, { timeout: 45000, interval: 500, description: "dispatch moved the user" });
}

// Wait until the manual provider is actually HOLDING a request.
//
// dispatchTo() presents the provider BEFORE delivering to it, so the shell
// arriving is not evidence the QML handler has run. The fixture's buttons are
// disabled until it has, so clicking on the strength of the navigation alone
// silently does nothing and the test fails much later, somewhere else.
async function waitForManualProviderHolding(app) {
  await app.waitFor(async () => {
    const found = await app.inspector.send("findByProperty", {
      property: "objectName", value: "providerRootManual",
    });
    if (!found.matches || !found.matches.length)
      throw new Error("manual provider view not up");
    const handled = await app.inspector.send("evaluate", {
      objectId: found.matches[0].id, expression: "root.lastHandled",
    });
    if (handled.result !== "waiting")
      throw new Error(`provider is "${handled.result}", not holding a request`);
  }, { timeout: 20000, interval: 500, description: "provider holding the request" });
}

// Click a button inside the manual provider's view.
async function clickInManualProvider(app, objectName) {
  const found = await app.inspector.send("findByProperty", {
    property: "objectName", value: objectName,
  });
  if (!found.matches || !found.matches.length)
    throw new Error(`manual provider has no ${objectName}`);
  await app.inspector.send("click", { objectId: found.matches[0].id });
}

async function lastResult(app, anchorId) {
  return (await app.inspector.send("evaluate", {
    objectId: anchorId, expression: "root.lastResult",
  })).result;
}

// Asks for test.echo and answers with provider_b and an "Always" of the
// chooser's: "app" (for this requester) or "any" (whichever app asks).
// prepare() takes it back before the next case.
async function rememberProviderB(app, anchor, option) {
  await app.inspector.send("evaluate", { objectId: anchor, expression: 'root.request("test.echo")' });
  await waitForIntentChooser(app, "intent chooser", "chooser did not appear");
  const always = await findByObjectName(app.inspector, `intentChooserRemember_${option}`);
  if (!always) throw new Error(`the chooser offers no Always option for "${option}"`);
  await app.inspector.send("click", { objectId: always.id });
  await chooseShownProvider(app, "intent_provider_b");
  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r !== "ok:intent_provider_b") throw new Error(`got "${r}"`);
  }, { timeout: 45000, interval: 500, description: "provider_b answered the chosen request" });
}

test("intents: an undeclared intent is refused without asking anyone", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;

  await app.inspector.send("evaluate", {
    objectId: anchor, expression: 'root.request("test.undeclared")',
  });
  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r !== "not_declared") throw new Error(`got "${r}", expected not_declared`);
  }, { timeout: 5000, interval: 200, description: "not_declared" });
});

test("intents: two providers raise the chooser, and only the chosen one hears", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;

  await app.inspector.send("evaluate", {
    objectId: anchor, expression: 'root.request("test.echo")',
  });

  // The chooser must appear — with no chooser mounted the broker fails closed,
  // so this also covers the guard that used to be defeated by the shell's
  // signal re-emit.
  await waitForIntentChooser(app, "intent chooser", "chooser did not appear");
  await chooseShownProvider(app, "intent_provider_b");

  // POSITIVE CONTROL AND ISOLATION IN ONE BODY. Asserting only that B stayed
  // empty passes trivially when nothing works at all — the requester's success
  // is what proves the path ran.
  //
  // The failure message names the STAGE the flow stalled at, because "got \"\""
  // is indistinguishable between "B never loaded", "B loaded but was never
  // dispatched to", and "B answered but the reply never arrived" — three very
  // different bugs. Offscreen runs are also slower than a real GUI, where this
  // path is known to work, so the budget is generous.
  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r === "ok:intent_provider_b") return;

    const bHandled = await providerMarker(app, "intent_provider_b");
    if (bHandled === null)
      throw new Error("provider_b view not up yet (still loading?)");
    if (!bHandled)
      throw new Error("provider_b loaded but never received the request");
    throw new Error(`provider_b is "${bHandled}" but requester still has "${r}"`);
  }, { timeout: 45000, interval: 500, description: "provider_b answered" });

  const aMarker = await providerMarker(app, "intent_provider_a");
  if (aMarker) throw new Error(`provider_a saw a request meant for b: "${aMarker}"`);
});

test("intents: a single provider still asks before dispatching", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;

  // test.solo is provided by intent_provider_a alone. One provider used to
  // dispatch straight through, which made it the SILENT case — an app that was
  // the only declarer of a capability got the request with no interaction at
  // all. Now it confirms like any other.
  await app.inspector.send("evaluate", {
    objectId: anchor, expression: 'root.request("test.solo")',
  });

  await waitForIntentChooser(app, "confirmation for one provider",
                             "single provider dispatched without asking");
  await chooseShownProvider(app, "intent_provider_a", "the sole provider is not offered in the dialog");

  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r !== "ok:intent_provider_a") throw new Error(`got "${r}"`);
  }, { timeout: 45000, interval: 500, description: "provider_a answered" });
});

// The chooser reached QML twice per request, through the seam that opens it
// and again as a re-emit of the broker's own signal, and came down twice.
test("intents: the chooser opens once per request, and closes once", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;
  const overlay = await findByObjectName(app.inspector, "overlayDialogs");
  if (!overlay) throw new Error("shell overlay not found");
  await evalOn(app, overlay.id,
    `Qt.createQmlObject('import QtQuick; Connections { objectName: "test.chooserProbe"; ' +
                        'target: backend; property int opened: 0; property int closed: 0; ' +
                        'function onIntentChooserRequested() { opened++ } ' +
                        'function onIntentChooserDismissed() { closed++ } }', root) !== null`);
  const probe = await findByObjectName(app.inspector, "test.chooserProbe");
  if (!probe) throw new Error("the chooser probe was not created");

  await app.inspector.send("evaluate", {
    objectId: anchor, expression: 'root.request("test.solo")',
  });
  await waitForIntentChooser(app, "confirmation for one provider", "the request raised no chooser");
  await chooseShownProvider(app, "intent_provider_a", "the sole provider is not offered in the dialog");
  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r !== "ok:intent_provider_a") throw new Error(`got "${r}"`);
  }, { timeout: 45000, interval: 500, description: "provider_a answered" });
  await sleep(500);

  const counts = await evalFields(app, probe.id, { opened: "opened", closed: "closed" });
  await evalOn(app, probe.id, "destroy()");
  assertEq(counts.opened, 1, "times the chooser opened for one request");
  assertEq(counts.closed, 1, "times the chooser closed for one request");
});

test("intents: answering a request returns the user to the caller", async (app) => {
  // The round trip. Dispatch already moves the user to the provider; this is
  // about the move BACK, which nothing did before — you approved something in
  // another app and were left standing there.
  //
  // The provider answers only when a button is pressed, so the return is
  // triggered by a real user action rather than by a timer, which is the whole
  // reason this fixture exists.
  const anchor = await openIntentRequester(app);
  if (!anchor) return;
  await dispatchToManualProvider(app, anchor, "test.manual");

  await waitForManualProviderHolding(app);
  await clickInManualProvider(app, "btnComplete");

  await app.waitFor(async () => {
    const visible = await currentVisibleApp(app);
    if (visible !== "intent_requester_demo")
      throw new Error(`still on "${visible}" — the user was never brought back`);
  }, { timeout: 20000, interval: 250, description: "returned to the requester" });

  // Navigation only. The result must still have been delivered — a return that
  // swallowed the answer would be worse than no return.
  const r = await lastResult(app, anchor);
  if (r !== "ok:intent_provider_manual")
    throw new Error(`returned, but the requester got "${r}"`);
});

test("intents: cancelling also returns the user to the caller", async (app) => {
  // Backing out is the outcome that most wants a ride home — the user decided
  // not to do the thing, and being parked in the provider afterwards is the
  // worst of both.
  const anchor = await openIntentRequester(app);
  if (!anchor) return;
  await dispatchToManualProvider(app, anchor, "test.manual");

  await waitForManualProviderHolding(app);
  await clickInManualProvider(app, "btnCancel");

  await app.waitFor(async () => {
    const visible = await currentVisibleApp(app);
    if (visible !== "intent_requester_demo")
      throw new Error(`still on "${visible}" after a cancel`);
  }, { timeout: 20000, interval: 250, description: "returned after cancel" });

  const r = await lastResult(app, anchor);
  if (r !== "cancelled") throw new Error(`expected cancelled, got "${r}"`);
});

// A package confirmation whose request ended closes, so it can't answer nobody
// or refuse the next one (#570). Here its requester goes away while it is up,
// with another installer's confirmation waiting behind it: that one shows. It
// used to be refused, the closed one still holding Basecamp's gate.
test("intents: a package confirmation closes when its request ends, and the next one shows", async (app) => {
  // Only the installer apps may ask (app/interfaces/DefaultApps.h): Package
  // Manager's screen asks here.
  await app.click("Package Manager", sidebarSection);
  let store = null;
  await app.waitFor(async () => {
    store = await findByObjectName(app.inspector, "pmui.BackendStore");
    if (!store) throw new Error("Package Manager's view is not up yet");
  }, { timeout: 30000, interval: 500, description: "Package Manager's view" });
  await evalOn(app, store.id, '(logos.request("basecamp.packages.confirm_install", ' +
                              '{ name: "probe_pkg" }, function () {}), "sent")');
  await app.waitFor(async () => {
    if ((await visibilityOf(app, "confirmationDialog.installGate")) !== true)
      throw new Error("no install confirmation yet");
  }, { timeout: 20000, interval: 250, description: "the install confirmation" });

  const welcome = await findByObjectName(app.inspector, "welcomePage.greeting");
  if (!welcome) throw new Error("no welcomePage.greeting to reach the backend through");
  // App Manager asks too; it waits behind the confirmation on screen.
  await evalOn(app, welcome.id, '(backend.frame.go("app_manager"), "applications")');
  let appManager = null;
  await app.waitFor(async () => {
    appManager = await findByObjectName(app.inspector, "appManager");
    if (!appManager) throw new Error("App Manager's view is not up yet");
  }, { timeout: 30000, interval: 500, description: "App Manager's view" });
  await evalOn(app, appManager.id, '(logos.request("basecamp.packages.confirm_install", ' +
                                   '{ name: "probe_next" }, function () {}), "sent")');
  const gate = await findByObjectName(app.inspector, "confirmationDialog.installGate");
  await evalOn(app, welcome.id, '(backend.unloadUiModule("package_manager_ui"), "unloaded")');
  try {
    await app.waitFor(async () => {
      const shown = await evalOn(app, gate.id, "visible ? moduleName : ''");
      if (shown !== "probe_next") throw new Error(`the gate shows ${JSON.stringify(shown)}`);
    }, { timeout: SLOW_UI_TIMEOUT_MS, interval: 250, description: "the waiting confirmation to show" });
    await evalOn(app, gate.id, '(close(), "closed")');
    await app.waitFor(async () => {
      if ((await visibilityOf(app, "confirmationDialog.installGate")) !== false)
        throw new Error("the confirmation is still up");
    }, { timeout: SLOW_UI_TIMEOUT_MS, interval: 250, description: "the confirmation to close" });
  } finally {
    await evalOn(app, welcome.id, '(backend.loadUiModule("package_manager_ui"), "loaded")');
  }
});

test("intents: a hand-off leaves the user where it took them", async (app) => {
  // THE PAIR IS THE POINT. Identical provider, identical button, identical
  // ok:true — differing only by "handoff": true in metadata.json. If the shell
  // returns here, the declaration is not being read.
  const anchor = await openIntentRequester(app);
  if (!anchor) return;
  await dispatchToManualProvider(app, anchor, "test.handoff");

  // Same button, same moment in the flow as the transaction above. WHEN a
  // provider answers is its own business; `handoff` governs only what the
  // shell does next, and holding both constant is what isolates that.
  await waitForManualProviderHolding(app);
  await clickInManualProvider(app, "btnComplete");

  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r !== "ok:intent_provider_manual")
      throw new Error(`hand-off not answered yet, requester has "${r}"`);
  }, { timeout: 20000, interval: 250, description: "hand-off answered" });

  // The answer has landed. Give the dwell floor room to fire a return if the
  // guard is broken — asserting immediately would pass even with the feature
  // misbehaving, because the wrong behaviour is merely late, not absent.
  await new Promise((resolve) => setTimeout(resolve, 1500));

  const visible = await currentVisibleApp(app);
  if (visible !== "intent_provider_manual")
    throw new Error(
      `a hand-off bounced the user to "${visible}" — the whole point is that ` +
      "they were sent somewhere to stay");
});

test("intents: a payload the provider declared unusable never reaches it", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;

  // intent_provider_a's metadata.json says test.solo takes `text` as a string.
  // This sends a number. Nothing about it is malformed as data — only the
  // provider's own declaration makes it wrong, which is the whole point of
  // declaring params at all.
  await app.inspector.send("evaluate", {
    objectId: anchor, expression: 'root.requestBadParams("test.solo")',
  });

  // The user is still asked. Validation happens after a provider is settled,
  // never at submit: at submit several providers may describe one intent
  // differently, and testing all their specs would answer "how many providers
  // are there".
  await waitForIntentChooser(app, "confirmation for one provider", "no confirmation shown");
  await chooseShownProvider(app, "intent_provider_a", "the sole provider is not offered in the dialog");

  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r !== "bad_request") throw new Error(`got "${r}"`);
  }, { timeout: 20000, interval: 500, description: "bad_request reached the caller" });

  // And the provider never saw it. A payload it declared unusable must not
  // reach its handler — otherwise the declaration is documentation, not a gate.
  const provider = await app.inspector.send("findByProperty", {
    property: "objectName", value: "providerRootA",
  });
  if (provider.matches && provider.matches.length) {
    const handled = await app.inspector.send("evaluate", {
      objectId: provider.matches[0].id, expression: "root.pendingParams",
    });
    const seen = JSON.stringify(handled && handled.result);
    if (seen && seen.includes("42"))
      throw new Error("the provider received a payload it declared unusable");
  }
});

test("intents: every permitted data shape survives the round trip", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;

  // The transport, not the mechanism. `params` crosses from the requester's QML
  // engine into C++, through the broker, into the PROVIDER's separate engine —
  // and the reply makes the same trip back through `respond`'s untyped
  // QVariant, which is where engine-bound values were previously lost silently
  // (res.data arrived null with no error anywhere).
  //
  // The fixture compares structurally and reports the first differing path, so
  // a failure names the field rather than just saying "not equal".
  await app.inspector.send("evaluate", {
    objectId: anchor, expression: "root.requestRoundTrip()",
  });

  // test.roundtrip has one provider, and one provider still confirms.
  await waitForIntentChooser(app, "chooser for test.roundtrip", "no confirmation shown");
  await chooseShownProvider(app, "intent_provider_a", "provider_a not offered");

  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r === "") throw new Error("still waiting");
    if (r !== "roundtrip:ok") throw new Error(r);   // carries the differing path
  }, { timeout: 30000, interval: 500, description: "payload returned intact" });
});

test("intents: the word ambiguous never reaches a requester", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;

  // test.echo has two providers, which is the resolution the broker calls
  // ambiguous. Cancelling that chooser must come back as cancelled: the
  // internal status is not an error the requester is allowed to see.
  await app.inspector.send("evaluate", {
    objectId: anchor, expression: 'root.request("test.echo")',
  });
  await waitForIntentChooser(app, "chooser for two providers", "chooser did not appear");
  const cancel = await findByObjectName(app.inspector, "intentChooserCancel");
  if (!cancel) throw new Error("the chooser has no Cancel");
  await invoke(app, cancel.id, "clicked", 'clicking "Cancel"');

  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r === "") throw new Error("still waiting");
    if (typeof r !== "string" || r.includes("ambiguous")) {
      throw new Error(`internal resolution state leaked into an envelope: ${JSON.stringify(r)}`);
    }
    if (r !== "cancelled") throw new Error(`expected cancelled, got "${r}"`);
  }, { timeout: 20000, interval: 250, description: "cancel of an ambiguous request" });
});

// "Always for this intent when requested by this app" (#612): the next request
// goes to the remembered provider with no chooser, and a toast says so.
test("intents: a remembered choice answers without the chooser, and says so", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;
  const overlay = await findByObjectName(app.inspector, "overlayDialogs");
  if (!overlay) throw new Error("shell overlay not found");
  const ask = () => app.inspector.send("evaluate", { objectId: anchor, expression: 'root.request("test.echo")' });

  await ask();
  await waitForIntentChooser(app, "intent chooser", "chooser did not appear");
  // Both apps are installed and known: each can be remembered.
  assertEq(await evalOn(app, overlay.id,
                        "intentChooserDialog.providers.map((p) => p.moduleName + ':' + p.canRemember).sort().join(' ')"),
           "intent_provider_a:true intent_provider_b:true", "which providers can be remembered");
  const always = await findByObjectName(app.inspector, "intentChooserRemember_app");
  if (!always) throw new Error("the chooser offers no Always option");
  await app.inspector.send("click", { objectId: always.id });
  await chooseProvider(app, "intent_provider_b");
  await app.waitFor(async () => {
    const r = await lastResult(app, anchor);
    if (r !== "ok:intent_provider_b") throw new Error(`got "${r}"`);
  }, { timeout: 45000, interval: 500, description: "provider_b answered the chosen request" });
  assertEq(await evalOn(app, overlay.id, "shellToasts.switched.visible"), false,
           "no toast for a choice made in the chooser");

  // Again: no chooser at any point, provider_b answers, and the toast says so.
  let sawChooser = false;
  let sawToast = false;
  await ask();
  await app.waitFor(async () => {
    if (await evalOn(app, overlay.id, "intentChooserDialog.visible")) sawChooser = true;
    if (await evalOn(app, overlay.id, "shellToasts.switched.visible")) sawToast = true;
    const r = await lastResult(app, anchor);
    if (r !== "ok:intent_provider_b") throw new Error(`got "${r}"`);
  }, { timeout: 45000, interval: 200, description: "the remembered provider answered" });
  if (sawChooser) throw new Error("a remembered choice raised the chooser");
  if (!sawToast && !(await evalOn(app, overlay.id, "shellToasts.switched.visible")))
    throw new Error("an automatic switch showed no toast");
  assertEq(await evalOn(app, overlay.id, "shellToasts.switched.title"), "Switching to Provider B", "toast title");
  assertEq(await evalOn(app, overlay.id, "shellToasts.switched.message"),
           "To answer test.echo for Intent Requester.", "the toast names the intent and the app");
  // Beside the sidebar, never over it.
  assertEq(await evalOn(app, overlay.id, "contentArea.x > 0 && shellToasts.toastRect.x >= contentArea.x"), true,
           "the toast stays in the content area");
  await evalOn(app, overlay.id, "shellToasts.switched.hide()");
});

// An update uninstalls the provider, then installs it again, and Basecamp
// rescans in between (#612). The remembered choice has to be there after.
// Done here by moving the provider's folder out for one scan and back for the
// next: gone, then back as the same build.
test("intents: a remembered choice survives its provider going and coming back", async (app) => {
  const anchor = await openIntentRequester(app);
  if (!anchor) return;
  const overlay = await findByObjectName(app.inspector, "overlayDialogs");
  if (!overlay) throw new Error("shell overlay not found");
  const ask = () => app.inspector.send("evaluate", { objectId: anchor, expression: 'root.request("test.echo")' });
  const userDir = await evalOn(app, overlay.id, "backend.settings.userDirectory");
  const installed = resolve(userDir, "plugins", "intent_provider_b");
  const away = resolve(userDir, "intent_provider_b.away");
  // Who provider_b is, as the last read of the installed packages says.
  const status = () => evalOn(app, overlay.id, 'backend.providerDetailsFor("intent_provider_b").trust.status');
  const rescan = async (want, description) => {
    await evalOn(app, overlay.id, "backend.settings.refreshApps()");
    await app.waitFor(async () => {
      const got = await status();
      if (got !== want) throw new Error(`provider_b reads "${got}"`);
    }, { timeout: 30000, interval: 300, description });
  };

  await rememberProviderB(app, anchor, "app");
  renameSync(installed, away);
  try {
    await rescan("unknown", "a scan without provider_b");
  } finally {
    renameSync(away, installed);
  }
  await rescan("unsigned", "a scan with provider_b back");

  let sawChooser = false;
  await ask();
  await app.waitFor(async () => {
    if (await evalOn(app, overlay.id, "intentChooserDialog.visible")) {
      sawChooser = true;
      return;
    }
    const r = await lastResult(app, anchor);
    if (r !== "ok:intent_provider_b") throw new Error(`got "${r}"`);
  }, { timeout: 45000, interval: 200, description: "the remembered provider answered after coming back" });
  if (sawChooser) {
    const cancel = await findByObjectName(app.inspector, "intentChooserCancel");
    if (cancel) await app.inspector.send("click", { objectId: cancel.id });
    throw new Error("the remembered choice was gone after provider_b came back: the chooser opened");
  }
  assertEq(await evalOn(app, overlay.id, "shellToasts.switched.title"), "Switching to Provider B", "toast title");
  await evalOn(app, overlay.id, "shellToasts.switched.hide()");
});

// Settings > Intents takes a remembered choice back (#612): after Revoke all,
// and after Revoke, the next request opens the chooser again. The first can't
// be saved: the page says how many choices a restart changes, and Revoke all
// is still there to save it again. It takes the real service, its file and the
// page together to show that.
test("intents: a revoked choice asks again", async (app) => {
  let anchor = await openIntentRequester(app);
  if (!anchor) return;
  const overlay = await findByObjectName(app.inspector, "overlayDialogs");
  if (!overlay) throw new Error("shell overlay not found");
  const ask = () => app.inspector.send("evaluate", { objectId: anchor, expression: 'root.request("test.echo")' });
  const remembered = async () => JSON.parse(await evalOn(app, overlay.id,
    "JSON.stringify(backend.settings.intentChoices.map((c) => c.intent + ' ' + c.requester))"));
  const clickNamed = async (name) => {
    const item = await findByObjectName(app.inspector, name);
    if (!item) throw new Error(`${name} not found`);
    await app.inspector.send("click", { objectId: item.id });
  };
  // The chooser opens for the next request, and nothing answers it unasked.
  const asksAgain = async (why) => {
    await ask();
    await waitForIntentChooser(app, why, `${why}: the request was answered without the chooser`);
    await clickNamed("intentChooserCancel");
    await app.waitFor(async () => {
      if (await evalOn(app, overlay.id, "intentChooserDialog.visible")) throw new Error("chooser still open");
    }, { timeout: 8000, interval: 250, description: "the chooser closed" });
  };
  const openIntents = async () => {
    await openSettingsEntry(app, "Intents", ["Remembered choices"]);
  };
  // The dialog's buttons and the empty state are there while hidden, so only
  // `visible` says whether they show.
  const waitUntilShown = (name, description, shown = true) => app.waitFor(async () => {
    if (await visibilityOf(app, name) !== shown) throw new Error(`${name} is ${shown ? "not " : ""}shown`);
  }, { timeout: 10000, interval: 250, description });
  const confirmRevokeAll = async () => {
    await clickNamed("intents.revokeAllConfirm.confirm");
    await waitUntilShown("intents.revokeAllConfirm.confirm", "the confirmation closed", false);
  };

  await rememberProviderB(app, anchor, "app");
  // Only this one: Revoke all is next, and never with a person's own choices.
  assertEq(JSON.stringify(await remembered()), JSON.stringify(["test.echo intent_requester_demo"]),
           "remembered for this app");
  await openIntents();
  await app.waitFor(async () => {
    if (!(await findByObjectName(app.inspector, "intents.choice.test.echo.intent_requester_demo")))
      throw new Error("no row for the remembered choice");
  }, { timeout: 10000, interval: 300, description: "the remembered choice listed" });

  // Revoke all, behind its confirmation, while a folder is where the choices'
  // file goes: no save can replace that. The file waits beside it.
  const line = await requireObject(app, "intents.saveFailed");
  const file = resolve(await evalOn(app, overlay.id, "backend.settings.userDirectory"), "intent-choices.json");
  const aside = `${file}.aside`;
  renameSync(file, aside);
  mkdirSync(file);
  try {
    await clickNamed("intents.revokeAll");
    await waitUntilShown("intents.revokeAllConfirm.confirm", "Revoke all asks first");
    assertEq((await remembered()).length, 1, "nothing goes before Confirm");
    assertEq(await visibilityOf(app, "intents.empty"), false, "the empty state while one is listed");
    await confirmRevokeAll();
    await waitUntilShown("intents.empty", "nothing remembered after Revoke all");
    assertEq(JSON.stringify(await remembered()), "[]", "nothing remembered after Revoke all");
    assertEq(await evalOn(app, line.id, "shown ? message : ''"),
             "Couldn't save. 1 change to remembered choices is lost after a restart.", "what the page says of it");
  } finally {
    rmdirSync(file);
    renameSync(aside, file);
  }

  // The file can be written again, and still holds the choice: Revoke all, on
  // the empty list, takes it out.
  assertEq(JSON.parse(readFileSync(file, "utf8")).rules.length, 1, "what the file still holds");
  await waitUntilShown("intents.revokeAll", "Revoke all still offered");
  await clickNamed("intents.revokeAll");
  await waitUntilShown("intents.revokeAllConfirm.confirm", "Revoke all asks again");
  await confirmRevokeAll();
  await app.waitFor(async () => {
    if (await evalOn(app, line.id, "shown")) throw new Error("the line is still there");
  }, { timeout: 10000, interval: 250, description: "saved this time" });
  assertEq(JSON.parse(readFileSync(file, "utf8")).rules.length, 0, "what the file holds once saved");
  assertEq(await visibilityOf(app, "intents.revokeAll"), false, "Revoke all with nothing to revoke");

  anchor = await openIntentRequester(app);
  await asksAgain("the chooser after Revoke all");

  // "Any app" this time.
  await rememberProviderB(app, anchor, "any");
  assertEq(JSON.stringify(await remembered()), JSON.stringify(["test.echo *"]), "remembered for any app");

  await openIntents();
  const row = "intents.choice.test.echo.*";
  await app.waitFor(async () => {
    if (!(await findByObjectName(app.inspector, row))) throw new Error("the new choice is not listed");
  }, { timeout: 10000, interval: 300, description: "the any-app choice listed" });
  await clickNamed("intents.revoke.test.echo.*");
  await app.waitFor(async () => {
    if (await findByObjectName(app.inspector, row)) throw new Error("the row is still listed");
  }, { timeout: 10000, interval: 300, description: "the revoked choice gone from the list" });
  assertEq(JSON.stringify(await remembered()), "[]", "nothing remembered after Revoke");
  assertEq(await evalOn(app, line.id, "shown"), false, "the line after a revoke that was saved");

  anchor = await openIntentRequester(app);
  await asksAgain("the chooser after Revoke");
});
}

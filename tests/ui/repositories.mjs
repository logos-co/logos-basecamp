import {
  assertEq,
  assertType,
  collectTextNodes,
  evalOn,
  expectAbsent,
  findByObjectName,
  invoke,
  note,
  requireObject,
  skip,
} from "./support.mjs";
import { POLL_INTERVAL_MS, UI_TIMEOUT_MS } from "./constants.mjs";

// ---------------------------------------------------------------------------
// Repositories view — disable vs remove semantics
// ---------------------------------------------------------------------------
//
// Regression guards for two related bugs:
//   (a) toggling the default off silently REMOVED it from the list,
//       indistinguishable from a real deletion — disable and remove
//       collapsed into a single state at the library layer.
//   (b) no coverage for the correct semantics: disable keeps the row with
//       enabled=false, remove drops it entirely, re-add restores it.
//
// The library now has independent defaultDisabled / defaultRemoved flags;
// these tests pin the observable behavior end-to-end through the coordinator.
export async function openRepositoriesView(app) {
  await app.click("Settings");
  await app.waitFor(
    async () => { await app.expectTexts(["Sections", "Package Repositories"]); },
    { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description: "Settings sections" }
  );
  await app.click("Package Repositories", { exact: true });
  await app.waitFor(
    async () => { await app.expectTexts(["Add a repository", "Default"]); },
    { timeout: UI_TIMEOUT_MS, interval: POLL_INTERVAL_MS, description: "Repositories view content" }
  );
  const anchor = await app.findByProperty("text", "Package Repositories");
  if (!anchor.matches || anchor.matches.length === 0) {
    throw new Error("Package Repositories heading not found");
  }
  return anchor.matches[0].id;
}

// The default repository's entry in backend.repositories as { url, enabled },
// or null when none is listed — the one lookup every default-repository
// check goes through.
export async function defaultRepository(app, anchorId) {
  return JSON.parse(await evalOn(app, anchorId, `(function() {
    var rs = backend.repositories;
    for (var i = 0; i < rs.length; ++i) {
      if (rs[i].isDefault) {
        return JSON.stringify({ url: rs[i].url, enabled: rs[i].enabled !== false });
      }
    }
    return "null";
  })()`));
}

export async function isDefaultInList(app, anchorId) {
  return (await defaultRepository(app, anchorId)) !== null;
}

// true / false, or null when the default is not listed.
export async function isDefaultEnabled(app, anchorId) {
  return (await defaultRepository(app, anchorId))?.enabled ?? null;
}

export async function defaultRepositoryUrl(app, anchorId) {
  const entry = await defaultRepository(app, anchorId);
  if (!entry || typeof entry.url !== "string" || entry.url.length === 0) {
    throw new Error(
      `no default repository in backend.repositories (got ${JSON.stringify(entry)})`);
  }
  return entry.url;
}

export async function repositoryCount(app, anchorId) {
  return assertType(await evalOn(app, anchorId, "backend.repositories.length"),
                    "number", "backend.repositories.length");
}

// The controls every add goes through.
export async function repositoryAddControls(app) {
  return {
    field: await requireObject(app, "repositories.urlField"),
    addButton: await requireObject(app, "repositories.addButton"),
    banner: await requireObject(app, "repositories.errorBanner"),
  };
}

// Types `url` and clicks Add once the button enables. Assigning `text`
// replaces the field's binding, as every text-field poke in this file does —
// harmless, and the restore clears it again. Signal-level click, so the
// enabled check is the gate the button itself applies.
export async function addRepositoryUrl(app, { field, addButton }, url, what) {
  await evalOn(app, field.id, `text = ${JSON.stringify(url)}`);
  await app.waitFor(async () => {
    assertEq(await evalOn(app, addButton.id, "enabled"), true,
             `repositories.addButton enabled ${what}`);
  }, { timeout: UI_TIMEOUT_MS, interval: 250, description: "Add button to enable" });
  await invoke(app, addButton.id, "clicked", "repositories.addButton click");
}

// The banner's message is its first LogosText descendant.
export async function errorBannerText(app, bannerId) {
  return (await collectTextNodes(app, bannerId))
    .map((n) => n.text).find((t) => typeof t === "string" && t.length > 0) ?? "";
}

export function waitForErrorBanner(app, bannerId, visible, description, timeout = UI_TIMEOUT_MS) {
  return app.waitFor(async () => {
    assertEq(await evalOn(app, bannerId, "visible"), visible,
             `repositories.errorBanner visible ${description}`);
  }, { timeout, interval: 250, description: `error banner ${description}` });
}

// The downloader's verdict on an add: the refusal banner (returns its text),
// or an accepted row. An accepted row is removed again so the later
// repository tests see the list they expect, and `onAccepted` fails the test.
export async function expectAddRefused(app, anchorId, { field, banner }, url,
                                { timeout, description, onAccepted }) {
  let accepted = false;
  await app.waitFor(async () => {
    if (await findByObjectName(app.inspector, `repositories.row.${url}`)) {
      accepted = true;
      return;
    }
    if (await evalOn(app, banner.id, "visible") !== true) {
      throw new Error("repositories.errorBanner not visible and URL not accepted");
    }
  }, { timeout, interval: 250, description });
  if (accepted) {
    await evalOn(app, anchorId, `backend.removeRepository(${JSON.stringify(url)})`);
    await evalOn(app, field.id, 'text = ""');
    throw new Error(onAccepted);
  }
  return errorBannerText(app, banner.id);
}

// Dismisses the banner and clears the field (a failed add keeps its text),
// so the view is back at rest.
export async function dismissBannerAndClearField(app, { field, addButton, banner }) {
  const dismiss = await requireObject(app, "repositories.errorDismiss");
  await invoke(app, dismiss.id, "clicked", "repositories.errorDismiss click");
  await waitForErrorBanner(app, banner.id, false, "after dismiss");
  await evalOn(app, field.id, 'text = ""');
  await app.waitFor(async () => {
    assertEq(await evalOn(app, addButton.id, "enabled"), false,
             "repositories.addButton enabled after clearing the field");
  }, { timeout: 5000, interval: 250, description: "Add button to disable again" });
}

// Drives backend.removeRepository on the default and waits for its row to go.
export async function removeDefaultRepository(app, anchorId) {
  const defaultUrl = await defaultRepositoryUrl(app, anchorId);
  await evalOn(app, anchorId, `backend.removeRepository(${JSON.stringify(defaultUrl)})`);
  await app.waitFor(async () => {
    if (await isDefaultInList(app, anchorId)) {
      throw new Error("default still in list after remove — remove must drop the row");
    }
  }, { timeout: 5000, interval: 250, description: "default row to disappear" });
  return defaultUrl;
}

export const names = [
  'repositories: the download source round-trips through the downloader',
  'repositories: invalid URL shows a dismissible error banner',
  'repositories: unreachable URL is refused with a fetch error',
  'repositories: whitespace is rejected, duplicate URL is a no-op',
  'repositories: refresh flips the button label',
  "repositories: cancel on 'Remove default repository?' keeps it",
  'repositories: disabling default keeps it in the list',
  'repositories: removing default drops it from list; re-adding restores it',
];

export function register(test) {
// Picks go through the selector's own onActivated, so the view -> backend ->
// downloader path and the read-back into the selector are both covered. The
// test puts the download source back before it returns.
test("repositories: the download source round-trips through the downloader", async (app) => {
  const anchorId = await openRepositoriesView(app);
  const selector = await requireObject(app, "repositories.downloadSource");

  const expectSource = (expected, index, description) => app.waitFor(async () => {
    const actual = await evalOn(app, anchorId, "backend.downloadSource");
    const shown = await evalOn(app, selector.id, "currentIndex");
    if (actual !== expected || shown !== index)
      throw new Error(`backend.downloadSource=${actual}, selector index ${shown} `
        + `(expected ${expected}, ${index})`);
  }, { timeout: 5000, interval: 250, description });

  await expectSource("any", 0, "the default download source");
  assertEq(await evalOn(app, selector.id, "visible"), true, "download source selector visible");

  await evalOn(app, selector.id, "activated(1)");
  await expectSource("logos", 1, "the download source to become logos");

  await evalOn(app, selector.id, "activated(0)");
  await expectSource("any", 0, "the download source to return to any");
});

// --- Repositories (A24) — invalid URL shows a dismissible error banner ---
//
// The downloader's RepositoryRegistry::addRepository rejects "not a url" at
// its scheme check — "unsupported URL scheme (https required in v1)" — before
// any duplicate check or network fetch, so this runs everywhere including
// offscreen CI. The banner text is the downloader's own error string ("no
// config file (pass --config <path>)" if the test instance's registry is not
// persistent; "Operation failed" only when the downloader sends none —
// RepositoriesView.reportOperationResult), so the gate asserts non-empty and
// the observed text is logged rather than pinned. If the downloader ever
// accepts the string instead (outcome (b)), the URL is removed again so the
// this test does not leave an accepted row behind, and the test fails.
test("repositories: invalid URL shows a dismissible error banner", async (app) => {
  const anchorId = await openRepositoriesView(app);
  const badUrl = "not a url";

  const initialCount = await repositoryCount(app, anchorId);
  const controls = await repositoryAddControls(app);

  await addRepositoryUrl(app, controls, badUrl, "with a non-blank URL");

  // The verdict is the downloader's: wait for either the banner (pinned
  // outcome (a)) or an accepted row (outcome (b), undone by the helper).
  // Expected text is "unsupported URL scheme (https required in v1)" (see
  // the header comment).
  const bannerText = await expectAddRefused(app, anchorId, controls, badUrl, {
    timeout: UI_TIMEOUT_MS,
    description: "error banner (or an accepted row) after the add",
    onAccepted: `A24 outcome (b): the downloader accepted ${JSON.stringify(badUrl)} `
      + "— removed it again; fold this case into A25",
  });
  if (bannerText.length === 0) {
    throw new Error(`error banner visible with empty text (expected the `
      + `downloader's error string, e.g. "unsupported URL scheme (https `
      + `required in v1)"); got ${JSON.stringify(bannerText)}`);
  }
  note("A24", `banner text ${JSON.stringify(bannerText)}`);

  assertEq(await repositoryCount(app, anchorId),
           initialCount, "backend.repositories.length after the rejected add");

  await dismissBannerAndClearField(app, controls);
});

// --- Repositories (A25) — unreachable URL is refused with a fetch error ---
//
// Deviation from the plan's A25: the downloader refuses an unreachable URL at
// add time (RepositoryRegistry::addRepository resolves metadata before
// accepting), so the "Unreachable" badge is a refresh-time state and cannot be
// reached by adding — the gate here is the refusal banner instead. The URL's
// port 9 is refused immediately on loopback, so this runs everywhere including
// offscreen CI with no external network. The expected banner shape is
// "fetch failed: https://127.0.0.1:9/logos-repo.json — <curl text>
// (curl error 7)"; only the prefix up to the URL is asserted, since the curl
// text differs by platform. A banner that is not a fetch failure (e.g. "no
// config file (pass --config <path>)" or "package_downloader not connected")
// means the add never reached the fetch and fails the test.
test("repositories: unreachable URL is refused with a fetch error", async (app) => {
  const anchorId = await openRepositoriesView(app);
  const badUrl = "https://127.0.0.1:9/logos-repo.json";
  const expectedPrefix = `fetch failed: ${badUrl}`;

  const initialCount = await repositoryCount(app, anchorId);
  const defaultUrl = await defaultRepositoryUrl(app, anchorId);
  const controls = await repositoryAddControls(app);
  const { field, addButton } = controls;

  await addRepositoryUrl(app, controls, badUrl, "with the unreachable URL set");

  // The connect to 127.0.0.1:9 is refused immediately, but the fetch runs
  // asynchronously inside the downloader module, so allow 30 s anyway.
  const bannerText = await expectAddRefused(app, anchorId, controls, badUrl, {
    timeout: 30000,
    description: "fetch-failed banner (or an accepted row) after the add",
    onAccepted: `A25 outcome changed: the downloader accepted unreachable `
      + `${JSON.stringify(badUrl)} — removed it again; revisit the plan`,
  });
  if (!bannerText.startsWith(expectedPrefix)) {
    throw new Error(`banner is not the fetch failure — the add never reached `
      + `the downloader's fetch (expected text starting `
      + `${JSON.stringify(expectedPrefix)}); got ${JSON.stringify(bannerText)}`);
  }
  note("A25", `banner text ${JSON.stringify(bannerText)}`);

  await expectAbsent(app, `repositories.row.${badUrl}`, 3000);
  assertEq(await repositoryCount(app, anchorId),
           initialCount, "backend.repositories.length after the refused add");

  const defaultSwitch = await requireObject(app, `repositories.enableSwitch.${defaultUrl}`);
  assertEq(await evalOn(app, defaultSwitch.id, "checked"), true,
           "default repository's enable switch checked after the refused add");

  // A failed add keeps the field's text (reportOperationResult clears it only
  // on success).
  assertEq(await evalOn(app, field.id, "text"), badUrl,
           "repositories.urlField text after the refused add");
  assertEq(await evalOn(app, addButton.id, "enabled"), true,
           "repositories.addButton enabled after the refused add");

  await dismissBannerAndClearField(app, controls);
});

// --- Repositories (A26) — whitespace is rejected, duplicate URL is a no-op ---
//
// Whitespace: the Add button is `enabled: d.newRepoUrl.trim().length > 0`
// (RepositoriesView.qml), so "   " never reaches the backend. The suite
// clicks at signal level and invoking `clicked` ignores `enabled`, so the
// whitespace half asserts the button is disabled and sends no click — the
// button refusing IS the plan's "→ Add" step.
//
// Duplicate: the downloader's RepositoryRegistry::addRepository handles the
// default repository's URL in its own branch before the https check — while
// the default is present and enabled it returns "already registered: <url>"
// with no network use and no change to the list, so this runs everywhere
// including offscreen CI. The test requires that start state itself: the
// remove-only case runs in its own process, and the disable case restores.
// The banner text is pinned exactly; any other text fails with the observed
// text in the message.
test("repositories: whitespace is rejected, duplicate URL is a no-op", async (app) => {
  const anchorId = await openRepositoriesView(app);

  if (!(await isDefaultInList(app, anchorId))) {
    throw new Error("default repository is not in the list at the start of this test");
  }
  if ((await isDefaultEnabled(app, anchorId)) !== true) {
    throw new Error("default repository is not enabled at the start of this test");
  }
  const defaultUrl = await defaultRepositoryUrl(app, anchorId);
  const expectedText = `already registered: ${defaultUrl}`;

  const initialCount = await repositoryCount(app, anchorId);
  const controls = await repositoryAddControls(app);
  const { field, addButton, banner } = controls;
  const duplicateWarning = await requireObject(app, "repositories.duplicateNameWarning");

  assertEq(await evalOn(app, banner.id, "visible"), false,
           "repositories.errorBanner visible at test start");

  // --- Whitespace: the button refuses; nothing is sent. ---
  await evalOn(app, field.id, 'text = "   "');
  await app.waitFor(async () => {
    assertEq(await evalOn(app, field.id, "text"), "   ",
             "repositories.urlField text after setting whitespace");
    assertEq(await evalOn(app, addButton.id, "enabled"), false,
             "repositories.addButton enabled with a whitespace-only URL");
  }, { timeout: UI_TIMEOUT_MS, interval: 250, description: "Add button to stay disabled on whitespace" });
  assertEq(await repositoryCount(app, anchorId),
           initialCount, "backend.repositories.length after the whitespace entry");
  assertEq(await evalOn(app, banner.id, "visible"), false,
           "repositories.errorBanner visible after the whitespace entry");

  // --- Duplicate: the default's own URL is refused as already registered. ---
  await addRepositoryUrl(app, controls, defaultUrl, "with the default URL set");
  await waitForErrorBanner(app, banner.id, true, "after the duplicate add");

  const bannerText = await errorBannerText(app, banner.id);
  if (bannerText !== expectedText) {
    throw new Error(`duplicate add did not take the downloader's already-registered `
      + `branch (expected banner text ${JSON.stringify(expectedText)}); `
      + `got ${JSON.stringify(bannerText)}`);
  }
  note("A26", `banner text ${JSON.stringify(bannerText)}`);

  assertEq(await repositoryCount(app, anchorId),
           initialCount, "backend.repositories.length after the duplicate add");

  const rows = await app.inspector.send("findByProperty", {
    property: "objectName", value: `repositories.row.${defaultUrl}`,
  });
  assertEq((rows.matches ?? []).length, 1,
           `rows named repositories.row.${defaultUrl} after the duplicate add`);

  const defaultSwitch = await requireObject(app, `repositories.enableSwitch.${defaultUrl}`);
  assertEq(await evalOn(app, defaultSwitch.id, "checked"), true,
           "default repository's enable switch checked after the duplicate add");
  assertEq(await isDefaultEnabled(app, anchorId), true,
           "backend default repository enabled after the duplicate add");

  // Nothing was added, so no display name can be claimed twice.
  assertEq(await evalOn(app, duplicateWarning.id, "shown"), false,
           "repositories.duplicateNameWarning shown after the duplicate add");

  // A failed add keeps the field's text (reportOperationResult clears it only
  // on success).
  assertEq(await evalOn(app, field.id, "text"), defaultUrl,
           "repositories.urlField text after the duplicate add");

  // --- Restore: dismiss the banner, clear the field. ---
  await dismissBannerAndClearField(app, controls);
});

// --- Repositories (A27) — refresh flips the button label -------------------
//
// Text and enabled follow backend.repositoriesLoading (RepositoriesView.qml).
// The loading window is one in-process IPC round trip, too short to poll for
// after the click returns, so the click and the sample share one evaluate:
// the counter rises synchronously and only the event loop can lower it.
test("repositories: refresh flips the button label", async (app) => {
  const anchorId = await openRepositoriesView(app);
  const refreshButton = await requireObject(app, "repositories.refreshButton");
  const reposLoading = () => evalOn(app, anchorId, "backend.repositoriesLoading");
  const buttonText = () => evalOn(app, refreshButton.id, "text");
  const buttonEnabled = () => evalOn(app, refreshButton.id, "enabled");

  // Opening the view schedules a refresh; let it settle first.
  await app.waitFor(async () => {
    assertEq(await reposLoading(), false, "backend.repositoriesLoading");
    assertEq(await buttonEnabled(), true, "refresh button enabled");
    assertEq(await buttonText(), "Refresh", "refresh button text");
  }, { timeout: 30000, interval: 500, description: "no refresh to be in flight before the click" });
  const preCount = await repositoryCount(app, anchorId);

  const inFlight = JSON.parse(await evalOn(app, refreshButton.id, `(function () {
    clicked();
    return JSON.stringify({ text: text, enabled: enabled, loading: backend.repositoriesLoading });
  })()`));
  // "Refreshing…" is a single U+2026, as in the QML.
  assertEq(inFlight.text, "Refreshing…", "refresh button text in the same evaluation as the click");
  assertEq(inFlight.enabled, false, "refresh button enabled in the same evaluation as the click");
  assertEq(inFlight.loading, true, "backend.repositoriesLoading in the same evaluation as the click");

  await app.waitFor(async () => {
    assertEq(await buttonText(), "Refresh", "refresh button text after refresh");
    assertEq(await buttonEnabled(), true, "refresh button enabled after refresh");
    assertEq(await reposLoading(), false, "backend.repositoriesLoading after refresh");
  }, { timeout: 30000, interval: 250, description: "refresh to settle" });

  // Single read: a retried wait would mask a transient drop.
  assertEq(await evalOn(app, anchorId, "backend.repositories.length"), preCount,
           "backend.repositories.length after the refresh settled");
});

// --- Repositories (A28) — Cancel on "Remove default repository?" keeps it ---
//
// The removal cases drive backend.removeRepository directly, so the dialog
// wiring is theirs to skip and this one's to guard. On the default row the
// Remove button (RepositoriesView.qml) opens the LogosWarningDialog
// `removeDefaultDialog` instead of emitting removeRequested; its Cancel
// (repositories.removeConfirm.cancel) clears the pending URL and closes the
// dialog with no backend call. Confirm is never clicked. A closed Popup's
// content may stay in the object tree, so "dialog gone" accepts the title and
// the Cancel button being absent or visible === false. No network and no
// state change, so it runs everywhere including offscreen CI. The remove-only
// case is its own process and does not have to follow this one.
test("repositories: cancel on 'Remove default repository?' keeps it", async (app) => {
  const anchorId = await openRepositoriesView(app);
  const title = "Remove default repository?";

  if (!(await isDefaultInList(app, anchorId))) {
    throw new Error("default repository is not listed at the start of this test");
  }
  const defaultUrl = await defaultRepositoryUrl(app, anchorId);
  const initialCount = await repositoryCount(app, anchorId);

  const rowName = `repositories.row.${defaultUrl}`;
  await requireObject(app, rowName);

  // The default row's own remove (trash) button.
  const removeButton = await requireObject(app, `repositories.remove.${defaultUrl}`);
  assertEq(await evalOn(app, removeButton.id, "visible"), true, `remove button of ${rowName} visible`);

  // Visible-or-not of the dialog's title text and Cancel button: null when
  // the item is not in the tree at all.
  const titleVisible = async () => {
    const hits = (await app.findByProperty("text", title)).matches ?? [];
    if (hits.length === 0) return null;
    for (const m of hits) {
      if ((await evalOn(app, m.id, "visible")) === true) return true;
    }
    return false;
  };
  const cancelButton = async () => findByObjectName(app.inspector, "repositories.removeConfirm.cancel");
  const cancelVisible = async () => {
    const button = await cancelButton();
    return button ? (await evalOn(app, button.id, "visible")) === true : null;
  };

  await invoke(app, removeButton.id, "clicked", `clicking Remove on ${rowName}`);

  await app.waitFor(async () => {
    assertEq(await titleVisible(), true, `"${title}" title visible`);
    assertEq(await cancelVisible(), true, "repositories.removeConfirm.cancel visible");
  }, { timeout: UI_TIMEOUT_MS, interval: 250, description: "the remove-default dialog to open" });

  // Cancel only: Confirm is never touched, and no key is pressed.
  await invoke(app, (await cancelButton()).id, "clicked",
               "clicking repositories.removeConfirm.cancel");

  await app.waitFor(async () => {
    const shown = await titleVisible();
    if (shown === true) throw new Error(`"${title}" title still visible after Cancel`);
    if ((await cancelVisible()) === true) {
      throw new Error("repositories.removeConfirm.cancel still visible after Cancel");
    }
  }, { timeout: UI_TIMEOUT_MS, interval: 250, description: "the remove-default dialog to close" });

  // Single-shot reads: the row, its badge and the list must already be intact
  // the moment the dialog is gone; a retried wait would mask a transient drop.
  const row = await findByObjectName(app.inspector, rowName);
  if (!row) throw new Error(`${rowName} not in the QML tree after Cancel`);
  const badge = (await collectTextNodes(app, row.id))
    .find((n) => n.text === "Default" && typeof n.visible === "boolean");
  assertEq(badge ? badge.visible : null, true,
           `"Default" badge visible on ${rowName} after Cancel`);
  assertEq(await repositoryCount(app, anchorId), initialCount,
           "backend.repositories.length after Cancel");
  assertEq(await isDefaultInList(app, anchorId), true, "default repository listed after Cancel");
});

test("repositories: disabling default keeps it in the list", async (app) => {
  const anchorId = await openRepositoriesView(app);

  const initialCount = await repositoryCount(app, anchorId);
  if (initialCount < 1) {
    throw new Error(`backend.repositories.length=${initialCount} (expected ≥ 1)`);
  }

  // Bypass the LogosSwitch click path (coordinate hit-testing on offscreen
  // is fragile). The bug lived in the library round-trip
  // (setRepositoryEnabled → getRepositories), which is exactly what this
  // flow exercises via `backend`.
  const defaultUrl = await defaultRepositoryUrl(app, anchorId);
  const setDefaultEnabled = (enabled) => evalOn(app, anchorId,
    `backend.setRepositoryEnabled(${JSON.stringify(defaultUrl)}, ${enabled})`);

  // Re-enable even when the check fails. Otherwise the shared session keeps
  // the default disabled and the next repository case starts from this one.
  try {
    await setDefaultEnabled(false);
    await app.waitFor(async () => {
      const count = await repositoryCount(app, anchorId);
      if (count !== initialCount) {
        throw new Error(
          `default repo dropped from list after disable: length=${count}, ` +
          `initial=${initialCount}. This is the bug: disable must keep the row.`);
      }
      if ((await isDefaultEnabled(app, anchorId)) !== false) {
        throw new Error("default still shows enabled=true after disable");
      }
    }, { timeout: 5000, interval: 250, description: "disabled default to stay in list" });
  } finally {
    await setDefaultEnabled(true);
    await app.waitFor(async () => {
      if ((await isDefaultEnabled(app, anchorId)) !== true) {
        throw new Error("default did not re-enable");
      }
    }, { timeout: 5000, interval: 250, description: "re-enable to settle" });
  }
});

// Full round trip: remove → re-add → assert restored.
//
// Re-add of a defaultRemoved URL goes through RepositoryRegistry::addRepository,
// which HTTPs-fetches the default's logos-repo.json before flipping the flag
// (downloader package_downloader_lib.cpp:485-514). Sandboxed nix builds /
// offscreen CI have no network, so this test is skipped there.
// tests/ui/repositories-remove.mjs covers the remove half.
//
// Re-adds the default before returning. Skipped offscreen: the re-add fetches
// over HTTPS. The remove-only case is a separate process and does not read
// this test's outcome.
test("repositories: removing default drops it from list; re-adding restores it", async (app) => {
  const anchorId = await openRepositoriesView(app);

  if (!(await isDefaultInList(app, anchorId))) {
    throw new Error("default not present at test start");
  }
  const defaultUrl = await removeDefaultRepository(app, anchorId);

  // Re-add by URL — flips both defaultRemoved and defaultDisabled off.
  await evalOn(app, anchorId, `backend.addRepository(${JSON.stringify(defaultUrl)})`);
  await app.waitFor(async () => {
    if (!(await isDefaultInList(app, anchorId))) {
      throw new Error("default did not come back after addRepository");
    }
    if ((await isDefaultEnabled(app, anchorId)) !== true) {
      throw new Error("re-added default is not enabled");
    }
  }, { timeout: 5000, interval: 250, description: "default row to return enabled" });
}, { skip: ["offscreen"] });
}

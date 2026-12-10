import { evalOn } from "./support.mjs";
import {
  isDefaultEnabled,
  isDefaultInList,
  openRepositoriesView,
  removeDefaultRepository,
} from "./repositories.mjs";

export const names = [
  'repositories: removing default drops it from list; re-adding restores it',
];

export function register(test) {
// Full round trip: remove → re-add → assert restored.
//
// Re-add of a defaultRemoved URL goes through RepositoryRegistry::addRepository,
// which HTTPs-fetches the default's logos-repo.json before flipping the flag
// (downloader package_downloader_lib.cpp:485-514). Sandboxed nix builds /
// offscreen CI have no network, so this test is skipped there.
// tests/ui/repositories-remove.mjs covers the remove half, in its own process.
//
// This round trip has its own process too. A failed fetch cannot put the
// default back, so a shared session would keep running without it.
test("repositories: removing default drops it from list; re-adding restores it", async (app) => {
  const anchorId = await openRepositoriesView(app);

  if (!(await isDefaultInList(app, anchorId))) {
    throw new Error("default not present at test start");
  }
  const defaultUrl = await removeDefaultRepository(app, anchorId);

  // Re-add by URL — flips both defaultRemoved and defaultDisabled off.
  await evalOn(app, anchorId, `backend.settings.addRepository(${JSON.stringify(defaultUrl)})`);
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

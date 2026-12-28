import {
  isDefaultInList,
  openRepositoriesView,
  removeDefaultRepository,
} from "./repositories.mjs";

export const names = [
  'repositories: removing default drops it from list',
];

export function register(test) {
// Remove is a pure flag flip on the downloader side (defaultRemoved=true),
// no network — safe to assert everywhere including offscreen CI. Its own
// process, because CI cannot put the default back without a network fetch,
// and a shared session must not be left without it.
test("repositories: removing default drops it from list", async (app) => {
  const anchorId = await openRepositoriesView(app);

  if (!(await isDefaultInList(app, anchorId))) {
    throw new Error("default not present at test start");
  }
  await removeDefaultRepository(app, anchorId);
});
}

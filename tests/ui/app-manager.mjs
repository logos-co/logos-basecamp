import {
  openPlugin,
} from "./support.mjs";
import { SECTION, SLOW_UI_TIMEOUT_MS } from "./constants.mjs";

export const names = [
  'app manager: panel + categories sidebar render on first open',
];

export function register(test) {
// --- Applications: App Manager, an app shown as the section ---
test("app manager: panel + categories sidebar render on first open", async (app) => {
  await openPlugin(app, SECTION.applications, ["Not Installed", "Categories", "All"],
                   { timeout: SLOW_UI_TIMEOUT_MS });
});
}

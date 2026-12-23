// Values shared by the runner and more than one screen. A string that only
// one assertion uses stays next to that assertion.

export const INSPECTOR_PORT = 3768;
// Isolated groups listen above the shared port so a process that is still
// leaving its socket does not collide with the next one.
export const ISOLATED_PORT_OFFSET = {
  boot: 10,
  "repositories-remove": 11,
  "repositories-restore": 12,
};

export const STARTUP_TIMEOUT_MS = 30000;
export const APP_KILL_GRACE_MS = 5000;
export const APP_KILL_DEADLINE_MS = 8000;
export const UI_TIMEOUT_MS = 10000;
export const SLOW_LOAD_TIMEOUT_MS = 45000;
export const SEARCH_TIMEOUT_MS = 5000;
export const SLOW_UI_TIMEOUT_MS = 15000;
export const POLL_INTERVAL_MS = 500;
export const FAST_POLL_MS = 250;
export const SEARCH_POLL_MS = FAST_POLL_MS;

export const PLATFORMS = ["offscreen", "xcb", "native"];

// Inner executable of a macOS LogosBasecamp.app bundle.
export const APP_BUNDLE_BINARY = "LogosBasecamp";

export const SECTION = {
  applications: "Applications",
  packageManager: "Package Manager",
  settings: "Settings",
};

// AppManagerPanelHeader's subtitle: the Applications section alone.
export const APPLICATIONS_TEXTS = ["Install and manage applications."];

// MainContainer's stack slot for the Package Manager page.
export const PACKAGE_MANAGER_PAGE = 2;

export const PMUI_NAME = "package_manager_ui";
export const PMUI_TEXTS = ["Manage your plugins and packages.", "Types"];
export const PMUI_PLACEHOLDER = "Loading Package Manager…";

export const SETTINGS_ENTRIES = ["Dashboard", "Apps Inspector", "Module Inspector"];
export const SETTINGS_HOME_TEXTS = ["Manage modules, apps and dashboards.", "Sections"];
export const SETTINGS_SEARCH = "settings.searchField";
export const WELCOME_SEARCH = "welcomePage.search";
export const APP_MANAGER_SEARCH = "appManager.searchField";

export const DEPSVC_NAME = "depsvc";

export const SEARCH_QUERY = "package";

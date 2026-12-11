// Copy to tests/ui/local.mjs (gitignored) and set `app`.
// CLI flags override this file. `node tests/ui-tests.mjs --ci <binary>` does
// not read it, so a CI run is not affected by a local copy.

export default {
  // A LogosBasecamp binary, a Linux .AppImage, or a macOS .app bundle.
  // app: "/path/to/logos-basecamp.AppImage",
  // app: "/path/to/LogosBasecamp.app",
  // app: "./result/bin/LogosBasecamp",
  app: null,

  // "offscreen" draws nowhere. "xcb" needs a display, or xvfb below.
  // "native" uses the machine's real window.
  platform: "offscreen",

  xvfb: false,

  // Inspector port for the shared session. Isolated groups add a fixed offset.
  port: 3768,

  verbose: false,

  // Extra arguments, after -platform / --user-dir / --new-instance.
  // The CLI passes the same kind of argument after `--`.
  appArgs: [],

  // Extra environment for the app process. Port and platform are applied after
  // this, so they win.
  env: {},

  // null starts a fresh directory, so a local launch does not write the
  // app's own profile. A path is passed as --user-dir. --ci does not read
  // this file; it keeps LOGOS_USER_DIR. Isolated groups always get a copy.
  userDir: null,
};

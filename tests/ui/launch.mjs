// How a UI-test run finds and starts Basecamp.
//
// `--ci <binary>` is what Nix calls: offscreen, this file's local.mjs ignored.
// Without `--ci`, tests/ui/local.mjs (copy local.default.mjs) supplies the
// binary and the launch parameters. CLI flags override the file.
// With no binary anywhere, the suite attaches to an app that is already up.

import { spawn, execFileSync } from "node:child_process";
import { existsSync, cpSync, mkdirSync, mkdtempSync, readFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, dirname, join, resolve } from "node:path";
import { pathToFileURL, fileURLToPath } from "node:url";
import { waitForPort } from "../fixtures/harness.mjs";
import {
  APP_BUNDLE_BINARY,
  APP_KILL_DEADLINE_MS,
  APP_KILL_GRACE_MS,
  INSPECTOR_PORT,
  PLATFORMS,
  STARTUP_TIMEOUT_MS,
} from "./constants.mjs";

const HERE = dirname(fileURLToPath(import.meta.url));
const LOCAL_CONFIG = join(HERE, "local.mjs");

const TAKES_VALUE = new Set(["--app", "--platform", "--port", "--user-dir", "--config"]);

function fail(message) {
  console.error(message);
  process.exit(1);
}

export function parseCli(argv) {
  let ci = false;
  let verbose = false;
  let xvfb = false;
  let app;
  let platform;
  let port;
  let userDir;
  let configPath;
  const positionals = [];
  const appArgs = [];
  for (let i = 0; i < argv.length; i += 1) {
    const arg = argv[i];
    if (arg === "--ci") {
      ci = true;
      continue;
    }
    if (arg === "--verbose" || arg === "-v") {
      verbose = true;
      continue;
    }
    if (arg === "--xvfb") {
      xvfb = true;
      continue;
    }
    if (TAKES_VALUE.has(arg)) {
      const value = argv[i + 1];
      if (!value || value.startsWith("--")) fail(`${arg} needs a value`);
      i += 1;
      if (arg === "--app") app = value;
      else if (arg === "--platform") platform = value;
      else if (arg === "--port") port = value;
      else if (arg === "--user-dir") userDir = value;
      else configPath = value;
      continue;
    }
    if (arg === "--") {
      appArgs.push(...argv.slice(i + 1));
      break;
    }
    if (arg.startsWith("-")) fail(`unknown flag ${arg}`);
    positionals.push(arg);
  }
  // `--ci <binary> [filter]`. A following word is the binary, as before.
  if (ci) {
    if (!app) app = positionals.shift();
    if (!app) {
      fail("usage: node tests/ui-tests.mjs --ci <app> [filter]\n"
        + "       node tests/ui-tests.mjs [--app <app>] [--platform offscreen|xcb|native] [filter]");
    }
  }
  if (positionals.length > 1) fail(`unexpected arguments: ${positionals.slice(1).join(" ")}`);
  return {
    ci,
    verbose,
    xvfb,
    app: app ?? null,
    platform: platform ?? null,
    port: port ?? null,
    userDir: userDir ?? null,
    configPath: configPath ?? null,
    filter: positionals[0] || "",
    appArgs,
  };
}

async function readFileConfig(path) {
  if (!existsSync(path)) return {};
  const loaded = await import(pathToFileURL(path).href);
  const config = loaded.default ?? loaded;
  if (!config || typeof config !== "object") fail(`config ${path} must export an object`);
  return config;
}

// A .app bundle starts its inner executable. An AppImage and any other file
// are the executable themselves.
export function resolveAppPath(appPath) {
  const resolved = resolve(appPath);
  if (!existsSync(resolved)) fail(`app not found: ${resolved}`);
  const name = basename(resolved);
  if (name.endsWith(".app")) {
    const binary = join(resolved, "Contents", "MacOS", APP_BUNDLE_BINARY);
    if (!existsSync(binary)) {
      fail(`${resolved} has no ${binary}. Pass Contents/MacOS/${APP_BUNDLE_BINARY} itself if the name differs.`);
    }
    return binary;
  }
  return resolved;
}

function checkPlatform(platform) {
  if (!PLATFORMS.includes(platform)) {
    fail(`platform must be one of ${PLATFORMS.join(", ")} (got ${platform})`);
  }
  return platform;
}

export async function loadLaunchConfig(argv = process.argv.slice(2)) {
  const cli = parseCli(argv);
  // A --ci run is Nix, or an explicit headless launch. It does not read
  // local.mjs, so a developer's config cannot change CI.
  const file = cli.ci ? {} : await readFileConfig(cli.configPath || LOCAL_CONFIG);
  const appSource = cli.app ?? file.app ?? null;
  // CLI --platform, then CLI --xvfb, then --ci's offscreen, then the file's
  // platform. A file that only sets xvfb selects xcb here, before an omitted
  // platform would become offscreen. An explicit offscreen next to xvfb still
  // fails below.
  const xvfb = cli.xvfb || (!cli.ci && file.xvfb === true);
  let platform = cli.platform
    ?? (cli.xvfb ? "xcb" : null)
    ?? (cli.ci ? "offscreen" : null)
    ?? file.platform
    ?? (xvfb ? "xcb" : null)
    ?? (appSource ? "offscreen" : null);
  if (platform) platform = checkPlatform(platform);
  if (xvfb && platform === "offscreen") {
    fail("--xvfb starts a display; use --platform xcb, or drop --xvfb for offscreen");
  }
  const port = Number(cli.port ?? file.port ?? INSPECTOR_PORT);
  if (!Number.isInteger(port) || port < 1 || port > 65535) fail(`bad inspector port ${port}`);
  // "default" means nobody named a port, so attaching leaves QML_INSPECTOR_PORT alone.
  const portSource = cli.port != null ? "cli"
    : (!cli.ci && file.port != null ? "file" : "default");
  const userDir = cli.userDir ?? (!cli.ci ? file.userDir : null) ?? null;
  const appArgs = [
    ...(Array.isArray(file.appArgs) ? file.appArgs.map(String) : []),
    ...cli.appArgs.map(String),
  ];
  const env = {};
  if (file.env && typeof file.env === "object") {
    for (const [key, value] of Object.entries(file.env)) env[key] = String(value);
  }
  return {
    ci: cli.ci,
    verbose: cli.verbose || file.verbose === true,
    xvfb,
    platform,
    port,
    portSource,
    userDir: userDir ? resolve(userDir) : null,
    appArgs,
    env,
    filter: cli.filter,
    app: appSource ? resolveAppPath(appSource) : null,
    // What the framework's skip list compares to when it is not launching.
    skipMode: platform === "native" || !platform ? "normal" : platform,
  };
}

export function freshUserDir(group, source = process.env.LOGOS_USER_DIR) {
  const dest = join(tmpdir(), `basecamp-ui-${group}-${process.pid}-${Date.now()}`);
  if (source) {
    cpSync(source, dest, { recursive: true, dereference: true });
    execFileSync("chmod", ["-R", "u+w", dest]);
  } else {
    mkdirSync(join(dest, "modules"), { recursive: true });
    mkdirSync(join(dest, "plugins"), { recursive: true });
  }
  return dest;
}

// Directory for the shared session. null means leave LOGOS_USER_DIR alone:
// that is how --ci uses the directory Nix seeded. Any other launch with no
// explicit directory gets a new one, so the suite does not write the profile
// the app would open on its own.
export function sharedSessionUserDir(launch, env = process.env) {
  if (launch.userDir) return launch.userDir;
  if (launch.ci && env.LOGOS_USER_DIR) return null;
  return freshUserDir("shared", null);
}

// What an isolated group copies. An explicit directory is that path. --ci
// copies LOGOS_USER_DIR, where Nix seeded the fixtures. Any other launch
// copies nothing: an inherited LOGOS_USER_DIR is the developer's profile,
// and boot and repository removal must not start from it.
export function isolatedUserDirSource(launch, env = process.env) {
  if (launch.userDir) return launch.userDir;
  if (launch.ci && env.LOGOS_USER_DIR) return env.LOGOS_USER_DIR;
  return null;
}

// Starts Basecamp. `platform` "native" passes no -platform flag. A user dir
// is passed only when one was resolved; the shared session resolves one in
// sharedSessionUserDir.
export function startApp(bin, {
  port, platform, userDir = null, newInstance = true,
  appArgs = [], env = {},
} = {}) {
  const args = [];
  if (platform === "offscreen" || platform === "xcb") args.push("-platform", platform);
  if (userDir) args.push("--user-dir", userDir);
  if (newInstance) args.push("--new-instance");
  args.push(...appArgs);

  const childEnv = {
    ...process.env,
    ...env,
    QML_INSPECTOR_PORT: String(port),
    QT_FORCE_STDERR_LOGGING: "1",
    LOGOS_NO_SCHEME_REGISTER: "1",
  };
  if (platform === "offscreen" || platform === "xcb") childEnv.QT_QPA_PLATFORM = platform;
  else delete childEnv.QT_QPA_PLATFORM;

  // The app is not wrapped in its own xvfb-run. That display would be invisible
  // to xwininfo and xprop, which the window tests run in this process.
  return spawn(bin, args, { stdio: ["ignore", "pipe", "pipe"], env: childEnv });
}

// One Xvfb for this process, and DISPLAY pointed at it, so the app and the
// window probes share a screen. A later call in the same process reuses it.
let xvfbReady = null;

export function shareXvfbDisplay() {
  if (!xvfbReady) xvfbReady = openSharedXvfb();
  return xvfbReady;
}

async function openSharedXvfb() {
  const dir = mkdtempSync(join(tmpdir(), "basecamp-ui-xvfb-"));
  const file = join(dir, "display");
  const child = spawn("xvfb-run", ["-a", "sh", "-c",
    'umask 077; printf "%s\\n" "$DISPLAY" > "$DISPLAY_FILE"; exec sleep infinity'], {
    env: { ...process.env, DISPLAY_FILE: file },
    stdio: "ignore",
    detached: true,
  });
  let spawnError = null;
  child.on("error", (err) => { spawnError = err; });
  const stop = () => {
    try { process.kill(-child.pid, "SIGTERM"); } catch { /* already gone */ }
    rmSync(dir, { recursive: true, force: true });
  };
  process.on("exit", stop);

  const deadline = Date.now() + 10000;
  while (Date.now() < deadline) {
    if (spawnError) {
      stop();
      throw new Error(`xvfb-run failed to start (${spawnError.message}). Install xvfb.`);
    }
    if (child.exitCode !== null) {
      stop();
      throw new Error(`xvfb-run exited (${child.exitCode}) before publishing DISPLAY. Install xvfb.`);
    }
    try {
      const display = readFileSync(file, "utf8").trim();
      if (/^:\d+(?:\.\d+)?$/.test(display)) {
        process.env.DISPLAY = display;
        return display;
      }
    } catch {
      // Written once Xvfb is up.
    }
    await new Promise((resolveWait) => setTimeout(resolveWait, 50));
  }
  stop();
  throw new Error("xvfb-run did not publish DISPLAY");
}

// Starts the app, waits until its inspector accepts connections, and makes
// process.exit stop that process. `overrides.port` / `userDir` are how an
// isolated group gets its own socket and a copy of the data dir.
export async function launchAndWait(launch, overrides = {}) {
  const port = overrides.port ?? launch.port;
  const userDir = Object.hasOwn(overrides, "userDir") ? overrides.userDir : launch.userDir;
  process.env.QML_INSPECTOR_PORT = String(port);
  if (userDir) process.env.LOGOS_USER_DIR = userDir;
  if (launch.skipMode === "normal") delete process.env.QT_QPA_PLATFORM;
  else process.env.QT_QPA_PLATFORM = launch.skipMode;
  if (launch.xvfb) await shareXvfbDisplay();

  const child = startApp(launch.app, {
    ...launch,
    port,
    userDir,
    newInstance: overrides.newInstance ?? true,
    // The probes read this same DISPLAY. A launch env must not point the app elsewhere.
    env: launch.xvfb ? { ...launch.env, DISPLAY: process.env.DISPLAY } : launch.env,
  });
  forwardAppLogs(child, launch.verbose);
  bindAppLifetime(child);
  try {
    await waitForPort("localhost", port, STARTUP_TIMEOUT_MS, child);
  } catch (err) {
    console.error(err.message);
    child.kill();
    process.exit(1);
  }
  return child;
}

export function forwardAppLogs(child, verbose) {
  const write = (chunk) => {
    if (verbose) process.stderr.write(chunk);
  };
  child.stdout.on("data", write);
  child.stderr.on("data", write);
  child.on("exit", (code, signal) => {
    if (code !== null && code !== 0) {
      console.error(`app exited (code=${code}, signal=${signal})`);
    }
  });
}

// run() ends the process itself. Stop the app first so the next group, and
// the nix sandbox, do not inherit a live Basecamp.
export function bindAppLifetime(child) {
  const hardExit = process.exit.bind(process);
  let leaving = false;
  function stopAppThenExit(code) {
    if (leaving) return;
    leaving = true;
    const gone = () => child.exitCode !== null || child.signalCode !== null;
    if (gone()) {
      hardExit(code);
      return;
    }
    const finish = () => {
      clearTimeout(killed);
      clearTimeout(giveUp);
      hardExit(code);
    };
    const killed = setTimeout(() => child.kill("SIGKILL"), APP_KILL_GRACE_MS);
    const giveUp = setTimeout(finish, APP_KILL_DEADLINE_MS);
    child.once("exit", finish);
    child.kill();
    if (gone()) finish();
  }
  process.exit = stopAppThenExit;
  process.on("exit", () => {
    if (child.exitCode === null && child.signalCode === null) child.kill();
  });
}

export function frameworkArgv(filter, verbose) {
  return [
    process.argv[0],
    process.argv[1],
    ...(filter ? [filter] : []),
    ...(verbose ? ["--verbose"] : []),
  ];
}

// Resolves the launch config without starting Basecamp.
//   node tests/ui/launch-config.test.mjs

import { existsSync, mkdtempSync, mkdirSync, writeFileSync, rmSync } from "node:fs";
import { tmpdir } from "node:os";
import { basename, join } from "node:path";
import { pathToFileURL } from "node:url";
import { isolatedUserDirSource, loadLaunchConfig, parseCli, resolveAppPath, sharedSessionUserDir } from "./launch.mjs";

let failed = 0;
function check(cond, what) {
  if (cond) return;
  failed += 1;
  console.error(`FAIL ${what}`);
}

const realExit = process.exit;
async function expectFail(fn, what) {
  let code = null;
  const errors = [];
  const realError = console.error;
  process.exit = (status) => {
    code = status ?? 0;
    throw new Error(`exit ${code}`);
  };
  console.error = (line) => errors.push(String(line));
  try {
    await fn();
    check(false, `${what} (it returned)`);
  } catch (err) {
    check(code === 1, `${what} (exit ${code}: ${err.message}; ${errors.join(" | ")})`);
  } finally {
    process.exit = realExit;
    console.error = realError;
  }
}

const cli = parseCli(["--ci", "./result/bin/LogosBasecamp", "modules", "--verbose"]);
check(cli.ci === true, "--ci sets ci");
check(cli.app === "./result/bin/LogosBasecamp", "--ci takes the binary");
check(cli.filter === "modules", "filter follows the binary");
check(cli.verbose === true, "--verbose");

const flagged = parseCli([
  "--app", "./app.AppImage", "--platform", "native", "--port", "4000",
  "welcome", "--", "--qml-source", "src",
]);
check(flagged.app === "./app.AppImage", "--app");
check(flagged.platform === "native", "--platform");
check(flagged.port === "4000", "--port");
check(flagged.filter === "welcome", "filter before --");
check(flagged.appArgs.join(" ") === "--qml-source src", "args after --");

await expectFail(() => parseCli(["--nope"]), "unknown flag");
await expectFail(() => parseCli(["--platform"]), "--platform needs a value");
await expectFail(() => parseCli(["--ci"]), "--ci needs a binary");

const root = mkdtempSync(join(tmpdir(), "basecamp-launch-"));
try {
  const plain = join(root, "logos-basecamp.AppImage");
  writeFileSync(plain, "");
  check(resolveAppPath(plain) === plain, "an AppImage is the executable");

  const bundle = join(root, "LogosBasecamp.app");
  const inner = join(bundle, "Contents", "MacOS", "LogosBasecamp");
  mkdirSync(join(bundle, "Contents", "MacOS"), { recursive: true });
  writeFileSync(inner, "");
  check(resolveAppPath(bundle) === inner, "a .app starts Contents/MacOS/LogosBasecamp");

  const emptyBundle = join(root, "Empty.app");
  mkdirSync(emptyBundle);
  await expectFail(() => resolveAppPath(emptyBundle), "a .app without the binary");
  await expectFail(() => resolveAppPath(join(root, "missing")), "a missing path");

  const configPath = join(root, "local.mjs");
  writeFileSync(configPath, `export default { app: ${JSON.stringify(plain)}, platform: "native", port: 4123, appArgs: ["--from-file"], env: { SAMPLE: 1 }, verbose: true };\n`);
  const fromFile = await loadLaunchConfig(["--config", configPath, "boot"]);
  check(fromFile.app === plain, "config app");
  check(fromFile.platform === "native" && fromFile.skipMode === "normal", "config platform native");
  check(fromFile.port === 4123 && fromFile.portSource === "file", "config port");
  check(fromFile.appArgs[0] === "--from-file", "config appArgs");
  check(fromFile.env.SAMPLE === "1", "config env is stringified");
  check(fromFile.verbose === true && fromFile.filter === "boot", "config verbose and filter");

  const overridden = await loadLaunchConfig([
    "--config", configPath, "--platform", "offscreen", "--port", "3768", "--", "--from-cli",
  ]);
  check(overridden.platform === "offscreen" && overridden.skipMode === "offscreen", "CLI platform wins");
  check(overridden.port === 3768 && overridden.portSource === "cli", "CLI port wins");
  check(overridden.appArgs.join(" ") === "--from-file --from-cli", "file args then CLI args");

  const ci = await loadLaunchConfig(["--ci", plain, "--config", configPath, "repositories"]);
  check(ci.platform === "offscreen" && ci.skipMode === "offscreen", "--ci is offscreen");
  check(ci.app === plain, "--ci binary, not the config app");
  check(ci.port === 3768 && ci.portSource === "default", "--ci ignores the config port");
  check(ci.appArgs.length === 0, "--ci ignores config appArgs");
  check(ci.filter === "repositories", "--ci filter");

  const xvfbOnly = join(root, "xvfb-only.mjs");
  writeFileSync(xvfbOnly, `export default { app: ${JSON.stringify(plain)}, xvfb: true };\n`);
  const fromXvfb = await loadLaunchConfig(["--config", xvfbOnly]);
  check(fromXvfb.xvfb === true && fromXvfb.platform === "xcb" && fromXvfb.skipMode === "xcb",
        "file xvfb without a platform uses xcb");

  const xvfbNative = join(root, "xvfb-native.mjs");
  writeFileSync(xvfbNative, `export default { app: ${JSON.stringify(plain)}, xvfb: true, platform: "native" };\n`);
  const nativeXvfb = await loadLaunchConfig(["--config", xvfbNative]);
  check(nativeXvfb.platform === "native" && nativeXvfb.xvfb === true,
        "an explicit platform wins over file xvfb");

  const xvfbOffscreen = join(root, "xvfb-offscreen.mjs");
  writeFileSync(xvfbOffscreen, `export default { app: ${JSON.stringify(plain)}, xvfb: true, platform: "offscreen" };\n`);
  await expectFail(
    () => loadLaunchConfig(["--config", xvfbOffscreen]),
    "file xvfb with offscreen",
  );

  const configUrl = pathToFileURL(configPath).href;
  check(typeof configUrl === "string", "config path is a file URL");
} finally {
  rmSync(root, { recursive: true, force: true });
}

await expectFail(
  () => loadLaunchConfig(["--platform", "wayland"]),
  "unknown platform",
);
await expectFail(
  () => loadLaunchConfig(["--xvfb", "--platform", "offscreen", "--app", "/bin/true"]),
  "xvfb with offscreen",
);

const inherited = sharedSessionUserDir(
  { ci: true, userDir: null },
  { LOGOS_USER_DIR: "/tmp/seeded" },
);
check(inherited === null, "--ci keeps LOGOS_USER_DIR");

const opted = sharedSessionUserDir(
  { ci: false, userDir: "/tmp/asked" },
  { LOGOS_USER_DIR: "/tmp/env" },
);
check(opted === "/tmp/asked", "an explicit userDir is the directory the suite writes");

for (const [label, launch, env] of [
  ["a local launch", { ci: false, userDir: null }, { LOGOS_USER_DIR: "/tmp/env" }],
  ["--ci without LOGOS_USER_DIR", { ci: true, userDir: null }, {}],
]) {
  const fresh = sharedSessionUserDir(launch, env);
  check(typeof fresh === "string" && existsSync(fresh)
        && basename(fresh).startsWith("basecamp-ui-shared-")
        && fresh !== "/tmp/env",
        `${label} gets a new directory`);
  if (typeof fresh === "string") rmSync(fresh, { recursive: true, force: true });
}

check(isolatedUserDirSource({ ci: true, userDir: null }, { LOGOS_USER_DIR: "/tmp/seeded" }) === "/tmp/seeded",
      "--ci isolated group copies LOGOS_USER_DIR");
check(isolatedUserDirSource({ ci: false, userDir: "/tmp/asked" }, { LOGOS_USER_DIR: "/tmp/env" }) === "/tmp/asked",
      "an explicit userDir is what an isolated group copies");
check(isolatedUserDirSource({ ci: false, userDir: null }, { LOGOS_USER_DIR: "/tmp/env" }) === null,
      "a local isolated group does not copy LOGOS_USER_DIR");

if (failed) {
  console.error(`${failed} check(s) failed`);
  process.exit(1);
}
console.log("launch config checks passed");

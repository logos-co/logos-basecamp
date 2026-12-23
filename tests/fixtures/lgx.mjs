// LGX fixture generator: an .lgx is a gzipped ustar tar (manifest.json + payload
// under variants/<platform>/); the lgx CLI (LGX_CLI) stamps the required content
// hashes. Core-module fixtures are manifest-level only, not loadable binaries,
// unless made from a real module's files (`filesFrom`).

import { execFileSync } from "node:child_process";
import { mkdirSync, writeFileSync, readFileSync, rmSync, existsSync, mkdtempSync, cpSync, chmodSync, readdirSync, statSync } from "node:fs";
import { basename, dirname, join, resolve } from "node:path";
import { fileURLToPath, pathToFileURL } from "node:url";
import { tmpdir } from "node:os";

const __dirname = dirname(fileURLToPath(import.meta.url));
const projectRoot = resolve(__dirname, "../..");

export const LGX_CLI =
  process.env.LGX_CLI || resolve(projectRoot, "result-lgx/bin/lgx");

// The portable bundle installs plain variant names — no `-dev` suffix.
export function platformVariant() {
  const key = `${process.platform} ${process.arch}`;
  const map = {
    "linux x64":    "linux-x86_64",
    "linux arm64":  "linux-arm64",
    "darwin arm64": "darwin-arm64",
    "darwin x64":   "darwin-x86_64",
    "win32 x64":    "windows-x86_64",
  };
  const variant = map[key];
  if (!variant) throw new Error(`unsupported platform: ${key}`);
  return variant;
}

function manifestFor({ name, displayName, version, type, dependencies, optionalDependencies = [], description }) {
  const manifest = {
    author: "",
    category: "testing",
    dependencies,
    description,
    display_name: displayName,
    icon: "",
    main: {},
    manifestVersion: "0.3.0",
    name,
    type,
    version,
  };
  if (type === "ui_qml") manifest.view = "Main.qml";
  if (optionalDependencies.length > 0) manifest.optional_dependencies = optionalDependencies;
  return manifest;
}

function metadataFor({ name, displayName, version, type, dependencies, description }) {
  const metadata = {
    name,
    display_name: displayName,
    version,
    type,
    category: "testing",
    description,
    dependencies,
  };
  if (type === "ui_qml") metadata.view = "Main.qml";
  return metadata;
}

function qmlViewFor({ name, displayName, version }) {
  return `import QtQuick

Rectangle {
    id: root
    color: "#1e1e1e"
    Text {
        anchors.centerIn: parent
        text: "${displayName} (${name}) v${version}"
        color: "#ffffff"
        font.pixelSize: 24
    }
}
`;
}

export function writePayload(payloadDir, spec) {
  mkdirSync(payloadDir, { recursive: true });
  writeFileSync(join(payloadDir, "metadata.json"),
    JSON.stringify(metadataFor(spec), null, 2) + "\n");
  if (spec.type === "ui_qml") {
    writeFileSync(join(payloadDir, "Main.qml"), qmlViewFor(spec));
    writeFileSync(join(payloadDir, "qmldir"),
      `module com.logos.module.${spec.name}\n`);
  } else if (spec.filesFrom) {
    // A module as a bundle has it, loadable: not its install's own manifest
    // and variant.
    for (const entry of readdirSync(spec.filesFrom)) {
      if (entry === "manifest.json" || entry === "variant") continue;
      cpSync(join(spec.filesFrom, entry), join(payloadDir, entry), { recursive: true });
    }
    makeWritable(payloadDir);
  } else {
    // What lgx names as its main; nothing loads it.
    writeFileSync(join(payloadDir, mainFileOf(spec)), "placeholder\n");
  }
}

// A package that isn't a QML app names its plugin file as its main.
function mainFileOf(spec) {
  return `${spec.name}_plugin.so`;
}

export function makeLgx(opts) {
  const {
    outFile,
    name,
    version = "0.1.0",
    displayName = name,
    type = "ui_qml",
    dependencies = [],
    optionalDependencies = [],
    description = `basecamp test fixture package (${name})`,
    lgx = LGX_CLI,
    variant = platformVariant(),
    verify = true,
    filesFrom,
  } = opts;
  if (!outFile || !name) throw new Error("makeLgx: outFile and name are required");
  if (!existsSync(lgx)) {
    throw new Error(
      `makeLgx: lgx CLI not found at ${lgx} — build it with ` +
      `"nix build 'github:logos-co/logos-package#lgx' -o result-lgx" ` +
      `or set LGX_CLI`);
  }
  const spec = { name, displayName, version, type, dependencies, optionalDependencies, description,
                 filesFrom };

  const work = join(tmpdir(), `lgx-build-${process.pid}-${name}-${version}`);
  const seed = join(work, "seed");
  const payload = join(work, "payload");
  rmSync(work, { recursive: true, force: true });
  mkdirSync(join(seed, "variants"), { recursive: true });
  writeFileSync(join(seed, "manifest.json"),
    JSON.stringify(manifestFor(spec), null, 2) + "\n");
  writePayload(payload, spec);

  mkdirSync(dirname(outFile), { recursive: true });
  // Plain ustar — the LGX reader doesn't speak pax extended headers.
  execFileSync("tar",
    ["--format", "ustar", "-C", seed, "-czf", outFile, "manifest.json", "variants"]);
  execFileSync(lgx, ["add", outFile, "--variant", variant, "--files", payload, "-y",
                    ...(type === "ui_qml" ? [] : ["--main", mainFileOf(spec)])]);
  if (verify) execFileSync(lgx, ["verify", outFile]);

  rmSync(work, { recursive: true, force: true });
  return outFile;
}

// A signing key named `name` in `dir`, as `lgx keygen` makes one: its DID.
export function makeSigningKey(dir, name, lgx = LGX_CLI) {
  execFileSync(lgx, ["keygen", "--name", name, "--output-dir", dir], { stdio: "ignore" });
  return readFileSync(join(dir, `${name}.did`), "utf-8").trim();
}

// `lgxPath` signed with the key `key` in `keysDir`, by `signer` as it names
// itself.
export function signLgx(lgxPath, { keysDir, key, signer, lgx = LGX_CLI }) {
  execFileSync(lgx, ["sign", lgxPath, "--key", key, "--keys-dir", keysDir, "--name", signer],
               { stdio: "ignore" });
  return lgxPath;
}

// The package's manifest.sig, as a catalog lists it; null when unsigned.
export function readLgxSignature(lgxPath, lgx = LGX_CLI) {
  const out = execFileSync(lgx, ["signature", lgxPath], { encoding: "utf-8" });
  return out.trim() ? JSON.parse(out) : null;
}

// Valid tar, corrupt manifest — deliberately NOT run through lgx (it would refuse).
export function makeBadApp(outDir) {
  const outFile = join(outDir, "bad_app.lgx");
  const work = join(tmpdir(), `lgx-build-${process.pid}-bad_app`);
  rmSync(work, { recursive: true, force: true });
  mkdirSync(join(work, "variants"), { recursive: true });
  writeFileSync(join(work, "manifest.json"),
    '{ "name": "bad_app", "version": "0.1.0", "type": "ui_qml", "depende');
  mkdirSync(outDir, { recursive: true });
  execFileSync("tar",
    ["--format", "ustar", "-C", work, "-czf", outFile, "manifest.json", "variants"]);
  rmSync(work, { recursive: true, force: true });
  return outFile;
}

// Valid gzip'd ustar holding fixture A's payload under variants/<variant>/ and
// no manifest.json — deliberately NOT run through lgx (it would refuse). The
// variant is LGX_VARIANT when set, else the portable one, as makeLgx's.
export function makeNoManifestLgx(outDir, opts = {}) {
  const {
    fileName = "no_manifest.lgx",
    variant = process.env.LGX_VARIANT || platformVariant(),
    spec = FIXTURE_A,
  } = opts;
  const outFile = join(outDir, fileName);
  const work = join(tmpdir(), `lgx-build-${process.pid}-no_manifest`);
  rmSync(work, { recursive: true, force: true });
  writePayload(join(work, "variants", variant), {
    description: `basecamp test fixture package (${spec.name})`,
    ...spec,
  });
  mkdirSync(outDir, { recursive: true });
  execFileSync("tar", ["--format", "ustar", "-C", work, "-czf", outFile, "variants"]);
  rmSync(work, { recursive: true, force: true });
  return outFile;
}

// The first `bytes` bytes of a valid package: a gzip stream cut short, which
// no reader can open. Copied byte for byte, NOT run through makeLgx or the
// lgx CLI (they would refuse it).
export function makeTruncatedLgx(sourceLgx, outDir, opts = {}) {
  const { bytes = 200, fileName = "trunc.lgx" } = opts;
  const whole = readFileSync(sourceLgx);
  if (whole.length <= bytes) {
    throw new Error(
      `makeTruncatedLgx: ${sourceLgx} is ${whole.length} bytes, nothing to cut at ${bytes}`);
  }
  const outFile = join(outDir, fileName);
  mkdirSync(outDir, { recursive: true });
  writeFileSync(outFile, whole.subarray(0, bytes));
  return outFile;
}

// Fixture A's package, sound but for its manifest: `edit` changes the seed
// manifest before it is packed (empty_version.lgx: `"version": ""`;
// no_name.lgx: no `name` key). Built as makeLgx builds, never verified. Where
// the lgx CLI won't add a variant to such a manifest, or hands back one that
// no longer has the fault, the file is packed by hand instead: a valid build
// of the same package, its manifest (content hashes kept) edited the same way
// and the archive tarred again, payload under variants/<variant>/. Returns
// the file and which way it was built, `built`: "lgx add" or "by hand".
export function makeBadManifestLgx(outDir, opts = {}) {
  const {
    fileName,
    edit,
    spec = FIXTURE_A,
    lgx = LGX_CLI,
    variant = process.env.LGX_VARIANT || platformVariant(),
  } = opts;
  if (!fileName || typeof edit !== "function") {
    throw new Error("makeBadManifestLgx: fileName and edit are required");
  }
  if (!existsSync(lgx)) throw new Error(`makeBadManifestLgx: lgx CLI not found at ${lgx} — set LGX_CLI`);
  const full = { optionalDependencies: [],
                 description: `basecamp test fixture package (${spec.name})`, ...spec };
  const outFile = join(outDir, fileName);
  const work = join(tmpdir(), `lgx-build-${process.pid}-${fileName}`);
  const seed = join(work, "seed");
  const payload = join(work, "payload");
  rmSync(work, { recursive: true, force: true });
  mkdirSync(join(seed, "variants"), { recursive: true });
  mkdirSync(outDir, { recursive: true });
  const edited = (manifest) => { edit(manifest); return manifest; };
  const wanted = JSON.stringify(edited({ name: spec.name, version: spec.version }));
  const faultOf = (file) => {
    const { name, version } = readLgxManifest(file);
    return JSON.stringify({ name, version });
  };
  const tarArgs = (dir) => ["--format", "ustar", "-C", dir, "-czf", outFile, "manifest.json", "variants"];

  let built = "lgx add";
  let why = "";
  try {
    writeFileSync(join(seed, "manifest.json"),
      JSON.stringify(edited(manifestFor(full)), null, 2) + "\n");
    writePayload(payload, full);
    execFileSync("tar", tarArgs(seed));
    execFileSync(lgx, ["add", outFile, "--variant", variant, "--files", payload, "-y"],
                 { stdio: ["ignore", "ignore", "pipe"] });
    if (faultOf(outFile) !== wanted) {
      throw new Error(`lgx add left the manifest with ${faultOf(outFile)}, not ${wanted}`);
    }
  } catch (e) {
    built = "by hand";
    why = String((e.stderr && e.stderr.toString().trim()) || e.message).split("\n")[0];
    const valid = join(work, "valid.lgx");
    const unpacked = join(work, "unpacked");
    makeLgx({ ...full, outFile: valid, variant, lgx });
    mkdirSync(unpacked, { recursive: true });
    execFileSync("tar", ["-xzf", valid, "-C", unpacked]);
    const manifestPath = join(unpacked, "manifest.json");
    writeFileSync(manifestPath,
      JSON.stringify(edited(JSON.parse(readFileSync(manifestPath, "utf-8"))), null, 2) + "\n");
    rmSync(outFile, { force: true });
    execFileSync("tar", tarArgs(unpacked));
    if (faultOf(outFile) !== wanted) {
      throw new Error(`makeBadManifestLgx: ${fileName} has ${faultOf(outFile)}, not ${wanted}`);
    }
  }
  rmSync(work, { recursive: true, force: true });
  return { file: outFile, built, why };
}

// no_view_app.lgx: a ui_qml package whose manifest and metadata.json name
// Main.qml as its view, and whose payload holds metadata.json and qmldir but
// no Main.qml. Built as makeLgx builds a valid package, the view removed
// before `lgx add`, never verified (the manifest is sound; only the payload
// lacks a file). Where the lgx CLI won't add such a payload, or hands back an
// archive that has the view after all, the file is packed by hand instead: a
// valid build of the same package, unpacked, its Main.qml removed and the
// archive tarred again, so its manifest's content hashes still count the
// view. Returns the file and which way it was built, `built`: "lgx add" or
// "by hand".
export function makeNoViewLgx(outDir, opts = {}) {
  const {
    fileName = "no_view_app.lgx",
    name = "no_view_app",
    version = "0.1.0",
    displayName = "No View App",
    lgx = LGX_CLI,
    variant = process.env.LGX_VARIANT || platformVariant(),
  } = opts;
  if (!existsSync(lgx)) throw new Error(`makeNoViewLgx: lgx CLI not found at ${lgx} — set LGX_CLI`);
  const spec = { name, displayName, version, type: "ui_qml", dependencies: [], optionalDependencies: [],
                 description: `basecamp test fixture package (${name})` };
  const outFile = join(outDir, fileName);
  const work = join(tmpdir(), `lgx-build-${process.pid}-${fileName}`);
  const seed = join(work, "seed");
  const payload = join(work, "payload");
  rmSync(work, { recursive: true, force: true });
  mkdirSync(join(seed, "variants"), { recursive: true });
  mkdirSync(outDir, { recursive: true });
  const tarArgs = (dir) => ["--format", "ustar", "-C", dir, "-czf", outFile, "manifest.json", "variants"];
  // The archive as the test needs it: the manifest names the view, the
  // payload has its metadata.json and qmldir, and no Main.qml anywhere.
  const check = () => {
    const manifest = readLgxManifest(outFile);
    if (manifest.name !== name || manifest.type !== "ui_qml" || manifest.view !== "Main.qml") {
      throw new Error(`manifest is ${JSON.stringify({ name: manifest.name, type: manifest.type, view: manifest.view })}`);
    }
    const entries = execFileSync("tar", ["-tzf", outFile], { encoding: "utf-8" })
      .split("\n").filter((entry) => entry.length > 0);
    const has = (file) => entries.some((entry) => basename(entry) === file);
    if (has("Main.qml")) throw new Error(`the archive holds a Main.qml: ${JSON.stringify(entries)}`);
    for (const file of ["metadata.json", "qmldir"]) {
      if (!has(file)) throw new Error(`the archive holds no ${file}: ${JSON.stringify(entries)}`);
    }
  };

  let built = "lgx add";
  let why = "";
  try {
    writeFileSync(join(seed, "manifest.json"), JSON.stringify(manifestFor(spec), null, 2) + "\n");
    writePayload(payload, spec);
    rmSync(join(payload, "Main.qml"));
    execFileSync("tar", tarArgs(seed));
    execFileSync(lgx, ["add", outFile, "--variant", variant, "--files", payload, "-y"],
                 { stdio: ["ignore", "ignore", "pipe"] });
    check();
  } catch (e) {
    built = "by hand";
    why = String((e.stderr && e.stderr.toString().trim()) || e.message).split("\n")[0];
    const valid = join(work, "valid.lgx");
    const unpacked = join(work, "unpacked");
    makeLgx({ ...spec, outFile: valid, variant, lgx });
    mkdirSync(unpacked, { recursive: true });
    execFileSync("tar", ["-xzf", valid, "-C", unpacked]);
    rmSync(join(unpacked, "variants", variant, "Main.qml"));
    rmSync(outFile, { force: true });
    execFileSync("tar", tarArgs(unpacked));
    try {
      check();
    } catch (e2) {
      throw new Error(`makeNoViewLgx: ${fileName}: ${e2.message}`);
    }
  }
  rmSync(work, { recursive: true, force: true });
  return { file: outFile, built, why };
}

export function readLgxManifest(lgxPath) {
  const out = execFileSync("tar", ["-xzOf", lgxPath, "manifest.json"],
    { encoding: "utf-8" });
  return JSON.parse(out);
}

export function makeFixtureSet(outDir, opts = {}) {
  mkdirSync(outDir, { recursive: true });
  const version = opts.version || "0.1.0";
  const specs = {
    // A→X,Y / B→Y: uninstalling Y cascades to both apps, X only to A.
    mod_x: { type: "core",   displayName: "Fixture Module X", dependencies: [] },
    mod_y: { type: "core",   displayName: "Fixture Module Y", dependencies: [] },
    app_a: { type: "ui_qml", displayName: "Fixture App A",    dependencies: ["mod_x", "mod_y"] },
    app_b: { type: "ui_qml", displayName: "Fixture App B",    dependencies: ["mod_y"] },
    mod_z: { type: "core",   displayName: "Fixture Module Z", dependencies: ["no_such_module"] },
  };
  const paths = {};
  for (const [name, spec] of Object.entries(specs)) {
    paths[name] = makeLgx({
      outFile: join(outDir, `${name}-${version}.lgx`),
      name, version, ...spec, ...opts,
    });
  }
  paths.bad_app = makeBadApp(outDir);
  return paths;
}

// Fixture A (spec §0.A/§4.7): the standing launcher app pre-seeded at boot —
// the target for app-tile/dock/context-menu tests.
export const FIXTURE_A = {
  name: "test_qml_only",
  version: "0.1.1",
  displayName: "Test QML Only",
  type: "ui_qml",
  dependencies: [],
};

// An app that needs the seeded depsvc module, so unloading depsvc while it
// is open asks the person first (the UI suite's unload confirmation test).
export const FIXTURE_DEPENDENT = {
  name: "dep_user_app",
  version: "0.1.0",
  displayName: "Dep User App",
  type: "ui_qml",
  dependencies: ["depsvc"],
};

// The lifecycle suite's packages (tests/lifecycle-tests.mjs): fixture A at
// two versions, plus a second app so cascade and chooser tests have a
// neighbour. One builder, so every test names them the same way.
export const LIFECYCLE_FIXTURES = {
  A_0_1_1: { ...FIXTURE_A },
  A_0_2_1: { ...FIXTURE_A, version: "0.2.1" },
  B_0_1_1: {
    name: "test_qml_only_b",
    version: "0.1.1",
    displayName: "Test QML Only B",
    type: "ui_qml",
    dependencies: [],
  },
  // Fixture A with a dependency no repository carries: the UI-app analogue
  // of makeFixtureSet's mod_z, for the unresolvable-dependency test. Its
  // own file, so the plain A fixtures stay dependency-free.
  A_0_1_1_NO_SUCH_DEP: {
    ...FIXTURE_A,
    dependencies: ["no_such_module"],
    fileName: "test_qml_only-0.1.1-no_such_module.lgx",
  },
};

// Builds every lifecycle fixture into `outDir` and returns its path by key.
// The variant is LGX_VARIANT when set (a dev build accepts only
// "<platform>-dev"; nix/lifecycle-test.nix exports it), else the portable one.
export function makeLifecycleFixtures(outDir, opts = {}) {
  mkdirSync(outDir, { recursive: true });
  const paths = {};
  for (const [key, spec] of Object.entries(LIFECYCLE_FIXTURES)) {
    // `fileName` names the file when "<name>-<version>.lgx" would collide
    // with another fixture of the same package and version.
    const { fileName = `${spec.name}-${spec.version}.lgx`, ...lgxSpec } = spec;
    paths[key] = makeLgx({
      outFile: join(outDir, fileName),
      variant: process.env.LGX_VARIANT,
      ...lgxSpec,
      ...opts,
    });
  }
  return paths;
}

// Pre-boot seeding (spec §4.7): getInstalledUiPlugins/getInstalledPackages are
// live directory scans for <name>/manifest.json — no install registry — so a
// fixture extracted into <user-dir>/plugins/ is indistinguishable from an
// installed one, at boot and on every refresh().
export function seedPlugin(userDir, fixture) {
  return writeInstalledPlugin(userDir, fixture);
}

// Seed an installed package into a --user-dir.
export function writeInstalledPlugin(userDir, spec) {
  const full = {
    version: "0.1.0",
    displayName: spec.name,
    type: "ui_qml",
    dependencies: [],
    description: `basecamp test fixture package (${spec.name})`,
    ...spec,
  };
  const payload = mkdtempSync(join(tmpdir(), `lgx-payload-${full.name}-`));
  try {
    writePayload(payload, full);
    return installFixture(userDir, manifestFor(full), payload);
  } finally {
    rmSync(payload, { recursive: true, force: true });
  }
}

// A package directory nobody installed: <user-dir>/plugins/<name>/ with a
// manifest.json that is not JSON (`content`, written as given) and a Main.qml
// beside it, so the directory looks like an app. No content hashes, no
// variant file: deliberately not what installFixture lays out. Returns the
// manifest's path and the bytes written.
export function writeCorruptInstalledPlugin(userDir, name, content = "{not json") {
  const dir = join(userDir, "plugins", name);
  mkdirSync(dir, { recursive: true });
  const manifestPath = join(dir, "manifest.json");
  const bytes = Buffer.from(content, "utf-8");
  writeFileSync(manifestPath, bytes);
  writeFileSync(join(dir, "Main.qml"), qmlViewFor({ name, displayName: name, version: "0.1.0" }));
  return { dir, manifestPath, bytes };
}

// Copies out of the nix store keep its read-only modes, which would stop both
// cleanup and an install over them.
function makeWritable(path) {
  const st = statSync(path);
  chmodSync(path, st.mode | 0o200);
  if (st.isDirectory()) for (const e of readdirSync(path)) makeWritable(join(path, e));
}

// Install `payloadDir` into a --user-dir exactly as lgpm lays a package out:
// the variant's files, plus the package's manifest.json -- content hashes
// stamped by lgx -- and a `variant` file. The variant must be one the app's
// package manager accepts (a dev build wants "<platform>-dev"), or it lists the
// package as not loadable: LGX_VARIANT overrides the portable default. Basecamp re-hashes a user-installed
// package before loading it, so a hand-written manifest without hashes is
// refused. `manifest` is the root manifest; a manifest.json at the top of
// `payloadDir` is not part of the payload.
export function installFixture(userDir, manifest, payloadDir, opts = {}) {
  const { lgx = LGX_CLI, variant = process.env.LGX_VARIANT || platformVariant() } = opts;
  if (!existsSync(lgx)) {
    throw new Error(`installFixture: lgx CLI not found at ${lgx} — set LGX_CLI`);
  }
  const work = mkdtempSync(join(tmpdir(), `lgx-install-${manifest.name}-`));
  try {
    const seed = join(work, "seed");
    const payload = join(work, "payload");
    const out = join(work, "out");
    const pkg = join(work, "package.lgx");
    mkdirSync(join(seed, "variants"), { recursive: true });
    writeFileSync(join(seed, "manifest.json"), JSON.stringify(manifest, null, 2) + "\n");
    const root = resolve(payloadDir);
    cpSync(root, payload, {
      recursive: true,
      dereference: true,
      filter: (src) => !(dirname(resolve(src)) === root && basename(src) === "manifest.json"),
    });
    makeWritable(payload);

    // Plain ustar — the LGX reader doesn't speak pax extended headers.
    execFileSync("tar", ["--format", "ustar", "-C", seed, "-czf", pkg, "manifest.json", "variants"]);
    const add = ["add", pkg, "--variant", variant, "--files", payload, "-y"];
    // A package that isn't a QML app names its plugin file, as makeLgx's do.
    const main = Object.values(manifest.main || {})[0]
      || (manifest.type === "ui_qml" ? "" : mainFileOf(manifest));
    if (main) add.push("--main", main);
    execFileSync(lgx, add);
    return placePackage(userDir, pkg, manifest, variant, out, lgx);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
}

// Installs the .lgx at `lgxPath` into a --user-dir as lgpm lays it out, so
// the copy on disk is that very release, root hash included: the one a
// repository serving the same file lists. `variant` as installFixture's.
export function seedRelease(userDir, lgxPath, opts = {}) {
  const { lgx = LGX_CLI, variant = process.env.LGX_VARIANT || platformVariant() } = opts;
  const work = mkdtempSync(join(tmpdir(), "lgx-seed-"));
  try {
    return placePackage(userDir, lgxPath, readLgxManifest(lgxPath), variant, join(work, "out"), lgx);
  } finally {
    rmSync(work, { recursive: true, force: true });
  }
}

// `pkg`'s `variant`, extracted to `out`, put where package_manager keeps
// `manifest`'s package, with the package's manifest.json and a `variant` file.
function placePackage(userDir, pkg, manifest, variant, out, lgx) {
  execFileSync(lgx, ["extract", pkg, "-v", variant, "-o", out]);
  const dest = join(userDir, manifest.type === "core" ? "modules" : "plugins", manifest.name);
  rmSync(dest, { recursive: true, force: true });
  mkdirSync(dirname(dest), { recursive: true });
  cpSync(join(out, variant), dest, { recursive: true });
  makeWritable(dest);
  writeFileSync(join(dest, "manifest.json"), execFileSync("tar", ["-xzOf", pkg, "manifest.json"]));
  writeFileSync(join(dest, "variant"), variant);
  return dest;
}

// Local file:// repo: logos-repo.json + index listing the given .lgx files.
export function writeLocalRepo(dir, opts = {}) {
  const { name = "Local Test Repo", packages = [] } = opts;
  mkdirSync(dir, { recursive: true });

  const indexPath = join(dir, "index.json");
  const repoPath = join(dir, "logos-repo.json");
  const indexUrl = pathToFileURL(indexPath).href;
  const repoUrl = pathToFileURL(repoPath).href;

  const rows = packages.map((lgxPath) => {
    const manifest = readLgxManifest(lgxPath);
    return {
      name: manifest.name,
      repositoryUrl: repoUrl,
      versions: [{
        rootHash: manifest.hashes?.root ?? "",
        url: pathToFileURL(resolve(lgxPath)).href,
        manifest,
      }],
    };
  });

  writeFileSync(indexPath,
    JSON.stringify({ packages: rows }, null, 2) + "\n");
  writeFileSync(repoPath,
    JSON.stringify({ name, description: name, indexUrl }, null, 2) + "\n");
  return { repoUrl, indexUrl, repoPath, indexPath };
}

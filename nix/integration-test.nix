# Integration tests for logos-basecamp.
# Launches the app with -platform offscreen, connects to the Qt Inspector,
# and runs UI tests (click buttons, verify text, etc.).
#
# Requires Node.js for the test runner and the Qt offscreen platform plugin.
{ pkgs, src, appPkg, logosQtMcp, lgx
# Appended to the platform variant fixtures are installed for: a dev build
# accepts only "<platform>-dev", a portable bundle only "<platform>".
, fixtureVariantSuffix ? "-dev"
, appBin ? "${appPkg}/bin/LogosBasecamp", timeoutSec ? 120
# Combined PR-gate budget; elapsed goes to $out/elapsed-seconds, combined check in shutdown-test.nix.
, budgetSec ? 600
# Installed core-module trees (modules/<name>/ layout — the same shape
# nix/app.nix consumes for the app's own pre-installed modules) to copy into
# <user-dir>/modules/ before the app boots. Seeded installed-but-NOT-loaded:
# nothing here asks the runtime to load them, so they sit in the Module
# Inspector as "Not loaded" rows — the one kind of row whose Load/Unload
# toggle is not locked by protectedModules.
, seedModules ? [ ] }:

pkgs.runCommand "logos-basecamp-integration-test" {
  MCP_TEST_BUDGET_SECONDS = toString budgetSec;
  nativeBuildInputs = [ pkgs.coreutils pkgs.nodejs ]
    ++ pkgs.lib.optionals pkgs.stdenv.isLinux [
      pkgs.qt6.qtbase   # provides the offscreen platform plugin
      pkgs.libGL
      pkgs.libglvnd
    ];
} ''

  mkdir -p $out
  # The fixtures below are installed the way lgpm installs a package, content
  # hashes included: Basecamp refuses a user-installed package without them.
  export LGX_CLI="${lgx}/bin/lgx"
  export LGX_VARIANT="$(${pkgs.nodejs}/bin/node --input-type=module -e "
    import { platformVariant } from '${src}/tests/fixtures/lgx.mjs';
    console.log(platformVariant());
  ")${fixtureVariantSuffix}"
  export LOGOS_USER_DIR="$out/app-data"
  mkdir -p "$LOGOS_USER_DIR"

  # Pre-seed fixture A (test_qml_only v0.1.1, spec §0.A) into <user-dir>/plugins/
  # so sidebar/dock tests have a real launcher app from the first boot, and an
  # app needing the seeded depsvc module (the unload confirmation test).
  ${pkgs.nodejs}/bin/node --input-type=module -e "
    import { seedPlugin, FIXTURE_A, FIXTURE_DEPENDENT } from '${src}/tests/fixtures/lgx.mjs';
    seedPlugin(process.env.LOGOS_USER_DIR, FIXTURE_A);
    seedPlugin(process.env.LOGOS_USER_DIR, FIXTURE_DEPENDENT);
  "

  # Never take over the machine's basecamp:// handler from a test. On Linux
  # registration also writes into $HOME and spawns update-desktop-database —
  # neither of which a nix build sandbox wants, and the second is a detached
  # child process appearing in the middle of runs that assert on process exit.
  export LOGOS_NO_SCHEME_REGISTER=1

  export QT_QPA_PLATFORM=offscreen
  export QT_FORCE_STDERR_LOGGING=1
  export QT_LOGGING_RULES="qt.*.debug=false;default.debug=true"

  ${pkgs.lib.optionalString pkgs.stdenv.isLinux ''
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    export LD_LIBRARY_PATH="${pkgs.libGL}/lib:${pkgs.libglvnd}/lib''${LD_LIBRARY_PATH:+:$LD_LIBRARY_PATH}"
  ''}

  # Stage the app-to-app intent fixtures into the throwaway user dir.
  #
  # Hand-written app directories — no nix build, no .lgx, no catalog, no
  # network. Two of them declare the SAME intent, which is the only way to
  # reach the ambiguous branch and the chooser: no two shipping apps provide
  # the same capability, and the real duplicate (wallet_ui) cannot be
  # co-installed.
  #
  # Without this the intent cases in tests/ui/intents.mjs find no requester and skip
  # themselves, which reads as a pass.
  PATH="${pkgs.nodejs}/bin:$PATH" \
    ${pkgs.bash}/bin/bash ${src}/tests/fixtures/intents/build-installed.sh "$LOGOS_USER_DIR"

  # Pre-seed loadable core-module fixtures (depsvc) into <user-dir>/modules/.
  # Plain copy of installed trees, the same staging
  # doctests/basecamp-module-unload.test.yaml does for its module chain; the
  # copy is made writable because store paths are read-only and the app owns
  # this directory. Each seeded module is verified HERE — manifest.json plus a
  # real plugin binary — so a seeding mistake fails the build as one instead
  # of surfacing as an unrelated test failure later.
  ${pkgs.lib.concatMapStrings (seed: ''
    mkdir -p "$LOGOS_USER_DIR/modules"
    cp -RL "${seed}/modules/." "$LOGOS_USER_DIR/modules/"
    chmod -R u+w "$LOGOS_USER_DIR/modules"
    for _mdir in "${seed}/modules/"*/; do
      _mname="$(basename "$_mdir")"
      _mdest="$LOGOS_USER_DIR/modules/$_mname"
      if [ ! -f "$_mdest/manifest.json" ]; then
        echo "ERROR: seeded core module '$_mname' has no manifest.json in $_mdest" >&2
        ls -laR "$_mdest" >&2 || true
        exit 1
      fi
      if ! find "$_mdest" -type f \( -name '*.so' -o -name '*.dylib' -o -name '*.dll' \) | grep -q .; then
        echo "ERROR: seeded core module '$_mname' has no plugin binary in $_mdest" >&2
        ls -laR "$_mdest" >&2 || true
        exit 1
      fi
      echo "Seeded core module fixture: $_mname (not loaded at boot)"
    done
  '') seedModules}

  # QML-only ui_qml apps that fail to load, so tests/ui/load-failure.mjs can assert that a
  # load failure is surfaced to the user (loadFailed dialog) instead of a
  # spinner that silently disappears. broken_view_fixture fails to compile
  # (async pre-compile); required_prop_fixture compiles but fails when it is
  # created (finishUiQmlLoad / setSource); tampered_view_fixture is valid but
  # edited after install, so the integrity check refuses it before loading.
  for _fixture in broken_view_fixture required_prop_fixture tampered_view_fixture; do
    ${pkgs.nodejs}/bin/node ${src}/tests/fixtures/install-fixture.mjs \
      "$LOGOS_USER_DIR" ${src}/tests/fixtures/plugins/$_fixture
  done
  # Edited after install: the launch-time integrity check must refuse it.
  echo "// edited after install" >> "$LOGOS_USER_DIR/plugins/tampered_view_fixture/qml/TamperedView.qml"

  # Point test framework at the nix-built logos-qt-mcp package
  export LOGOS_QT_MCP="${logosQtMcp}"

  # Tee output into BASECAMP_APP_LOG for the G-ERR gate; exec keeps the framework-spawned PID.
  export BASECAMP_APP_LOG="$out/app.log"
  : > "$BASECAMP_APP_LOG"
  cat > app-with-log.sh <<'WRAPPER'
  #!${pkgs.bash}/bin/bash
  # Process substitution below is a bashism; keep the shebang explicitly bash.
  set -euo pipefail
  exec ${appBin} "$@" \
    > >(tee -a "$BASECAMP_APP_LOG") \
    2> >(tee -a "$BASECAMP_APP_LOG" >&2)
  WRAPPER
  chmod +x app-with-log.sh

  echo "Running logos-basecamp integration tests (timeout: ${toString timeoutSec}s)..."

  start=$(date +%s)
  timeout ${toString timeoutSec} \
    ${pkgs.nodejs}/bin/node ${src}/tests/ui-tests.mjs --ci "$PWD/app-with-log.sh" --verbose
  elapsed=$(( $(date +%s) - start ))
  echo "$elapsed" > $out/elapsed-seconds

  # A green suite is not evidence the UI is error-free: a QML TypeError fires
  # per-frame, prints to the app's stdout, and satisfies every assertion in this
  # file, because the assertions look at properties rather than at whether the
  # engine complained. That exact case shipped — a binding dereferencing an
  # absent field on every collapsed chooser row — and 74 tests passed over it.
  #
  # Reads $BASECAMP_APP_LOG rather than capturing the runner's own output: the
  # app-with-log.sh wrapper above already tees the app's stdout AND stderr there,
  # and it lands in $out, so a failing run can be read after the fact.
  #
  # SCRIPT errors only. Every one is a QML expression that threw, which means a
  # binding did not produce a value — always a bug, never environmental.
  # Deliberately NOT every qWarning: this run also emits QSettings and Fontconfig
  # complaints from the sandbox, and a pre-existing implicitWidth binding loop in
  # package_manager_ui's TableHeader. Failing on those would make the guard noise
  # and it would be switched off within a week.
  echo "Checking for QML script errors..."
  if grep -nE "(TypeError|ReferenceError|SyntaxError):|Unable to assign|is not a function" \
       "$BASECAMP_APP_LOG"; then
    echo ""
    echo "FAIL: the app logged QML script errors above."
    echo "The suite passed, which is the point: these do not fail assertions."
    exit 1
  fi

  echo "Integration tests passed in ''${elapsed}s (budget: ''${MCP_TEST_BUDGET_SECONDS}s for both PR-gate suites combined)"
  if [ "$elapsed" -gt "$MCP_TEST_BUDGET_SECONDS" ]; then
    echo "ERROR: ui-tests alone took ''${elapsed}s, over the ''${MCP_TEST_BUDGET_SECONDS}s combined budget" >&2
    exit 1
  fi
''

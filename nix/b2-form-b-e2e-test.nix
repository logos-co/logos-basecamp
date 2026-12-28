# Live Linux Form B (non-Wayland, shared `"ui"` host group) E2E test (`LFB-C1`..`LFB-C4`, `G1266`, `D2`):
# Exercises ALL 8 real ported multi-module Q5 `.lgx` UI apps on `app-form-b` (identical model to macOS Form B):
#   - ZERO `lcn-qt-view-host` binary, ZERO `Wayland` / `qtwayland` linkage
#   - ONE shared `lcn-qt-host --group ui` process running `basecamp_shell` + built-in & admitted Q5 views
#   - Backends remain `"sandbox"`-placed (`NoNewPrivs=1`, `Seccomp=2`), while Q5 views pin `"process"` (`LFB-C1`)
#   - An install admits the app's view to `"ui"`, and starts nothing [G1476]
#   - Runtime negative controls: a view whose admission was taken away is not in `"ui"` until the app is opened, and logosd
#     REFUSES to start an admitted view in a program that is older. The shell says of both that a restart is due
#   - A restart of `"ui"` by logosd, as the window asks for it [G1474], brings up all admitted Q5 views in ONE PID
#     What this does not show: a person's answers. The notice about the restart, its "Not now" and its
#     "Restart window" are in intents-form-b-e2e-test.
#   - Live `G327` remote-mode refusal + live `O4` `consent_prompt` on BOTH `logos-delivery-demo` & `logos-lez-wallet-ui`
#   - Clean LIFO uninstall of all 6 user Q5 apps + zero orphan processes on shutdown.
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard
, lcnQtHost
, lcnViewKit
, testCatalogue
, appPkg
}:

let
  stdenv = common.stdenv;

  # Reuse the REAL production `LcnCoreRuntime` + `StoreOrder` + `ViewPackageVerifier` +
  # `UninstallOrder` + `DaemonCtlClient` + `LcnCallClient` driver compiled with `LOGOS_LINUX_FORM_B=1`!
  storeDriver = stdenv.mkDerivation {
    pname = "b2-form-b-store-driver";
    version = "1.0.0";
    inherit src;
    dontStrip = true;
    dontWrapQtApps = true;
    dontUseCmakeConfigure = true;
    nativeBuildInputs = common.nativeBuildInputs;
    buildInputs = [
      pkgs.qt6.qtbase
      pkgs.qt6.qtdeclarative
      logosSdkCpp
      logosViewModule
      logosViewModuleRuntime
      basecampInstallerCommon
      lcnQtGuard
      lcnQtHost
      lcnViewKit
    ];
    buildPhase = ''
      set -euo pipefail
      mkdir -p driver-src
      cat > driver-src/CMakeLists.txt <<'EOF'
cmake_minimum_required(VERSION 3.24)
project(b1_store_driver LANGUAGES CXX)
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
find_package(Qt6 REQUIRED COMPONENTS Core Network)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "''${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "''${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 PATHS "''${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEW_KIT_CORE_LIB NAMES lcn_view_kit_core PATHS "''${LCN_VIEW_KIT_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
add_executable(b1_store_driver
    ''${CMAKE_SOURCE_DIR}/../tests/b1/e2e_fixture/b1_store_driver.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/ShortSocketDir.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/DaemonCtlClient.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/LcnCallClient.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/ShellClient.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/ViewConnection.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/ViewPairs.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/BuiltInPairs.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/StoreOrder.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/ModuleList.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/BuiltInGrants.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/UninstallOrder.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/WorkerThreads.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/GrantBuilder.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/ViewPackageVerifier.cpp
    ''${CMAKE_SOURCE_DIR}/../app/lcn/LcnCoreRuntime.cpp
    ''${CMAKE_SOURCE_DIR}/../app/utils/BasecampAppMeta.cpp
    ''${CMAKE_SOURCE_DIR}/../app/views/ViewHostConfinement.cpp
)
target_compile_definitions(b1_store_driver PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1 LOGOS_LINUX_FORM_B=1)
target_include_directories(b1_store_driver PRIVATE
    ''${CMAKE_SOURCE_DIR}/../app
    ''${CMAKE_SOURCE_DIR}/../app/interfaces
    ''${CMAKE_SOURCE_DIR}/../app/utils
    "''${LCN_STUBCHECK_DIR}/include"
    "''${LCN_VIEW_KIT_DIR}/include"
)
target_link_libraries(b1_store_driver PRIVATE
    Qt6::Core Qt6::Network
    LogosViewModuleRuntime::runtime
    LogosSdkQt::qt
    BasecampInstaller::qt
    BasecampInstaller::core
    "''${LCN_VIEW_KIT_CORE_LIB}"
    "''${LCN_STUBCHECK_LIB}"
    "''${LCN_VIEWSTUB_LIB}"
    "''${LCN_BLAKE3_LIB}"
    LogosViewModule::view_cbor
    LogosSdk::sdk
)
EOF
      cmake -S driver-src -B build-driver -GNinja -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon}" \
        -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
        -DLCN_VIEW_KIT_DIR="${lcnViewKit}"
      cmake --build build-driver
    '';
    installPhase = ''
      mkdir -p "$out/bin"
      cp build-driver/b1_store_driver "$out/bin/b1_store_driver"
    '';
  };
in
pkgs.runCommand "logos-basecamp-b2-form-b-e2e-test" {
  nativeBuildInputs = [
    pkgs.bash
    pkgs.binutils-unwrapped
    pkgs.b3sum
    pkgs.coreutils
    pkgs.findutils
    pkgs.gnugrep
    pkgs.jq
    pkgs.procps
    pkgs.python3
  ];
} ''
  set -euo pipefail

  WORK="$TMPDIR/b2-form-b-e2e"
  BUNDLE="$WORK/app"
  SESS="$WORK/sess"
  USER_DIR="$WORK/user"
  mkdir -p "$USER_DIR"

  cp -a "${appPkg}" "$BUNDLE"
  chmod -R u+w "$BUNDLE"

  unset QT_PLUGIN_PATH QT_QPA_PLATFORMTHEME LCN_QT_QML_DIR LCN_QT_PLUGINS_DIR || true
  export HOME="$WORK/home"
  mkdir -p "$HOME"
  # Set a hostile ambient WAYLAND_DISPLAY to verify Linux Form B strips it (`LFB-C3`)!
  export WAYLAND_DISPLAY="wayland-should-not-forward"
  export QT_QPA_PLATFORM=offscreen
  export QML_IMPORT_PATH=""
  export QML2_IMPORT_PATH=""
  export LOGOS_NO_SCHEME_REGISTER=1

  LINK_ROOT=$(tr -d '\r\n' < "$BUNDLE/share/logos-basecamp/contracts/basecamp_shell_link.root")
  DECL_CBOR="$BUNDLE/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor"

  cleanup() {
    local rc=$?
    if [ "$rc" -ne 0 ]; then
      echo "--- DIAGNOSTIC: B2 Form B session logs ---"
      for f in "$SESS"/logs/*; do
        [ -f "$f" ] && { echo "=== $f ==="; grep -Ev 'get_readiness|host-stats|list_modules' "$f" | tail -n 120 || true; }
      done
    fi
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop >/dev/null 2>&1 || true
    sleep 1
    pkill -f "$BUNDLE/" >/dev/null 2>&1 || true
  }
  trap cleanup EXIT

  # A stop ends every Module Host by itself. logosd.log starts anew with each logosd.
  assert_no_host_crash() {
    [ -s "$SESS/logs/logosd.log" ] || { echo "FAIL: no logosd.log after: $1"; exit 1; }
    if grep -a 'ended unexpectedly' "$SESS/logs/logosd.log"; then
      echo "FAIL: a Module Host crashed by the end of: $1"
      exit 1
    fi
  }

  find_pids_by_exe() {
    local want
    want=$(readlink -f "$1")
    for p in /proc/[0-9]*; do
      exe=$(readlink -f "$p/exe" 2>/dev/null || true)
      if [ "$exe" = "$want" ]; then
        basename "$p"
      fi
    done
  }

  shell_said() { cat "$SESS/logs/"* 2>/dev/null | grep -acF "basecamp_shell: $1" || true; }

  wait_shell_says() {
    for _ in $(seq 1 80); do
      if [ "$(shell_said "$1")" -gt 0 ]; then return 0; fi
      sleep 0.25
    done
    echo "FAIL: the shell does not say: $1"
    exit 1
  }

  # What the shell says of an app that it cannot open in this window.
  wait_restart_due() { wait_shell_says "$1 opens after a restart of the window"; }

  # What a window leaves for the next one in the session's folder (ReopenApp.h).
  leave_to_reopen() {
    python3 - "$SESS/open-after-restart.cbor" "$1" <<'PY'
import os, sys, time
app = sys.argv[2].encode()
fd = os.open(sys.argv[1], os.O_WRONLY | os.O_CREAT | os.O_EXCL, 0o600)
os.write(fd, b"\xa2\x63app" + bytes([0x60 + len(app)]) + app + b"\x65at_ms\x1b" + int(time.time() * 1000).to_bytes(8, "big"))
os.close(fd)
PY
  }

  # Ends with 4 when the shell is not ready again [G1474].
  restart_ui() { "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json group stop ui --start-again >/dev/null; }

  # The shell takes one link at a time, and answers a request to open an app after 0.4 s at the earliest. A window that was
  # restarted for an app has such a request of its own.
  open_app_link() {
    local out
    for _ in $(seq 1 20); do
      out=$(printf 'basecamp://app/%s' "$1" | \
        "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
          --instance shell --contract "$LINK_ROOT" url=@-)
      jq -e '.result.reason == "Another link is already being handled."' <<< "$out" >/dev/null || break
      sleep 0.25
    done
    jq -e '.status == "ok" and .result.accepted == true' <<< "$out" >/dev/null || { echo "FAIL: open_link $1: $out"; exit 1; }
  }

  # logosd refuses to start $2 of module $1, with the words $3.
  assert_not_started() {
    local out rc
    set +e
    out=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module start "$1" --instance "$2" 2>&1)
    rc=$?
    set -e
    echo "   module start $2: exit $rc: $out"
    [ "$rc" -ne 0 ] || { echo "FAIL: logosd started $2"; exit 1; }
    grep -qF -- "$3" <<< "$out" || { echo "FAIL: another refusal than: $3"; exit 1; }
    assert_unloaded "$1" "$2"
  }

  assert_unloaded() {
    local out
    out=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module status "$1" --instance "$2")
    [ "$(jq -r .result.state <<< "$out")" = unloaded ] || { echo "FAIL: $2 is not unloaded: $out"; exit 1; }
  }

  # Host group `ui` admits exactly the six user views, each by the signer of its package, and none of them runs in it.
  assert_six_admitted_none_live() {
    local out
    out=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json group ls)
    python3 - "$out" "$PUBKEY_HEX" <<'PY'
import json, sys
ui = [g for g in json.loads(sys.argv[1])["result"]["groups"] if g["name"] == "ui"][0]
views = {"storage_ui_view", "chat_ui_view", "openmetrics_ui_view", "blockchain_ui_view", "delivery_demo_view", "lez_wallet_ui_view"}
admitted = sorted((a["module"], a["signer"]) for a in ui["runtime_admissions"])
assert admitted == sorted((v, sys.argv[2]) for v in views), ui
assert not views & {m["module"] for m in ui["live_members"]}, ui
PY
  }

  assert_single_qt_host_no_view_host() {
    local expected_pid="$1"
    local qpids
    qpids=$(find_pids_by_exe "$BUNDLE/bin/lcn-qt-host" || true)
    local qcount
    qcount=$(printf '%s\n' "$qpids" | grep -c '[0-9]' || true)
    [ "$qcount" -eq 1 ] || { echo "FAIL: expected exactly 1 lcn-qt-host PID, got $qcount ($qpids)"; exit 1; }
    if [ -n "$expected_pid" ] && [ "$qpids" != "$expected_pid" ]; then
      echo "FAIL: expected lcn-qt-host PID=$expected_pid, got $qpids"
      exit 1
    fi
    if pgrep -f "lcn-qt-view-host" >/dev/null 2>&1; then
      echo "FAIL: unexpected lcn-qt-view-host process running in Form B session!"
      exit 1
    fi
  }

  assert_backends_sandboxed() {
    local hpids
    hpids=$(find_pids_by_exe "$BUNDLE/libexec/logos-core/logos-module-host" || true)
    test -n "$hpids" || { echo "FAIL: no logos-module-host processes running!"; exit 1; }
    local sandboxed=0
    for pid in $hpids; do
      if grep -Eq '^NoNewPrivs:[[:space:]]*1$' "/proc/$pid/status" &&
         grep -Eq '^Seccomp:[[:space:]]*2$' "/proc/$pid/status"; then
        sandboxed=$((sandboxed + 1))
      fi
    done
    [ "$sandboxed" -ge 1 ] || { echo "FAIL (LFB-C4): expected >=1 sandboxed backend logos-module-host (NoNewPrivs=1, Seccomp=2), got 0"; exit 1; }
  }

  echo "== Stage 1: Verify Linux Form B bundle layout (ZERO lcn-qt-view-host, ZERO Wayland, no .lgx) =="
  ! test -e "$BUNDLE/bin/lcn-qt-view-host" || { echo "FAIL: lcn-qt-view-host leaked into Form B bundle!"; exit 1; }
  ! readelf -d "$BUNDLE/bin/lcn-qt-host" | grep -qi wayland || { echo "FAIL: lcn-qt-host links Wayland!"; exit 1; }
  ! readelf -d "$BUNDLE/lib/logos-core/libbasecamp_shell.so" | grep -qi wayland || { echo "FAIL: libbasecamp_shell links Wayland!"; exit 1; }
  [ -z "$(find "$BUNDLE" -name '*.lgx')" ] || { echo "FAIL: the package of an app is in the bundle [G1479]"; exit 1; }
  [ "$(ls "$BUNDLE/share/logos-basecamp/builtins" | xargs)" = "app_manager_ui package_manager_ui" ] || {
    echo "FAIL: not exactly the two managers are built in"; exit 1; }
  if find "$BUNDLE" -name 'basecamp-app.cbor' | grep -q .; then
    echo "FAIL: legacy Stage-2 basecamp-app.cbor leaked into Form B bundle!"
    exit 1
  fi

  echo "== Stage 2: Cold-start Linux Form B & verify Built-In Q5 System Apps in ONE lcn-qt-host PID =="
  "$BUNDLE/bin/LogosBasecamp" \
    --session-dir "$SESS" \
    --user-dir "$USER_DIR" \
    --node-mode managed \
    --development-trust \
    --intents-attention immediate \
    --width 1280 \
    --height 800 \
    --timeout-ms 30000

  QT_HOST_PID=$(find_pids_by_exe "$BUNDLE/bin/lcn-qt-host" | head -n 1 || true)
  test -n "$QT_HOST_PID" || { echo "FAIL: lcn-qt-host not running!"; exit 1; }
  assert_single_qt_host_no_view_host "$QT_HOST_PID"

  # [LFB-C3] Confirm WAYLAND_DISPLAY was NOT forwarded into lcn-qt-host!
  if tr '\0' '\n' < "/proc/$QT_HOST_PID/environ" | grep -q '^WAYLAND_DISPLAY='; then
    echo "FAIL (LFB-C3): WAYLAND_DISPLAY leaked into Form B lcn-qt-host environment!"
    exit 1
  fi

  # Verify D2 `host-groups ui` state (`host_alive=true`, `program=qt-host`, `placement=process`, `allow_solo_fallback=false`).
  HG_JSON=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json group ls)
  python3 - "$HG_JSON" "$QT_HOST_PID" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
want_pid = int(sys.argv[2])
groups = doc["result"]["groups"]
ui = [g for g in groups if g["name"] == "ui"]
assert len(ui) == 1, f"expected ui group, got {groups}"
g = ui[0]
assert g["host_alive"] is True, g
assert g["host_pid"] == want_pid, f"host_pid mismatch: {g['host_pid']} != {want_pid}"
assert g["program"] == "qt-host", g
assert g["bootstrap_member"] == "shell", g
assert g["recovery_mode"] == "bootstrap-only", g
assert g["allow_solo_fallback"] is False, g
assert g["allow_runtime_admission"] is True, g
assert len(g.get("runtime_admissions", [])) == 0, g
print(f"Verified Form B host group 'ui' live (pid={want_pid}, runtime_admissions=0)!")
PY

  # Open BOTH built-in Q5 apps in the SAME `lcn-qt-host` PID and verify live S1 & B2-C4 PM routes!
  for pair in \
    "package_manager_ui:package_manager_ui_backend:package_manager_ui_view" \
    "app_manager_ui:app_manager_ui_backend:app_manager_ui_view"; do
    IFS=: read -r appId backMod viewMod <<< "$pair"
    OPEN_OUT=$(printf 'basecamp://app/%s' "$appId" | \
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
        --instance shell --contract "$LINK_ROOT" url=@-)
    python3 - "$OPEN_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["status"] == "ok" and doc["result"]["accepted"] is True, doc
PY
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$backMod" --instance "$backMod" --state ready
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$viewMod" --instance "$viewMod" --state ready
    assert_single_qt_host_no_view_host "$QT_HOST_PID"
    assert_backends_sandboxed
    ROUTES_OK=0
    for _ in $(seq 1 20); do
      ROUTES_JSON=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json route ls)
      if python3 - "$ROUTES_JSON" "$viewMod" "$backMod" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
view_mod, back_mod = sys.argv[2], sys.argv[3]
routes = doc.get("result", {}).get("routes", [])
def inst_of(v):
    return v.get("module_instance_id") if isinstance(v, dict) else v
has_view_back = any(
    inst_of(r.get("consumer")) == view_mod and r.get("module") == back_mod and r.get("state") == "ready"
    for r in routes
)
has_shell_intents = any(
    inst_of(r.get("consumer")) == "shell" and r.get("module") == "intents_module" and r.get("state") == "ready"
    for r in routes
)
pm_routes = [
    r for r in routes
    if inst_of(r.get("consumer")) == back_mod and r.get("module") == "logos_package_manager" and r.get("state") == "ready"
]
if not (has_view_back and has_shell_intents and pm_routes):
    sys.exit(1)
for r in pm_routes:
    acc = r.get("access", {})
    assert len(acc.get("methods", [])) == 4, f"expected 4 read-only PM methods, got {acc}"
    assert len(acc.get("subscribe_events", [])) == 1, f"expected 1 PM event, got {acc}"
PY
      then
        ROUTES_OK=1
        break
      fi
      sleep 0.25
    done
    [ "$ROUTES_OK" -eq 1 ] || { echo "FAIL: missing live S1 routes for built-in $appId"; exit 1; }
    echo "  [OK] Built-in Q5 app $appId running in-process inside lcn-qt-host PID=$QT_HOST_PID!"
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop "$viewMod" --instance "$viewMod" >/dev/null
  done

  echo "== Stage 3: Install ALL 6 User Q5 Apps (Form B, each admitted by its install), Negative Controls, the restart of 'ui' =="
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop --wait
  for _ in $(seq 1 40); do
    if ! pgrep -f "$SESS" >/dev/null 2>&1; then break; fi
    sleep 0.25
  done
  assert_no_host_crash "the first stop"
  sleep 0.25

  USER_APPS=(logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui)
  # The bundle's own lcn-pkg reads the catalogue.
  bash ${./catalogue}/check-catalogue.sh "$BUNDLE/bin/lcn-pkg" ${./catalogue}/test.pub ${testCatalogue} "''${USER_APPS[@]}" \
    | tee "$WORK/catalogue.txt"
  read -r KID PUBKEY_HEX < ${./catalogue}/test.pub
  CAT_HEX=$(b3sum --no-names ${testCatalogue}/catalog.cbor)
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" trust anchor add \
    --kid "$KID" --key "$PUBKEY_HEX" --development "''${USER_APPS[@]}"
  cp -L ${testCatalogue}/objects/* "$SESS/state/local-store/"
  chmod 0600 "$SESS/state/local-store/"*

  "$BUNDLE/bin/LogosBasecamp" --session-dir "$SESS" --user-dir "$USER_DIR" --development-trust --timeout-ms 30000
  QT_HOST_PID=$(find_pids_by_exe "$BUNDLE/bin/lcn-qt-host" | head -n 1 || true)
  test -n "$QT_HOST_PID" || { echo "FAIL: lcn-qt-host not running after relaunch!"; exit 1; }
  assert_single_qt_host_no_view_host "$QT_HOST_PID"

  "$BUNDLE/bin/logosctl" --session-dir "$SESS" reload-package-catalog \
    --storage local --object "hex:$CAT_HEX" --digest "$CAT_HEX"

  declare -A INSTALLED_BACK
  declare -A INSTALLED_VIEW
  declare -A INSTALLED_VER

  for spec in \
    "logos-storage-ui:storage_ui_backend:storage_ui_view" \
    "logos-chat-ui:chat_ui_backend:chat_ui_view" \
    "openmetrics-ui:openmetrics_ui_backend:openmetrics_ui_view" \
    "logos-blockchain-ui:blockchain_ui_backend:blockchain_ui_view" \
    "logos-delivery-demo:delivery_demo_backend:delivery_demo_view" \
    "logos-lez-wallet-ui:lez_wallet_ui_backend:lez_wallet_ui_view"; do
    IFS=: read -r pkg backMod viewMod <<< "$spec"
    ver=$(awk -v p="$pkg" '$1 == p { print $2 }' "$WORK/catalogue.txt")
    test -n "$ver" || { echo "FAIL: $pkg missing from the catalogue"; exit 1; }
    INSTALLED_VER["$pkg"]="$ver"

    INST_OUT=$("${storeDriver}/bin/b1_store_driver" \
      install-expect-ok "$SESS" "$DECL_CBOR" "$pkg" "$ver" "b2-fb-$pkg")
    echo "   $INST_OUT"
    backInst=$(sed -nE "s/.*$backMod=([^ ]+).*/\1/p" <<< "$INST_OUT")
    viewInst=$(sed -nE "s/.*$viewMod=([^ ]+).*/\1/p" <<< "$INST_OUT")
    test -n "$backInst" || { echo "FAIL: $pkg did not create $backMod"; exit 1; }
    test -n "$viewInst" || { echo "FAIL: $pkg did not create $viewMod"; exit 1; }
    INSTALLED_BACK["$pkg"]="$backInst"
    INSTALLED_VIEW["$pkg"]="$viewInst"

    # [LFB-C1, LFB-C4] Verify Form B D1 install-config (`host_program=qt-host`, ZERO `host_channels`)
    # AND split placement pins (`view` -> `process`, `backend` -> `sandbox`)!
    CFG_JSON=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module install-config "$viewMod")
    V_SUM=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module summary "$viewInst")
    B_SUM=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module summary "$backInst")
    python3 - "$CFG_JSON" "$V_SUM" "$B_SUM" "$viewMod" "$backMod" <<'PY'
import json, sys
cfg = json.loads(sys.argv[1])
vsum = json.loads(sys.argv[2])
bsum = json.loads(sys.argv[3])
vmod, bmod = sys.argv[4], sys.argv[5]
entries = cfg["result"]["entries"]
assert len(entries) == 1, f"{vmod}: {entries}"
e = entries[0]
assert e["host_program"] == "qt-host", f"{vmod} expected qt-host, got {e}"
assert not e.get("host_channels"), f"{vmod} must NOT have host_channels in Form B: {e}"
vimpl = vsum["result"]["selection"]["implementation"]
bimpl = bsum["result"]["selection"]["implementation"]
assert vimpl["strategy"] == "hosted_dynamic" and vimpl["placement"] == "process", f"{vmod} expected hosted_dynamic/process, got {vsum}"
assert bimpl["strategy"] == "hosted_dynamic" and bimpl["placement"] == "sandbox", f"{bmod} expected hosted_dynamic/sandbox, got {bsum}"
PY
  done

  # [G1476] The approved install is the consent: it admitted the views, and started none.
  assert_six_admitted_none_live
  echo "  [OK] The six installs admitted exactly their six views to host group 'ui', and started none"

  # [LFB-C4] Runtime negative control A: a view whose admission is taken away is out of the group. (To core it is then a module
  # like any other: started by hand it would run in a program of its own, and never in the window's.)
  LEZ_VIEW="''${INSTALLED_VIEW[logos-lez-wallet-ui]}"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json group remove ui lez_wallet_ui_view --signer "$PUBKEY_HEX" >/dev/null
  if (assert_six_admitted_none_live) 2>/dev/null; then echo "FAIL: lez_wallet_ui_view is still in the group"; exit 1; fi
  echo "  [OK] Negative control A passed: lez_wallet_ui_view is out of the group"

  # [G1476] Opening the app admits it again, without a question of trust. The running program is older than that, so the shell
  # says that the window has to restart, and starts nothing.
  open_app_link logos-lez-wallet-ui
  wait_restart_due logos-lez-wallet-ui
  assert_six_admitted_none_live

  # [LFB-C4] Runtime negative control B (logosd D2 `allow_solo_fallback: false` + restart-required gate): an admitted view does
  # not start in a program that is older. The shell knows it by these words (SharedWindowOpening.h).
  assert_not_started lez_wallet_ui_view "$LEZ_VIEW" "predates the group's current definition"
  echo "  [OK] Negative control B passed: logosd refused the admitted lez_wallet_ui_view before the restart of ui"

  # An app that its install admitted: here core's refusal of the start is what tells the shell.
  open_app_link logos-storage-ui
  wait_restart_due logos-storage-ui
  assert_unloaded storage_ui_view "''${INSTALLED_VIEW[logos-storage-ui]}"
  assert_single_qt_host_no_view_host "$QT_HOST_PID"
  echo "  [OK] The shell says of both apps that they open after a restart of the window"

  # The restart as the window asks logosd for it, with the app's name in the file that it leaves for the next one.
  leave_to_reopen logos-storage-ui
  restart_ui

  NEW_QT_HOST_PID=$(find_pids_by_exe "$BUNDLE/bin/lcn-qt-host" | head -n 1 || true)
  test -n "$NEW_QT_HOST_PID" || { echo "FAIL: lcn-qt-host not running after the restart of ui!"; exit 1; }
  [ "$NEW_QT_HOST_PID" != "$QT_HOST_PID" ] || { echo "FAIL: expected fresh lcn-qt-host PID after the restart"; exit 1; }
  QT_HOST_PID="$NEW_QT_HOST_PID"
  assert_single_qt_host_no_view_host "$QT_HOST_PID"

  # The new window took the name out of the file: it opened and mounted `storage_ui_view` inside the fresh `"ui"` host group + sandboxed backend!
  STOR_BACK="''${INSTALLED_BACK[logos-storage-ui]}"
  STOR_VIEW="''${INSTALLED_VIEW[logos-storage-ui]}"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait storage_ui_backend --instance "$STOR_BACK" --state ready
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait storage_ui_view --instance "$STOR_VIEW" --state ready
  assert_single_qt_host_no_view_host "$QT_HOST_PID"
  assert_backends_sandboxed
  STATE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call storage_ui_backend get_view_state --instance "$STOR_BACK")
  python3 - "$STATE_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc.get("status") == "ok" and isinstance(doc.get("result"), dict), f"logos-storage-ui get_view_state failed: {doc}"
PY
  assert_no_host_crash "the stop of group ui"
  echo "  [OK] logosd restarted shared group 'ui' in fresh lcn-qt-host PID=$QT_HOST_PID, and its window opened logos-storage-ui!"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop storage_ui_view --instance "$STOR_VIEW" >/dev/null

  # Open the next 4 admitted user Q5 apps (ending with `logos-lez-wallet-ui` freshly foreground)
  # and verify ALL run inside the SAME `lcn-qt-host` PID! (`logos-delivery-demo` opens freshly in Stage 4.)
  for spec in \
    "logos-chat-ui:chat_ui_backend:chat_ui_view" \
    "openmetrics-ui:openmetrics_ui_backend:openmetrics_ui_view" \
    "logos-blockchain-ui:blockchain_ui_backend:blockchain_ui_view" \
    "logos-lez-wallet-ui:lez_wallet_ui_backend:lez_wallet_ui_view"; do
    IFS=: read -r pkg backMod viewMod <<< "$spec"
    backInst="''${INSTALLED_BACK[$pkg]}"
    viewInst="''${INSTALLED_VIEW[$pkg]}"

    OPEN_OUT=$(printf 'basecamp://app/%s' "$pkg" | \
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
        --instance shell --contract "$LINK_ROOT" url=@-)
    python3 - "$OPEN_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["status"] == "ok" and doc["result"]["accepted"] is True, doc
PY

    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$backMod" --instance "$backInst" --state ready
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$viewMod" --instance "$viewInst" --state ready
    assert_single_qt_host_no_view_host "$QT_HOST_PID"
    assert_backends_sandboxed

    STATE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call "$backMod" get_view_state --instance "$backInst")
    python3 - "$STATE_OUT" "$pkg" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc.get("status") == "ok" and isinstance(doc.get("result"), dict), f"{sys.argv[2]} get_view_state failed: {doc}"
PY
    echo "   [OK] $pkg live in-process in lcn-qt-host PID=$QT_HOST_PID + sandboxed backend ($backInst) + get_view_state OK!"

    if [ "$pkg" != "logos-lez-wallet-ui" ]; then
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop "$viewMod" --instance "$viewInst" >/dev/null
    fi
  done

  echo "== Stage 4: Verify O4 lez_wallet_ui & delivery_demo -> consent_prompt & G327 refusal in Form B =="
  DELIV_BACK="''${INSTALLED_BACK[logos-delivery-demo]}"
  DELIV_VIEW="''${INSTALLED_VIEW[logos-delivery-demo]}"
  LEZ_BACK="''${INSTALLED_BACK[logos-lez-wallet-ui]}"

  python3 - "$SESS/daemon-config.cbor" <<'PY'
import sys
raw_cfg = open(sys.argv[1], "rb").read()
for forbidden in [b"delivery_demo", b"rln_module", b"lez_wallet_ui", b"lez_core", b"basecamp.sensitive.prompt"]:
    assert forbidden not in raw_cfg, f"{forbidden!r} leaked into daemon-config.cbor"
PY

  # lez_wallet_ui_backend (currently foreground) G327 + live O4 consent_prompt
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call lez_wallet_ui_backend set_remote_mode \
    --instance "$LEZ_BACK" remote_mode=true
  LEZ_REMOTE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call lez_wallet_ui_backend open_wallet \
    --instance "$LEZ_BACK")
  python3 - "$LEZ_REMOTE_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc.get("result", {}).get("failure", {}).get("code") == "remote-refused", doc
PY
  if grep -q "consent_prompt:.*module=lez_wallet_ui_backend" "$SESS/logs/"* 2>/dev/null; then
    echo "FAIL (G327): consent_prompt invoked while lez_wallet_ui_backend in remote_mode!"
    exit 1
  fi
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call lez_wallet_ui_backend set_remote_mode \
    --instance "$LEZ_BACK" remote_mode=false
  set +e
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 5s call lez_wallet_ui_backend open_wallet \
    --instance "$LEZ_BACK" >/dev/null 2>&1
  set -e
  sleep 0.5
  grep -Eq "consent_prompt:.*module=lez_wallet_ui_backend.*purpose=unlock.*dialog_shown=true" "$SESS/logs/"* || {
    echo "FAIL (O4): lez_wallet_ui_backend.open_wallet did not trigger consent_prompt!"
    exit 1
  }

  # Freshly open logos-delivery-demo (6th user app) into foreground, verify single PID + get_view_state + G327 + live O4 consent_prompt!
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop lez_wallet_ui_view --instance "$LEZ_VIEW" >/dev/null
  DELIV_OPEN=$(printf 'basecamp://app/logos-delivery-demo' | \
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
      --instance shell --contract "$LINK_ROOT" url=@-)
  python3 - "$DELIV_OPEN" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["status"] == "ok" and doc["result"]["accepted"] is True, doc
PY
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait delivery_demo_backend --instance "$DELIV_BACK" --state ready
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait delivery_demo_view --instance "$DELIV_VIEW" --state ready
  assert_single_qt_host_no_view_host "$QT_HOST_PID"
  assert_backends_sandboxed
  STATE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend get_view_state --instance "$DELIV_BACK")
  python3 - "$STATE_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc.get("status") == "ok" and isinstance(doc.get("result"), dict), f"logos-delivery-demo get_view_state failed: {doc}"
PY
  echo "   [OK] logos-delivery-demo live in-process in lcn-qt-host PID=$QT_HOST_PID + sandboxed backend ($DELIV_BACK) + get_view_state OK!"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend set_remote_mode \
    --instance "$DELIV_BACK" remote_mode=true
  REMOTE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend unlock_keystore \
    --instance "$DELIV_BACK")
  python3 - "$REMOTE_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc.get("result", {}).get("failure", {}).get("code") == "remote-refused", doc
PY
  if grep -q "consent_prompt:.*module=delivery_demo_backend" "$SESS/logs/"* 2>/dev/null; then
    echo "FAIL (G327): consent_prompt invoked while delivery_demo_backend in remote_mode!"
    exit 1
  fi
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend set_remote_mode \
    --instance "$DELIV_BACK" remote_mode=false
  set +e
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 5s call delivery_demo_backend unlock_keystore \
    --instance "$DELIV_BACK" >/dev/null 2>&1
  set -e
  sleep 0.5
  grep -Eq "consent_prompt:.*module=delivery_demo_backend.*purpose=unlock.*dialog_shown=true" "$SESS/logs/"* || {
    echo "FAIL (O4): delivery_demo_backend.unlock_keystore did not trigger consent_prompt!"
    exit 1
  }
  echo "  [OK] Verified G327 + live O4 consent_prompt on both lez_wallet_ui_backend and delivery_demo_backend!"

  # [G1476] A window that was restarted for an app does not ask for that restart again. The mark is the file that the window before
  # it leaves (ReopenApp.h). Here the test leaves it, for an app that it takes out of the group first: the new window lets it in
  # once more, which is too late for this window as well.
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop delivery_demo_view --instance "$DELIV_VIEW" >/dev/null || true
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop lez_wallet_ui_view --instance "$LEZ_VIEW" >/dev/null || true
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json group remove ui chat_ui_view --signer "$PUBKEY_HEX" --stop-removed >/dev/null
  DUE_BEFORE=$(shell_said "logos-chat-ui opens after a restart of the window")
  leave_to_reopen logos-chat-ui
  restart_ui
  NEW_QT_HOST_PID=$(find_pids_by_exe "$BUNDLE/bin/lcn-qt-host" | head -n 1 || true)
  [ -n "$NEW_QT_HOST_PID" ] && [ "$NEW_QT_HOST_PID" != "$QT_HOST_PID" ] || { echo "FAIL: no fresh lcn-qt-host after the second restart"; exit 1; }
  QT_HOST_PID="$NEW_QT_HOST_PID"
  assert_single_qt_host_no_view_host "$QT_HOST_PID"
  wait_shell_says "logos-chat-ui did not open, although Logos Basecamp's window was restarted for it."
  test ! -e "$SESS/open-after-restart.cbor" || { echo "FAIL: the new window left the file of the one before it"; exit 1; }
  [ "$(shell_said "logos-chat-ui opens after a restart of the window")" = "$DUE_BEFORE" ] || { echo "FAIL: the shell asks for the same restart again"; exit 1; }
  assert_unloaded chat_ui_view "''${INSTALLED_VIEW[logos-chat-ui]}"
  # Another app that is new to the window: the mark is for the one.
  DUE_BEFORE=$(shell_said "openmetrics-ui opens after a restart of the window")
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json group remove ui openmetrics_ui_view --signer "$PUBKEY_HEX" >/dev/null
  open_app_link openmetrics-ui
  wait_restart_due openmetrics-ui
  [ "$DUE_BEFORE" -eq 0 ] || { echo "FAIL: openmetrics-ui was due before"; exit 1; }
  assert_no_host_crash "the second stop of group ui"
  echo "  [OK] A window that was restarted for logos-chat-ui does not ask for that again, and asks for another app"

  echo "== Stage 5: Remove D2 Group Admissions, Clean LIFO Uninstall of ALL 6 Apps & Shutdown =="
  for spec in \
    "logos-storage-ui:storage_ui_view" \
    "logos-chat-ui:chat_ui_view" \
    "openmetrics-ui:openmetrics_ui_view" \
    "logos-blockchain-ui:blockchain_ui_view" \
    "logos-delivery-demo:delivery_demo_view" \
    "logos-lez-wallet-ui:lez_wallet_ui_view"; do
    IFS=: read -r pkg viewMod <<< "$spec"
    ver="''${INSTALLED_VER[$pkg]}"
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json group remove ui "$viewMod" \
      --signer "$PUBKEY_HEX" --stop-removed >/dev/null
    "${storeDriver}/bin/b1_store_driver" uninstall-expect-ok "$SESS" "$DECL_CBOR" "$pkg" "$ver"
    echo "  [OK] Removed admission & LIFO uninstalled $pkg@$ver"
  done

  "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop
  for _ in $(seq 1 40); do
    if ! kill -0 "$QT_HOST_PID" 2>/dev/null && \
       ! pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1; then
      break
    fi
    sleep 0.5
  done
  if kill -0 "$QT_HOST_PID" 2>/dev/null || \
     pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1; then
    echo "FAIL: orphan daemon/host processes left after Form B shutdown!"
    ps -ef || true
    exit 1
  fi
  assert_no_host_crash "the last stop"

  echo "=== B2 LINUX FORM B (NON-WAYLAND) ALL-8-APPS E2E TEST: ALL 5 STAGES PASSED! ==="
  mkdir -p "$out"
  echo ok > "$out/result"
''

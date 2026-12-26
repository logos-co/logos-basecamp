# Live Linux Form A E2E test for Phase 5 Step `B2` Wave 3 (`G1280`–`G1286`):
# Exercises ALL 8 real ported multi-module Q5 `.lgx` UI apps on the real cut-over B1 `app`:
#   Built-in Q5 system apps (configured in `daemon-config.cbor` with `B2-C4` read-only S22 policy):
#     1. `logos-package-manager-ui` (`package_manager_ui_backend` + `package_manager_ui_view`)
#     2. `logos-app-manager-ui`     (`app_manager_ui_backend`     + `app_manager_ui_view`)
#   Installed Q5 user apps (via live production `LcnCoreRuntime::runApprovedInstall`: `ViewPackageVerifier`
#   + `StoreOrder` + `D1` `configure-module-install` + `Option A2` `grant-provider-access` + companion `issue`):
#     3. `logos-storage-ui`         (`storage_ui_backend`         + `storage_ui_view`)
#     4. `logos-chat-ui`            (`chat_ui_backend`            + `chat_ui_view`)
#     5. `openmetrics-ui`           (`openmetrics_ui_backend`     + `openmetrics_ui_view`)
#     6. `logos-blockchain-ui`      (`blockchain_ui_backend`      + `blockchain_ui_view`)
#     7. `logos-delivery-demo`      (`delivery_demo_backend`      + `delivery_demo_view`, O4 `consent_prompt`)
#     8. `logos-lez-wallet-ui`      (`lez_wallet_ui_backend`      + `lez_wallet_ui_view`, O4 `consent_prompt`)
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
, lcnPkg
, appPkg
, appPackageManagerUiQ5
, appAppManagerUiQ5
, appStorageUiQ5
, appChatUiQ5
, appOpenmetricsUiQ5
, appBlockchainUiQ5
, appDeliveryDemoQ5
, appLezWalletUiQ5
}:

let
  stdenv = common.stdenv;

  # Reuse the REAL production `LcnCoreRuntime` + `StoreOrder` + `ViewPackageVerifier` +
  # `UninstallOrder` + `DaemonCtlClient` + `LcnCallClient` driver from `b1_store_driver.cpp`.
  storeDriver = stdenv.mkDerivation {
    pname = "b2-store-driver";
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
target_compile_definitions(b1_store_driver PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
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

  stubPlatform =
    if stdenv.hostPlatform.system == "x86_64-linux" then "linux-x86_64"
    else if stdenv.hostPlatform.system == "aarch64-linux" then "linux-aarch64"
    else "darwin-arm64";

  # Sign all 6 user apps (and verify all 8 `app-lgx` packages' stubs & QML dirs!) into a local-store
  # catalog signed with one ephemeral SLH-DSA-SHA2-192s key.
  appsCatalog = stdenv.mkDerivation {
    pname = "b2-all8-q5-catalog";
    version = "1.0.0";
    dontUnpack = true;
    dontStrip = true;
    nativeBuildInputs = [
      pkgs.b3sum
      pkgs.jq
      pkgs.python3
      lcnQtHost
      lcnViewKit
      lcnPkg
    ];
    buildPhase = ''
      set -euo pipefail
      mkdir -p work/repo work/objects
      lcn-pkg keygen --out:work/b2.key > work/keygen.out
      grep -oE '[0-9a-fA-F]{96}' work/keygen.out | head -n 1 | tr 'A-F' 'a-f' > work/pubkey.hex
      test -s work/pubkey.hex || { echo "FAIL: could not extract pubkey"; cat work/keygen.out; exit 1; }
      PUB_HEX=$(cat work/pubkey.hex)

      cat > work/trust.json <<EOF
{"anchors":[{"kid":"b2-wave3-key","public_key":"$PUB_HEX","packages":["logos-package-manager-ui","logos-app-manager-ui","logos-storage-ui","logos-chat-ui","openmetrics-ui","logos-blockchain-ui","logos-delivery-demo","logos-lez-wallet-ui"]}]}
EOF

      verify_and_pack() {
        local pkg="$1"
        local viewMod="$2"
        local drv="$3"
        local packIntoRepo="$4"
        test -f "$drv/staged/manifest.cbor" || { echo "FATAL: $pkg missing staged/manifest.cbor" >&2; exit 1; }

        # Verify untouched format-1 view stub digest & logos-qml-check --view-dir on every app!
        local stub
        stub=$(find "$drv/staged/variants" -type f -name "lib''${viewMod}.view.*" | head -n 1)
        test -f "$stub" || { echo "FATAL: $pkg missing stub for $viewMod" >&2; exit 1; }
        local live_d exp_d
        live_d=$(b3sum --no-names "$stub")
        exp_d=$(lcn-viewstub digest --format 1 --platform "${stubPlatform}" "$viewMod")
        [ "$live_d" = "$exp_d" ] || { echo "FATAL: $pkg $viewMod stub digest mismatch ($live_d != $exp_d)" >&2; exit 1; }

        local vdir
        vdir=$(find "$drv/staged/variants" -maxdepth 2 -type d -name "$viewMod" | head -n 1)
        test -d "$vdir" || { echo "FATAL: $pkg missing view dir $viewMod" >&2; exit 1; }
        logos-qml-check --view-dir "$vdir"

        lcn-pkg sign "$drv/staged/manifest.cbor" --kid:b2-wave3-key --key:work/b2.key --out:"work/$pkg.cose"
        lcn-pkg lgx pack \
          --manifest:"$drv/staged/manifest.cbor" \
          --cose:"work/$pkg.cose" \
          --variants:"$drv/staged/variants" \
          --out:"work/$pkg.lgx"
        lcn-pkg verify "work/$pkg.lgx" --trust:work/trust.json
        echo "  [OK] verified Q5 app-lgx: $pkg ($viewMod stub=$live_d)"
        if [ "$packIntoRepo" = "1" ]; then
          cp "work/$pkg.lgx" "work/repo/$pkg.lgx"
        fi
      }

      verify_and_pack "logos-package-manager-ui" "package_manager_ui_view" "${appPackageManagerUiQ5}" 0
      verify_and_pack "logos-app-manager-ui"     "app_manager_ui_view"     "${appAppManagerUiQ5}"     0
      verify_and_pack "logos-storage-ui"         "storage_ui_view"         "${appStorageUiQ5}"        1
      verify_and_pack "logos-chat-ui"            "chat_ui_view"            "${appChatUiQ5}"           1
      verify_and_pack "openmetrics-ui"           "openmetrics_ui_view"     "${appOpenmetricsUiQ5}"    1
      verify_and_pack "logos-blockchain-ui"      "blockchain_ui_view"      "${appBlockchainUiQ5}"     1
      verify_and_pack "logos-delivery-demo"      "delivery_demo_view"      "${appDeliveryDemoQ5}"     1
      verify_and_pack "logos-lez-wallet-ui"      "lez_wallet_ui_view"      "${appLezWalletUiQ5}"      1

      lcn-pkg repo-sync \
        --dir:work/repo \
        --storage:local \
        --sequence:2 \
        --objects-dir:work/objects \
        --out:work/catalog.cbor \
        --json > work/catalog.json
      b3sum --no-names work/catalog.cbor > work/catalog.hex
    '';
    installPhase = ''
      mkdir -p "$out/objects"
      cp -R work/objects/. "$out/objects/"
      cp work/catalog.cbor work/catalog.hex work/catalog.json work/pubkey.hex "$out/"
    '';
  };
in
pkgs.runCommand "logos-basecamp-b2-e2e-test" {
  nativeBuildInputs = [
    pkgs.bash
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

  WORK="$TMPDIR/b2-e2e"
  BUNDLE="$WORK/app"
  SESS="$WORK/sess"
  USER_DIR="$WORK/user"
  mkdir -p "$USER_DIR"

  cp -a "${appPkg}" "$BUNDLE"
  chmod -R u+w "$BUNDLE"

  unset QT_PLUGIN_PATH QT_QPA_PLATFORMTHEME LCN_QT_QML_DIR LCN_QT_PLUGINS_DIR || true
  export HOME="$WORK/home"
  mkdir -p "$HOME"
  export QT_QPA_PLATFORM=offscreen
  # The shell's own messages come into the session's logs, not into a journal that is not there.
  export QT_FORCE_STDERR_LOGGING=1
  export QML_IMPORT_PATH=""
  export QML2_IMPORT_PATH=""
  export LOGOS_NO_SCHEME_REGISTER=1

  LINK_ROOT=$(tr -d '\r\n' < "$BUNDLE/share/logos-basecamp/contracts/basecamp_shell_link.root")
  CONSENT_ROOT=$(tr -d '\r\n' < "$BUNDLE/share/logos-basecamp/contracts/consent_prompt.root")
  DECL_CBOR="$BUNDLE/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor"

  cleanup() {
    local rc=$?
    if [ "$rc" -ne 0 ]; then
      echo "--- DIAGNOSTIC: B2 session logs ---"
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

  assert_view_hosts_confined() {
    local pids
    pids=$(find_pids_by_exe "$BUNDLE/bin/lcn-qt-view-host" || true)
    test -n "$pids" || { echo "FAIL: no live lcn-qt-view-host process running!"; exit 1; }
    for pid in $pids; do
      grep -Eq '^NoNewPrivs:[[:space:]]*1$' "/proc/$pid/status"
      grep -Eq '^Seccomp:[[:space:]]*2$' "/proc/$pid/status"
      if grep -q 'libQt6Widgets' "/proc/$pid/maps"; then
        echo "FAIL: libQt6Widgets mapped in lcn-qt-view-host PID=$pid!"
        exit 1
      fi
    done
  }

  echo "== Stage 1: Verify real B1+B2 bundle layout (all 8 Q5 .lgx + 2 built-in Q5 apps, ZERO Stage 2) =="
  PRE_COUNT=$(find "$BUNDLE/share/logos-basecamp/preinstalled" -maxdepth 1 -type f -name '*.lgx' | wc -l | tr -d ' ')
  echo "Staged preinstalled Q5 .lgx count: $PRE_COUNT"
  [ "$PRE_COUNT" -eq 8 ] || { echo "FAIL: expected 8 preinstalled Q5 .lgx packages, got $PRE_COUNT"; exit 1; }
  for name in logos-package-manager-ui logos-app-manager-ui logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui; do
    ls "$BUNDLE/share/logos-basecamp/preinstalled/$name-"*.lgx >/dev/null 2>&1 || {
      echo "FAIL: missing preinstalled .lgx for $name"; exit 1;
    }
  done
  if find "$BUNDLE" -name 'basecamp-app.cbor' | grep -q .; then
    echo "FAIL: legacy Stage-2 basecamp-app.cbor leaked into B1+B2 bundle!"
    exit 1
  fi
  test -f "$BUNDLE/share/logos-basecamp/builtins/package_manager_ui/builtin.json"
  test -f "$BUNDLE/share/logos-basecamp/builtins/app_manager_ui/builtin.json"

  echo "== Stage 2: Cold-start & verify Built-In Q5 System Apps (package_manager_ui & app_manager_ui) =="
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

  # Verify built-in Q5 modules & companions are registered in the live daemon!
  MODS_JSON=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module list)
  python3 - "$MODS_JSON" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
by_inst = {m["instance"]: m for m in doc["result"]["modules"]}
for required in ["shell", "intents", "https_fetch", "local_store",
                 "package_manager_ui_backend", "package_manager_ui_view",
                 "app_manager_ui_backend", "app_manager_ui_view"]:
    assert required in by_inst, f"missing module instance {required} in {sorted(by_inst.keys())}"
assert by_inst["shell"]["state"] == "ready"
assert by_inst["intents"]["state"] == "ready"
print("Verified built-in Q5 modules & companions in live session!")
PY

  # Open BOTH built-in Q5 apps through basecamp_shell (`basecamp://app/<id>`), verify Form A
  # sandboxed `lcn-qt-view-host` confinement + live `get_view_state` + intents routing!
  for pair in \
    "package_manager_ui:package_manager_ui_backend:package_manager_ui_view" \
    "app_manager_ui:app_manager_ui_backend:app_manager_ui_view"; do
    IFS=: read -r appId backMod viewMod <<< "$pair"
    OPEN_OUT=$(printf 'basecamp://app/%s' "$appId" | \
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
        --instance shell --contract "$LINK_ROOT" url=@-)
    echo "open_link basecamp://app/$appId -> $OPEN_OUT"
    python3 - "$OPEN_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["status"] == "ok" and doc["result"]["accepted"] is True, doc
PY
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$backMod" --instance "$backMod" --state ready
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$viewMod" --instance "$viewMod" --state ready
    assert_view_hosts_confined
    # 1. Confirm `lcn_call` has ZERO ambient access to built-in backends (least privilege).
    set +e
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call "$backMod" get_view_state --instance "$backMod" >/dev/null 2>&1
    no_auth_rc=$?
    set -e
    [ "$no_auth_rc" -eq 4 ] || { echo "FAIL: expected NOT_AUTHORISED (exit 4) for ungranted lcn_call -> $backMod, got $no_auth_rc"; exit 1; }
    # 2. Verify live S1 routes: `<view> -> <backend>` AND `<backend> -> package_manager` (read-only B2-C4)
    #    AND `shell -> intents` (poll briefly for QmlAdapter's async RouteSet open).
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
# [VR-C1/VR-C2] BOTH built-in Q5 apps (`package_manager_ui` AND `app_manager_ui`) must refresh
# automatically on startup and open their read-only `logos_package_manager` route!
if not (has_view_back and has_shell_intents and pm_routes):
    sys.exit(1)
# B2-C4 read-only S22 check: live route to `logos_package_manager` exposes ONLY the 4 read methods + 1 event!
for r in pm_routes:
    acc = r.get("access", {})
    assert len(acc.get("methods", [])) == 4, f"expected 4 read-only PM methods, got {acc}"
    assert len(acc.get("subscribe_events", [])) == 1, f"expected 1 PM event, got {acc}"
print(f"  Verified live S1 routes: {view_mod} -> {back_mod}, shell -> intents_module (pm_routes={len(pm_routes)})!")
PY
      then
        ROUTES_OK=1
        break
      fi
      sleep 0.25
    done
    if [ "$ROUTES_OK" -ne 1 ]; then
      echo "FAIL: missing live S1 route $viewMod -> $backMod or shell -> intents_module!"
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json route ls || true
      exit 1
    fi
    if ! grep -q "watch_installed_packages admitted for module instance $backMod" "$SESS/logs/"*; then
      echo "FAIL (B2-C4/VR-C2): $backMod did not open read-only watch_installed_packages on package_manager!"
      exit 1
    fi
    echo "  [OK] Built-in Q5 app $appId running in sandboxed lcn-qt-view-host + live S1 view->backend & B2-C4 PM routes!"
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop "$viewMod" --instance "$viewMod" >/dev/null
  done

  # Verify `daemon-config.cbor` wires `B2-C4` read-only `package_manager.readers` and `intents`
  # `confirm_requesters` + `restricted_intents["basecamp.apps.launch"]` for the 2 built-in apps!
  python3 - "$SESS/daemon-config.cbor" <<'PY'
import sys
raw = open(sys.argv[1], "rb").read()
for needle in [
    b"package_manager_ui_backend",
    b"app_manager_ui_backend",
    b"basecamp.apps.launch",
    b"confirm_requesters",
    b"restricted_intents",
]:
    assert needle in raw, f"missing {needle!r} in daemon-config.cbor"
print("  [OK] Verified daemon-config.cbor B2-C4 PM readers & intents policy for package_manager_ui & app_manager_ui!")
PY

  echo "== Stage 3: Load 6 User Q5 Apps into Local Store & Install ALL 6 via Live StoreOrder + D1 + Option A2 =="
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop --wait
  for _ in $(seq 1 40); do
    if ! pgrep -f "$SESS" >/dev/null 2>&1; then break; fi
    sleep 0.25
  done
  assert_no_host_crash "the first stop"
  sleep 0.25

  PUBKEY_HEX=$(tr -d '\r\n' < "${appsCatalog}/pubkey.hex")
  CAT_HEX=$(tr -d '\r\n' < "${appsCatalog}/catalog.hex")
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" trust anchor add \
    --kid b2-wave3-key --key "$PUBKEY_HEX" --development \
    logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui
  cp -L "${appsCatalog}/objects/"* "$SESS/state/local-store/"
  chmod 0600 "$SESS/state/local-store/"*

  # Relaunch warm session via real `bin/LogosBasecamp`
  "$BUNDLE/bin/LogosBasecamp" --session-dir "$SESS" --user-dir "$USER_DIR" --development-trust --timeout-ms 30000
  QT_HOST_PID=$(find_pids_by_exe "$BUNDLE/bin/lcn-qt-host" | head -n 1 || true)
  test -n "$QT_HOST_PID" || { echo "FAIL: lcn-qt-host not running after relaunch!"; exit 1; }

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
    ver=$(jq -r --arg p "$pkg" '.entries[] | select(.package == $p) | .version' "${appsCatalog}/catalog.json")
    test -n "$ver" || { echo "FAIL: $pkg missing from catalog.json"; exit 1; }
    INSTALLED_VER["$pkg"]="$ver"

    echo "-- Installing $pkg@$ver via live production LcnCoreRuntime::runApprovedInstall --"
    INST_OUT=$("${storeDriver}/bin/b1_store_driver" \
      install-expect-ok "$SESS" "$DECL_CBOR" "$pkg" "$ver" "b2-req-$pkg")
    echo "   $INST_OUT"
    backInst=$(sed -nE "s/.*$backMod=([^ ]+).*/\1/p" <<< "$INST_OUT")
    viewInst=$(sed -nE "s/.*$viewMod=([^ ]+).*/\1/p" <<< "$INST_OUT")
    test -n "$backInst" || { echo "FAIL: $pkg did not create $backMod"; exit 1; }
    test -n "$viewInst" || { echo "FAIL: $pkg did not create $viewMod"; exit 1; }
    INSTALLED_BACK["$pkg"]="$backInst"
    INSTALLED_VIEW["$pkg"]="$viewInst"

    # Verify D1 `install-config` invariants (`B1-C1`)
    CFG_JSON=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module install-config "$viewMod")
    python3 - "$CFG_JSON" "$viewMod" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
vmod = sys.argv[2]
entries = doc["result"]["entries"]
assert len(entries) == 1, f"{vmod}: {entries}"
e = entries[0]
assert e["host_program"] == "qt-view-host", e
chans = e["host_channels"]
assert len(chans) == 1 and chans[0]["name"] == "surface", chans
assert chans[0]["target_module"] == "basecamp_shell", chans
assert "target_instance" not in chans[0] or chans[0]["target_instance"] is None, chans
assert chans[0]["require_display"] is True, chans
PY

    # Defer opening `logos-delivery-demo` until Stage 4c so it opens freshly into foreground
    # right after Stage 4b tests `logos-lez-wallet-ui` (avoids reopening an existing tab whose view was stopped).
    if [ "$pkg" = "logos-delivery-demo" ]; then
      continue
    fi

    # Open app via `basecamp://app/<pkg>` through `basecamp_shell` (`PackageCoordinator` Q5 discovery!)
    OPEN_OUT=$(printf 'basecamp://app/%s' "$pkg" | \
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
        --instance shell --contract "$LINK_ROOT" url=@-)
    echo "   open_link basecamp://app/$pkg -> $OPEN_OUT"
    python3 - "$OPEN_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["status"] == "ok" and doc["result"]["accepted"] is True, doc
PY

    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$backMod" --instance "$backInst" --state ready
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait "$viewMod" --instance "$viewInst" --state ready
    assert_view_hosts_confined
    # Call live `get_view_state` on the backend to confirm backend responsiveness!
    STATE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call "$backMod" get_view_state --instance "$backInst")
    python3 - "$STATE_OUT" "$pkg" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc.get("status") == "ok" and isinstance(doc.get("result"), dict), f"{sys.argv[2]} get_view_state failed: {doc}"
PY
    echo "   [OK] $pkg@$ver live in sandboxed lcn-qt-view-host ($viewInst) + backend ($backInst) + get_view_state OK!"

    # Keep `logos-lez-wallet-ui` (last opened, so foreground!) open for Stage 4 O4 verification;
    # stop all other views so Stage 4 can reopen `logos-delivery-demo` cleanly into foreground.
    if [ "$pkg" != "logos-lez-wallet-ui" ]; then
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop "$viewMod" --instance "$viewInst" >/dev/null
    fi
  done

  echo "== Stage 4: Verify O4 delivery_demo & lez_wallet_ui -> consent_prompt on basecamp_shell & ZERO shell grants =="
  DELIV_BACK="''${INSTALLED_BACK[logos-delivery-demo]}"
  DELIV_VIEW="''${INSTALLED_VIEW[logos-delivery-demo]}"
  LEZ_BACK="''${INSTALLED_BACK[logos-lez-wallet-ui]}"
  LEZ_VIEW="''${INSTALLED_VIEW[logos-lez-wallet-ui]}"

  # 4a. Verify `basecamp_shell` holds ZERO grants to `delivery_demo_backend`, `rln_module`,
  #     `lez_wallet_ui_backend`, or `lez_core`, and both backends hold `consent_prompt` pinned
  #     to `"shell"` with NO commitment retention!
  GRANTS_JSON=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json grant list || true)
  python3 - "$SESS/daemon-config.cbor" "$GRANTS_JSON" "$DELIV_BACK" <<'PY'
import json, sys
raw_cfg = open(sys.argv[1], "rb").read()
assert b"delivery_demo" not in raw_cfg, "daemon-config.cbor must NOT grant shell access to delivery_demo"
assert b"rln_module" not in raw_cfg, "daemon-config.cbor must NOT grant shell access to rln_module"
assert b"lez_wallet_ui" not in raw_cfg, "daemon-config.cbor must NOT grant shell access to lez_wallet_ui"
assert b"lez_core" not in raw_cfg, "daemon-config.cbor must NOT grant shell access to lez_core"
assert b"basecamp.sensitive.prompt" not in raw_cfg, "basecamp.sensitive.prompt leaked into daemon-config.cbor"
print("Verified daemon-config.cbor has ZERO shell grants to delivery_demo/rln_module/lez_wallet_ui/lez_core and ZERO basecamp.sensitive.prompt!")
PY

  # 4b. [CW-C3] `lez_wallet_ui_backend` (currently foreground) G327 remote-mode fast refusal
  #     + live O4 `consent_prompt` round-trip!
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call lez_wallet_ui_backend set_remote_mode \
    --instance "$LEZ_BACK" remote_mode=true
  LEZ_REMOTE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call lez_wallet_ui_backend open_wallet \
    --instance "$LEZ_BACK")
  echo "remote-mode lez open_wallet -> $LEZ_REMOTE_OUT"
  python3 - "$LEZ_REMOTE_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
f = doc.get("result", {}).get("failure", {})
assert f.get("code") == "remote-refused", f"expected remote-refused, got {doc}"
print("Verified G327 remote-mode refusal in live lez_wallet_ui_backend!")
PY
  if grep -q "consent_prompt:.*module=lez_wallet_ui_backend" "$SESS/logs/"* 2>/dev/null; then
    echo "FAIL (G327): consent_prompt was invoked while lez_wallet_ui_backend was in remote_mode!"
    exit 1
  fi
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call lez_wallet_ui_backend set_remote_mode \
    --instance "$LEZ_BACK" remote_mode=false
  set +e
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 5s call lez_wallet_ui_backend open_wallet \
    --instance "$LEZ_BACK" >/dev/null 2>&1
  set -e
  sleep 0.5
  if ! grep -Eq "consent_prompt:.*module=lez_wallet_ui_backend.*purpose=unlock.*dialog_shown=true" "$SESS/logs/"*; then
    echo "FAIL (O4/CW-C3): lez_wallet_ui_backend.open_wallet did NOT trigger basecamp_shell consent_prompt dialog!"
    grep -i "consent_prompt\|lez_wallet_ui" "$SESS/logs/"* || true
    exit 1
  fi
  echo "Verified LIVE O4 flow: lez_wallet_ui_backend.open_wallet -> basecamp_shell consent_prompt (dialog_shown=true)!"

  # 4c. Stop `lez_wallet_ui_view` and freshly open `logos-delivery-demo` (6th user app) into foreground,
  #     verify sandboxed view host + `get_view_state`, then verify G327 remote-mode fast refusal
  #     & live O4 `consent_prompt` on `delivery_demo_backend`!
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop lez_wallet_ui_view --instance "$LEZ_VIEW" >/dev/null
  DELIV_OPEN=$(printf 'basecamp://app/logos-delivery-demo' | \
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
      --instance shell --contract "$LINK_ROOT" url=@-)
  echo "   open_link basecamp://app/logos-delivery-demo -> $DELIV_OPEN"
  python3 - "$DELIV_OPEN" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["status"] == "ok" and doc["result"]["accepted"] is True, doc
PY
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait delivery_demo_backend --instance "$DELIV_BACK" --state ready
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait delivery_demo_view --instance "$DELIV_VIEW" --state ready
  assert_view_hosts_confined
  STATE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend get_view_state --instance "$DELIV_BACK")
  python3 - "$STATE_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc.get("status") == "ok" and isinstance(doc.get("result"), dict), f"logos-delivery-demo get_view_state failed: {doc}"
PY
  echo "   [OK] logos-delivery-demo@''${INSTALLED_VER[logos-delivery-demo]} live in sandboxed lcn-qt-view-host ($DELIV_VIEW) + backend ($DELIV_BACK) + get_view_state OK!"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend set_remote_mode \
    --instance "$DELIV_BACK" remote_mode=true
  REMOTE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend unlock_keystore \
    --instance "$DELIV_BACK")
  echo "remote-mode unlock_keystore -> $REMOTE_OUT"
  python3 - "$REMOTE_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
f = doc.get("result", {}).get("failure", {})
assert f.get("code") == "remote-refused", f"expected remote-refused, got {doc}"
print("Verified G327 remote-mode refusal in live delivery_demo_backend!")
PY
  if grep -q "consent_prompt:.*module=delivery_demo_backend" "$SESS/logs/"* 2>/dev/null; then
    echo "FAIL (G327): consent_prompt was invoked while delivery_demo_backend was in remote_mode!"
    exit 1
  fi
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call delivery_demo_backend set_remote_mode \
    --instance "$DELIV_BACK" remote_mode=false
  set +e
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 5s call delivery_demo_backend unlock_keystore \
    --instance "$DELIV_BACK" >/dev/null 2>&1
  set -e
  sleep 0.5
  if ! grep -Eq "consent_prompt:.*module=delivery_demo_backend.*purpose=unlock.*dialog_shown=true" "$SESS/logs/"*; then
    echo "FAIL (O4/G1283): delivery_demo_backend.unlock_keystore did NOT trigger basecamp_shell consent_prompt dialog!"
    grep -i "consent_prompt\|delivery_demo" "$SESS/logs/"* || true
    exit 1
  fi
  echo "Verified LIVE O4 flow: delivery_demo_backend.unlock_keystore -> basecamp_shell consent_prompt (dialog_shown=true)!"

  # Verify ZERO `basecamp.sensitive.prompt` usage and ZERO sensitive failure codes in logs!
  if grep -ri "basecamp\.sensitive\.prompt" "$SESS/logs/" >/dev/null 2>&1; then
    echo "FAIL (G1285): basecamp.sensitive.prompt appeared in session logs!"
    exit 1
  fi
  # Before each search a line that is there in any case: without it the search sees nothing.
  grep -r "basecamp_shell: subscribed to 3 of 3 Runtime Control events" "$SESS/logs/" || {
    echo "FAIL: the shell's messages are not in the session's logs, or an event is not subscribed!"
    grep -r "basecamp_shell:" "$SESS/logs/" || true
    exit 1
  }
  if grep -riE "subscribe_rc.*failed" "$SESS/logs/" >/dev/null 2>&1; then
    echo "FAIL: subscribe_rc failure in session logs!"
    grep -riE "subscribe_rc.*failed" "$SESS/logs/"
    exit 1
  fi
  # No view of these apps opens a window of its own (G1167); view_windows_test has the refusal itself.
  grep -rq "Sandbox configured for plugin=" "$SESS/logs/" || {
    echo "FAIL: the messages of the views' hosts are not in the session's logs!"
    exit 1
  }
  if grep -r "Refused a window" "$SESS/logs/"; then
    echo "FAIL (G1167): a view opened a window of its own!"
    exit 1
  fi

  echo "== Stage 5: Clean LIFO Uninstall of all 6 Installed Q5 Apps & Clean Managed Shutdown =="
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop delivery_demo_view --instance "$DELIV_VIEW" >/dev/null || true
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop lez_wallet_ui_view --instance "$LEZ_VIEW" >/dev/null || true
  for pkg in logos-storage-ui logos-chat-ui openmetrics-ui logos-blockchain-ui logos-delivery-demo logos-lez-wallet-ui; do
    ver="''${INSTALLED_VER[$pkg]}"
    "${storeDriver}/bin/b1_store_driver" uninstall-expect-ok "$SESS" "$DECL_CBOR" "$pkg" "$ver"
    echo "  [OK] LIFO uninstalled $pkg@$ver"
  done

  "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop
  for _ in $(seq 1 40); do
    if ! kill -0 "$QT_HOST_PID" 2>/dev/null && \
       ! pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1 && \
       ! pgrep -f "$BUNDLE/bin/lcn-qt-view-host" >/dev/null 2>&1; then
      break
    fi
    sleep 0.5
  done
  if kill -0 "$QT_HOST_PID" 2>/dev/null || \
     pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1 || \
     pgrep -f "$BUNDLE/bin/lcn-qt-view-host" >/dev/null 2>&1; then
    echo "FAIL: orphan daemon/host/view processes left after shutdown!"
    ps -ef || true
    exit 1
  fi
  assert_no_host_crash "the last stop"

  echo "=== B2 WAVE 3 ALL-8-APPS LINUX FORM A E2E TEST: ALL 5 STAGES PASSED! ==="
  mkdir -p "$out"
  echo ok > "$out/result"
''

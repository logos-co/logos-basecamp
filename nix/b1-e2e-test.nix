# Live Linux Form A E2E test for Phase 5 Stage `B1-A` (`G1260`–`G1271`, `B1-C1`–`B1-C6`, `B1A-R1`–`B1A-R8`).
#
# Runs DIRECTLY against the REAL cut-over `app` package layout (NO synthetic `$BUNDLE/bin/logos-module-host`!),
# exercising:
#   1. Cold-start via `bin/LogosBasecamp` with §7.1 CLI flags (`--development-trust`, `--intents-attention`,
#      `--width`, `--height`, `--uri`) and ZERO `QT_PLUGIN_PATH`/`LCN_QT_*` env vars (`B1A-R2`, `B1A-R5`, `B1A-R8`).
#   2. Real `lcn-qt-host` hosting `libbasecamp_shell.so` (`instance "shell"`) with REAL `plugins/main_ui/main_ui.so`
#      live-mapped in `/proc/$QT_HOST_PID/maps` (`B1A-R1`) and ZERO `subscribe_rc ... failed` warnings (`B1A-R3`).
#   3. Live `basecamp://` link admission (`B1A-R4`): rejects invalid URLs & non-`"web"` external intents;
#      accepts raise-only & admitted links via `LinkUrlInbox` -> `LinkRequestCoordinator`.
#   4. Live `NC-B1-4` CA isolation: `lcn_call` calling `consent_prompt.prompt_secret` is DENIED (`NOT_AUTHORISED`).
#   5. Live production `LcnCoreRuntime::runApprovedInstall` (`b1_store_driver`):
#      - Rejects a tampered Q5 package (`b1_evil_app@1.0.0`, stub bytes tampered) BEFORE any protected write
#        via `ViewPackageVerifier` and removes the package cleanly!
#      - Installs valid `b1_probe_app@1.0.0` via `ViewPackageVerifier` -> `setPackagePin(placement="sandbox")`
#        -> `create_module(placement="sandbox")` -> `D1` `configureModuleInstall(qt-view-host, resource_folder,
#        surface -> basecamp_shell [omitted target_instance], logos-core-nim.display)`!
#      - Starts `b1_probe_view` in sandboxed `lcn-qt-view-host` (`NoNewPrivs: 1`, `Seccomp: 2`, ZERO `libQt6Widgets`).
#      - Uninstalls `b1_probe_app@1.0.0` via live production `LcnCoreRuntime::uninstallPackage` (LIFO: stop ->
#        D1 `clearModuleInstall` -> `revokeAutoGrants` -> `clearPin` -> `retire` -> `removePackage`)!
#   6. Managed-mode clean shutdown (`B1-C5`, `B1A-R8`) leaving ZERO orphan `lcn-qt-host`, `lcn-qt-view-host`,
#      or `logosd` processes, and ZERO `subscribe_rc ... failed` log warnings!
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
, lcnCommon
, logosCppGen
, lcnPkg
, logosdPkg
, logosctlPkg
, appPkg
}:

let
  stdenv = common.stdenv;
  arch = stdenv.hostPlatform.parsed.cpu.name;

  # Compile `b1_store_driver` linking the REAL production `LcnCoreRuntime` + `StoreOrder` +
  # `ViewPackageVerifier` + `UninstallOrder` + `DaemonCtlClient` + `LcnCallClient`.
  storeDriver = stdenv.mkDerivation {
    pname = "b1-store-driver";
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
    ''${CMAKE_SOURCE_DIR}/../app/lcn/KeptState.cpp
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

  # Build BOTH valid `b1_probe_app@1.0.0` AND negative-control `b1_evil_app@1.0.0` (signed with the
  # same trusted key, but carrying a non-stub `module-binary` so `logos_package_manager` installs it
  # cleanly and `ViewPackageVerifier` MUST catch & reject it BEFORE any protected write!).
  probeFixture = stdenv.mkDerivation {
    pname = "b1-probe-q5-fixture";
    version = "1.0.0";
    dontUnpack = true;
    dontStrip = true;
    nativeBuildInputs = [
      pkgs.b3sum
      pkgs.python3
      lcnCommon
      logosCppGen
      lcnViewKit
      lcnPkg
    ];
    buildInputs = [ logosSdkCpp ];
    buildPhase = ''
      set -euo pipefail
      mkdir -p work/gen work/qml work/backend_stage/variants/linux-${arch}/lib work/view_stage work/merged_stage work/evil_stage work/repo work/objects
      cp ${src}/tests/b1/e2e_fixture/b1_probe_backend.cddl work/
      cp ${src}/tests/b1/e2e_fixture/B1ProbeBackend.cpp work/
      cp ${src}/tests/b1/e2e_fixture/Main.qml work/qml/

      lcn-common describe --out:work/gen work/b1_probe_backend.cddl
      logos-cpp-gen render work/gen/b1_probe_backend.lcnbd --out:work/gen

      # [B1A-R9] Actually compile `B1ProbeBackend.cpp` + generated module entry into `libb1_probe_backend.so`!
      $CXX -std=c++20 -O2 -shared -fPIC -fvisibility=hidden -fvisibility-inlines-hidden \
        -Iwork/gen -I"${logosSdkCpp}/include" \
        work/gen/b1_probe_backend_module.cpp \
        work/B1ProbeBackend.cpp \
        -Wl,--version-script=work/gen/b1_probe_backend.map \
        -lpthread \
        -o work/backend_stage/variants/linux-${arch}/lib/libb1_probe_backend.so

      python3 - work/gen/b1_probe_backend.lcnbd work/gen work/backend_stage/manifest.edn <<'PY'
import os, sys
d = open(sys.argv[1], "rb").read()
out_dir = sys.argv[2]
backend_edn = sys.argv[3]
def dec(p=0):
    b = d[p]; p += 1; m, a = b >> 5, b & 31
    def ru(a, p):
        if a < 24: return a, p
        if a == 24: return d[p], p + 1
        if a == 25: return int.from_bytes(d[p:p+2], 'big'), p + 2
        if a == 26: return int.from_bytes(d[p:p+4], 'big'), p + 4
        return int.from_bytes(d[p:p+8], 'big'), p + 8
    if m == 0: return ru(a, p)
    if m == 1: v, p = ru(a, p); return -1 - v, p
    if m == 2: n, p = ru(a, p); return d[p:p+n], p + n
    if m == 3: n, p = ru(a, p); return d[p:p+n].decode('utf-8'), p + n
    if m == 4:
        n, p = ru(a, p); arr = []
        for _ in range(n): v, p = dec(p); arr.append(v)
        return arr, p
    if m == 5:
        n, p = ru(a, p); mp = {}
        for _ in range(n): k, p = dec(p); v, p = dec(p); mp[k] = v
        return mp, p
    return (False if a == 20 else True if a == 21 else None), p
def head(m, n):
    if n < 24: return bytes([(m << 5) | n])
    if n < 256: return bytes([(m << 5) | 24, n])
    if n < 65536: return bytes([(m << 5) | 25]) + n.to_bytes(2, 'big')
    return bytes([(m << 5) | 26]) + n.to_bytes(4, 'big')
def enc(v):
    if isinstance(v, bool): return bytes([0xf5 if v else 0xf4])
    if isinstance(v, int): return head(0, v) if v >= 0 else head(1, -1 - v)
    if isinstance(v, bytes): return head(2, len(v)) + v
    if isinstance(v, str): b = v.encode('utf-8'); return head(3, len(b)) + b
    if isinstance(v, list): return head(4, len(v)) + b"".join(enc(x) for x in v)
    if isinstance(v, dict):
        it = sorted(((enc(k), enc(val)) for k, val in v.items()), key=lambda kv: (len(kv[0]), kv[0]))
        return head(5, len(it)) + b"".join(k + val for k, val in it)
    raise TypeError(type(v))

desc, _ = dec()
primary = next(doc for doc in desc["documents"] if doc.get("place") == "primary")
root_hex = primary["root"].hex()
open(os.path.join(out_dir, "b1_probe_backend.root"), "w").write(root_hex + "\n")
schema_resp = {"schema": primary["source"], "interface_schemas": [], "supporting_schemas": []}
open(os.path.join(out_dir, "b1_probe_backend.schema.cbor"), "wb").write(enc(schema_resp))
commitment = {
    "commitment_model": "logos.commitment-model.2026-10",
    "hash_profile": "logos.hash-profile.2026-08.choice-index",
    "hash_suite": "logos.hash-suite.blake3-256",
    "schema_root": primary["root"],
}
open(os.path.join(out_dir, "b1_probe_backend.commitment.hex"), "w").write(enc(commitment).hex() + "\n")

edn = f"""{{
  "package": "b1_probe_app",
  "version": "1.0.0",
  "modules": [
    {{
      "module": "b1_probe_backend",
      "artifact": "b1_probe_backend",
      "primary_contract": {{
        "commitment_model": "logos.commitment-model.2026-10",
        "hash_profile": "logos.hash-profile.2026-08.choice-index",
        "hash_suite": "logos.hash-suite.blake3-256",
        "schema_root": h'{root_hex}'
      }}
    }}
  ],
  "variants": [
    {{
      "id": "linux-${arch}",
      "platform": {{
        "os": "linux",
        "architecture": "${arch}"
      }},
      "artifacts": [
        {{
          "id": "b1_probe_backend",
          "kind": "module-binary",
          "path": "lib/libb1_probe_backend.so"
        }}
      ]
    }}
  ]
}}
"""
open(backend_edn, "w").write(edn)
PY

      cp work/gen/b1_probe_backend.lcnbd work/qml/backend.lcnbd
      cp work/gen/b1_probe_backend.schema.cbor work/qml/backend.schema.cbor
      COMMIT_HEX=$(tr -d '\r\n' < work/gen/b1_probe_backend.commitment.hex)

      # 1. Valid 2-module Q5 package `b1_probe_app@1.0.0` (`b1_probe_backend` + `b1_probe_view`
      #    merged via `lcn-view-kit merge-manifest`, `B1A-R9`)!
      lcn-pkg manifest build work/backend_stage/manifest.edn \
        --variants:work/backend_stage/variants \
        --out:work/backend_stage/manifest.cbor
      lcn-view-kit stage \
        --package b1_probe_app \
        --version 1.0.0 \
        --module b1_probe_view \
        --qml-dir work/qml \
        --entry Main.qml \
        --title "B1 Probe View" \
        --stub-format 1 \
        --platform linux-${arch} \
        --schema-cddl "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
        --requires "$COMMIT_HEX=single" \
        --out work/view_stage
      lcn-view-kit merge-manifest \
        --backend-stage work/backend_stage \
        --view-stage work/view_stage \
        --out work/merged_stage
      lcn-pkg manifest build work/merged_stage/manifest.edn \
        --variants:work/merged_stage/variants \
        --out:work/merged_stage/manifest.cbor

      # 2. Negative-control Q5 package `b1_evil_app@1.0.0` (valid signature, but stub replaced with
      #    an unauthorized native payload so `ViewPackageVerifier` MUST reject via `liblcn_stubcheck`!)
      lcn-view-kit stage \
        --package b1_evil_app \
        --version 1.0.0 \
        --module b1_evil_view \
        --qml-dir work/qml \
        --entry Main.qml \
        --title "B1 Evil View" \
        --stub-format 1 \
        --schema-cddl "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
        --requires "$COMMIT_HEX=single" \
        --out work/evil_stage
      # Tamper the stub binary in every variant BEFORE `lcn-pkg manifest build` so PM's signature
      # check passes, leaving `ViewPackageVerifier`'s `liblcn_stubcheck` gate as the exact defense!
      for stub in work/evil_stage/variants/*/lib/libb1_evil_view.view.*; do
        printf 'EVIL-NATIVE-PAYLOAD' >> "$stub"
      done
      lcn-pkg manifest build work/evil_stage/manifest.edn \
        --variants:work/evil_stage/variants \
        --out:work/evil_stage/manifest.cbor

      # Sign both with one ephemeral SLH-DSA-SHA2-192s key and sync into one local-store catalog.
      lcn-pkg keygen --out:work/test.key > work/keygen.out
      grep -oE '[0-9a-fA-F]{96}' work/keygen.out | head -n 1 | tr 'A-F' 'a-f' > work/pubkey.hex
      test -s work/pubkey.hex || { echo "FAIL: could not extract 96-hex pubkey"; cat work/keygen.out; exit 1; }

      lcn-pkg sign work/merged_stage/manifest.cbor --kid:b1-probe-key --key:work/test.key --out:work/merged_stage/manifest.cose
      lcn-pkg lgx pack --manifest:work/merged_stage/manifest.cbor --cose:work/merged_stage/manifest.cose \
        --variants:work/merged_stage/variants --out:work/repo/b1_probe_app.lgx

      lcn-pkg sign work/evil_stage/manifest.cbor --kid:b1-probe-key --key:work/test.key --out:work/evil_stage/manifest.cose
      lcn-pkg lgx pack --manifest:work/evil_stage/manifest.cbor --cose:work/evil_stage/manifest.cose \
        --variants:work/evil_stage/variants --out:work/repo/b1_evil_app.lgx

      lcn-pkg repo-sync \
        --dir:work/repo \
        --storage:local \
        --sequence:2 \
        --objects-dir:work/objects \
        --out:work/catalog.cbor
      b3sum --no-names work/catalog.cbor > work/catalog.hex
    '';
    installPhase = ''
      mkdir -p "$out/objects"
      cp -R work/objects/. "$out/objects/"
      cp work/catalog.cbor work/catalog.hex work/pubkey.hex "$out/"
    '';
  };
in
pkgs.runCommand "logos-basecamp-b1-e2e-test" {
  passthru = { inherit storeDriver; };
  nativeBuildInputs = [
    pkgs.bash
    pkgs.b3sum
    pkgs.coreutils
    pkgs.gnugrep
    pkgs.procps
    pkgs.python3
  ];
} ''
  set -euo pipefail

  WORK="$TMPDIR/b1-e2e"
  BUNDLE="$WORK/app"
  SESS="$WORK/sess"
  USER_DIR="$WORK/user"
  mkdir -p "$USER_DIR"

  # [B1A-R2] Copy the REAL cut-over `app` package layout verbatim (no synthetic `$BUNDLE/bin/logos-module-host`!),
  # so files are owned by the Nix builder UID inside the Linux user-namespace sandbox.
  cp -a "${appPkg}" "$BUNDLE"
  chmod -R u+w "$BUNDLE"

  # Assert the real layout has `libexec/logos-core/logos-module-host`, `plugins/main_ui/main_ui.so`,
  # and `qt_view_config.configuration-declaration.cbor`, and does NOT have `bin/logos-module-host`.
  test -x "$BUNDLE/libexec/logos-core/logos-module-host"
  test ! -e "$BUNDLE/bin/logos-module-host"
  test -f "$BUNDLE/plugins/main_ui/main_ui.so"
  test -f "$BUNDLE/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor"

  # [B1A-R5] Do NOT set QT_PLUGIN_PATH, QT_QPA_PLATFORMTHEME, LCN_QT_QML_DIR, or LCN_QT_PLUGINS_DIR!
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
      echo "--- DIAGNOSTIC: session logs ---"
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

  find_pid_by_exe() {
    local want
    want=$(readlink -f "$1")
    for p in /proc/[0-9]*; do
      exe=$(readlink -f "$p/exe" 2>/dev/null || true)
      if [ "$exe" = "$want" ]; then
        basename "$p"
        return 0
      fi
    done
    return 1
  }

  echo "== Stage 1: Real app cold-start with §7.1 CLI flags + zero plugin-hijack env vars =="
  "$BUNDLE/bin/LogosBasecamp" \
    --session-dir "$SESS" \
    --user-dir "$USER_DIR" \
    --node-mode managed \
    --development-trust \
    --intents-attention immediate \
    --width 1280 \
    --height 800 \
    --timeout-ms 30000 \
    --uri "basecamp://"

  echo "Launcher exited 0!"

  echo "== Stage 2: Verify real main_ui.so loaded in lcn-qt-host + ZERO subscribe_rc errors (B1A-R1, B1A-R3) =="
  STATUS_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" module status basecamp_shell --instance shell)
  echo "shell status: $STATUS_OUT"
  grep -qi "ready" <<< "$STATUS_OUT"

  WW_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" call basecamp_shell --instance shell --contract "$LINK_ROOT" wait_window timeout_ms=5000)
  echo "wait_window: $WW_OUT"
  grep -qi "true" <<< "$WW_OUT"

  QT_HOST_PID=$(find_pid_by_exe "$BUNDLE/bin/lcn-qt-host" || true)
  test -n "$QT_HOST_PID" || { echo "FAIL: lcn-qt-host not running!"; ps -ef || true; exit 1; }
  echo "Verified live lcn-qt-host PID=$QT_HOST_PID"

  # [B1A-R1] Prove REAL `plugins/main_ui/main_ui.so` is loaded in `lcn-qt-host`!
  if ! grep -q "plugins/main_ui/main_ui.so" "/proc/$QT_HOST_PID/maps"; then
    echo "FAIL (B1A-R1): plugins/main_ui/main_ui.so is NOT mapped in lcn-qt-host!"
    grep "main_ui\|basecamp_shell" "/proc/$QT_HOST_PID/maps" || true
    exit 1
  fi
  echo "Verified live plugins/main_ui/main_ui.so mapped in lcn-qt-host!"

  # [B1A-R3] Assert ZERO `subscribe_rc ... failed` warnings in session logs! First the line that the shell
  # always writes beside them: without it the search below sees nothing.
  for _ in $(seq 1 50); do
    grep -rq "basecamp_shell: subscribed to" "$SESS/logs/" && break
    sleep 0.2
  done
  grep -r "basecamp_shell: subscribed to 3 of 3 Runtime Control events" "$SESS/logs/" || {
    echo "FAIL (B1A-R3): the shell's messages are not in the session's logs, or an event is not subscribed!"
    grep -r "basecamp_shell:" "$SESS/logs/" || true
    exit 1
  }
  if grep -riE "subscribe_rc.*failed" "$SESS/logs/" >/dev/null 2>&1; then
    echo "FAIL (B1A-R3): subscribe_rc failure logged!"
    grep -riE "subscribe_rc.*failed" "$SESS/logs/"
    exit 1
  fi
  echo "Verified ZERO subscribe_rc failure warnings!"

  echo "== Stage 3: Live basecamp:// link admission (B1A-R4) & NC-B1-4 CA isolation =="
  # Invalid URL MUST be rejected (accepted: false)
  BAD_LINK_OUT=$(printf 'basecamp://bad/../../evil' | "$BUNDLE/bin/logosctl" --session-dir "$SESS" call basecamp_shell --instance shell --contract "$LINK_ROOT" open_link url=@-)
  echo "bad open_link: $BAD_LINK_OUT"
  grep -qi "false" <<< "$BAD_LINK_OUT"

  # Unregistered / non-"web" external intent MUST be rejected (accepted: false, NOT silently dropped as true!)
  EVIL_INTENT_OUT=$(printf 'basecamp://intent/evil.unregistered?p=e30' | "$BUNDLE/bin/logosctl" --session-dir "$SESS" call basecamp_shell --instance shell --contract "$LINK_ROOT" open_link url=@-)
  echo "non-web intent open_link: $EVIL_INTENT_OUT"
  grep -qi "false" <<< "$EVIL_INTENT_OUT"

  # Raise-only link MUST be accepted
  RAISE_OUT=$(printf 'basecamp://' | "$BUNDLE/bin/logosctl" --session-dir "$SESS" call basecamp_shell --instance shell --contract "$LINK_ROOT" open_link url=@-)
  echo "raise open_link: $RAISE_OUT"
  grep -qi "true" <<< "$RAISE_OUT"

  # Live NC-B1-4: lcn_call calling consent_prompt.prompt_secret MUST be DENIED!
  set +e
  DENY_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" call basecamp_shell --instance shell --contract "$CONSENT_ROOT" prompt_secret purpose=unlock message=hello 2>&1)
  DENY_RC=$?
  set -e
  echo "lcn_call -> consent_prompt rc=$DENY_RC out=$DENY_OUT"
  if [ "$DENY_RC" -eq 0 ]; then
    echo "FAIL (NC-B1-4): lcn_call was allowed to call consent_prompt.prompt_secret!"
    exit 1
  fi
  grep -qiE "NOT_AUTHORISED|not authorised|unauthorized|refused" <<< "$DENY_OUT"

  echo "== Stage 4: Live Production LcnCoreRuntime::runApprovedInstall (ViewPackageVerifier + D1) & Uninstall (B1A-R1) =="
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop --wait
  for _ in $(seq 1 20); do
    if ! pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1; then break; fi
    sleep 0.25
  done
  assert_no_host_crash "the first stop"
  PUBKEY_HEX=$(tr -d '\r\n' < "${probeFixture}/pubkey.hex")
  CAT_HEX=$(tr -d '\r\n' < "${probeFixture}/catalog.hex")
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" trust anchor add \
    --kid b1-probe-key --key "$PUBKEY_HEX" --development b1_probe_app b1_evil_app
  cp -L "${probeFixture}/objects/"* "$SESS/state/local-store/"
  chmod 0600 "$SESS/state/local-store/"*

  # Relaunch warm session via real `bin/LogosBasecamp`
  "$BUNDLE/bin/LogosBasecamp" --session-dir "$SESS" --user-dir "$USER_DIR" --development-trust --timeout-ms 30000
  QT_HOST_PID=$(find_pid_by_exe "$BUNDLE/bin/lcn-qt-host" || true)
  test -n "$QT_HOST_PID" || { echo "FAIL: lcn-qt-host not running after relaunch!"; exit 1; }

  "$BUNDLE/bin/logosctl" --session-dir "$SESS" reload-package-catalog \
    --storage local --object "hex:$CAT_HEX" --digest "$CAT_HEX"

  # 4a. Negative pre-write verification: tampered `b1_evil_app@1.0.0` MUST be rejected BEFORE any
  #     pin / create / D1 configure-install, and undone cleanly!
  "${storeDriver}/bin/b1_store_driver" \
    install-expect-reject "$SESS" "$DECL_CBOR" b1_evil_app 1.0.0 b1-evil-req
  EVIL_CFG=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module install-config b1_evil_view)
  python3 - "$EVIL_CFG" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["result"]["entries"] == [], f"evil view leaked install-config: {doc}"
print("Verified ZERO D1 install-config written for rejected b1_evil_app!")
PY

  # 4a2. An install that fails after a create takes back all that it made, so that the next one, and 4b's,
  #      goes through: nothing of it is left that would count as "set up already".
  for place in second-create configure grants; do
    "${storeDriver}/bin/b1_store_driver" \
      install-expect-taken-back "$SESS" "$DECL_CBOR" b1_probe_app 1.0.0 "b1-cut-$place" "$place"
    CUT_CFG=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module install-config b1_probe_view)
    python3 -c 'import json, sys; e = json.loads(sys.argv[1])["result"]["entries"]; assert e == [], e' "$CUT_CFG"
  done

  # 4b. Positive production install: valid 2-module `b1_probe_app@1.0.0` (`b1_probe_backend` +
  #     `b1_probe_view`) runs real `ViewPackageVerifier` -> `setPackagePin(placement="sandbox")` ->
  #     `create_module` on BOTH modules -> D1 `configureModuleInstall` on `b1_probe_view` ->
  #     Option A2 `grant-provider-access` (`b1_probe_view -> b1_probe_backend`)!
  INST_OUT=$("${storeDriver}/bin/b1_store_driver" \
    install-expect-ok "$SESS" "$DECL_CBOR" b1_probe_app 1.0.0 b1-probe-req)
  echo "$INST_OUT"
  BACK_INST=$(sed -nE 's/.*b1_probe_backend=([^ ]+).*/\1/p' <<< "$INST_OUT")
  VIEW_INST=$(sed -nE 's/.*b1_probe_view=([^ ]+).*/\1/p' <<< "$INST_OUT")
  test -n "$BACK_INST" || { echo "FAIL (B1A-R9): b1_probe_backend was not created!"; exit 1; }
  test -n "$VIEW_INST" || { echo "FAIL (B1A-R9): b1_probe_view was not created!"; exit 1; }
  echo "Verified 2-module StoreOrder created BOTH b1_probe_backend=$BACK_INST and b1_probe_view=$VIEW_INST!"

  # Verify D1 `install-config` invariants (`B1-C1`)
  INSPECT_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module install-config b1_probe_view)
  echo "install-config: $INSPECT_OUT"
  python3 - "$INSPECT_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
entries = doc["result"]["entries"]
assert len(entries) == 1, entries
e = entries[0]
assert e["host_program"] == "qt-view-host", e
chans = e["host_channels"]
assert len(chans) == 1 and chans[0]["name"] == "surface", chans
assert chans[0]["target_module"] == "basecamp_shell", chans
assert "target_instance" not in chans[0] or chans[0]["target_instance"] is None, chans
assert chans[0]["require_display"] is True, chans
print("Verified B1-C1 install-config invariants via live production LcnCoreRuntime!")
PY

  # Verify B1A-R11 companion modules (`intents`, `https_fetch`) are wired in the live session!
  LIVE_MODS=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module list)
  python3 - "$LIVE_MODS" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
by_inst = {m["instance"]: m for m in doc["result"]["modules"]}
assert "intents" in by_inst and by_inst["intents"]["state"] == "ready", by_inst.get("intents")
assert "https_fetch" in by_inst, list(by_inst.keys())
PY
  # `https_fetch` starts with the session: nothing starts it at its first use.
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait https_fetch_module --instance https_fetch --state ready
  echo "Verified B1A-R11 companions: intents and https_fetch are ready in the live session!"

  # 4c. [B1A-R10, B1A-R9] Open `b1_probe_app` THROUGH THE SHELL via `basecamp://app/b1_probe_app`
  #     (proving PackageCoordinator Q5 discovery -> LinkRequestCoordinator -> MainUIBackend ->
  #     PluginLoader -> FormASurfaceHost starts BOTH `b1_probe_backend` and `b1_probe_view`!),
  #     verify sandbox confinement + zero QtWidgets, AND prove `Main.qml`'s
  #     `Backend.call("ping", { echo: "form-a" })` succeeded end-to-end over S1!
  OPEN_APP_OUT=$(printf 'basecamp://app/b1_probe_app' | \
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call basecamp_shell open_link \
      --instance shell --contract "$LINK_ROOT" url=@-)
  echo "open_link basecamp://app/b1_probe_app -> $OPEN_APP_OUT"
  python3 - "$OPEN_APP_OUT" <<'PY'
import json, sys
doc = json.loads(sys.argv[1])
assert doc["status"] == "ok" and doc["result"]["accepted"] is True, doc
print("Verified shell accepted basecamp://app/b1_probe_app via PackageCoordinator Q5 discovery!")
PY

  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait b1_probe_backend --instance "$BACK_INST" --state ready
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" --timeout 30s module wait b1_probe_view --instance "$VIEW_INST" --state ready

  VIEW_HOST_PID=$(find_pid_by_exe "$BUNDLE/bin/lcn-qt-view-host" || true)
  test -n "$VIEW_HOST_PID" || { echo "FAIL: lcn-qt-view-host not running!"; exit 1; }
  echo "Verified live sandboxed lcn-qt-view-host PID=$VIEW_HOST_PID"
  grep -Eq '^NoNewPrivs:[[:space:]]*1$' "/proc/$VIEW_HOST_PID/status"
  grep -Eq '^Seccomp:[[:space:]]*2$' "/proc/$VIEW_HOST_PID/status"
  if grep -q 'libQt6Widgets' "/proc/$VIEW_HOST_PID/maps"; then
    echo "FAIL: libQt6Widgets mapped in lcn-qt-view-host!"
    exit 1
  fi
  echo "Verified sandbox confinement (NoNewPrivs=1, Seccomp=2) and ZERO libQt6Widgets in lcn-qt-view-host!"

  # Wait up to 15s for `Main.qml` (`Backend.call("ping", { echo: "form-a" })`) to complete over S1
  # and verify live `b1_probe_backend.stats` reports `pings >= 1` and `last_echo == "form-a"`!
  PING_OK=0
  STATS_OUT=""
  for _ in $(seq 1 30); do
    STATS_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json call b1_probe_backend stats --instance "$BACK_INST" 2>/dev/null || true)
    if python3 - "$STATS_OUT" <<'PY' 2>/dev/null
import json, sys
doc = json.loads(sys.argv[1])
r = doc.get("result", {})
assert doc.get("status") == "ok" and int(r.get("pings", 0)) >= 1 and r.get("last_echo") == "form-a", doc
PY
    then
      echo "Verified live S1 QML->Backend round-trip! b1_probe_backend.stats = $STATS_OUT"
      PING_OK=1
      break
    fi
    sleep 0.5
  done
  if [ "$PING_OK" -ne 1 ]; then
    echo "FAIL (B1A-R9): Main.qml Backend.call('ping', {echo:'form-a'}) did not reach b1_probe_backend!"
    echo "Last stats output: $STATS_OUT"
    tail -n 60 "$SESS/logs/logosd.log" || true
    exit 1
  fi

  # 4d. Live production LIFO uninstall via `LcnCoreRuntime::uninstallPackage` (stops view & backend ->
  #     D1 clear-install -> revoke-auto-grants -> clear-pin -> retire BOTH -> remove-package)!
  "${storeDriver}/bin/b1_store_driver" \
    uninstall-expect-ok "$SESS" "$DECL_CBOR" b1_probe_app 1.0.0
  AFTER_CFG=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module install-config b1_probe_view)
  AFTER_MODS=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module list)
  python3 - "$AFTER_CFG" "$AFTER_MODS" "$BACK_INST" "$VIEW_INST" <<'PY'
import json, sys
cfg = json.loads(sys.argv[1])
mods = json.loads(sys.argv[2])
back_inst, view_inst = sys.argv[3], sys.argv[4]
assert cfg["result"]["entries"] == [], f"install-config left behind after uninstall: {cfg}"
live_insts = {m["instance"] for m in mods["result"]["modules"]}
assert view_inst not in live_insts, f"view instance {view_inst} still present after uninstall!"
assert back_inst not in live_insts, f"backend instance {back_inst} still present after uninstall!"
print("Verified clean LIFO uninstall cleared D1 install-config and retired BOTH view & backend!")
PY
  if kill -0 "$VIEW_HOST_PID" 2>/dev/null; then
    echo "FAIL: lcn-qt-view-host PID=$VIEW_HOST_PID still alive after uninstall!"
    exit 1
  fi

  # Re-verify ZERO subscribe_rc warnings after live module inventory/state events!
  if grep -riE "subscribe_rc.*failed" "$SESS/logs/" >/dev/null 2>&1; then
    echo "FAIL (B1A-R3): subscribe_rc failure logged!"
    grep -riE "subscribe_rc.*failed" "$SESS/logs/"
    exit 1
  fi

  echo "== Stage 5: Managed-mode clean shutdown (B1-C5, B1A-R8) — zero orphan processes =="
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

  echo "=== B1-A LIVE LINUX FORM A E2E TEST: ALL 5 STAGES PASSED! ==="
  mkdir -p "$out"
  echo ok > "$out/result"
''

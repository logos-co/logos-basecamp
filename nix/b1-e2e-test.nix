# Live Linux Form A E2E test for Phase 5 Stage `B1-A` (`G1260`–`G1271`, `B1-C1`–`B1-C6`).
#
# Runs REAL `logosd` (D1) + `logosctl` + `LogosBasecamp` lightweight launcher + `lcn-qt-host` +
# `libbasecamp_shell.so` + `lcn-qt-view-host` + Q5-packaged view & backend fixture (`b1_probe_app`)
# under `QT_QPA_PLATFORM=offscreen`:
#   1. Launcher builds `daemon-config.cbor` (omitting `dc.ui_views`, assigning `basecamp_shell`
#      instance `"shell"` to `qt-host`), starts `logosd --wait-ready`, waits `wait_window`,
#      delivers cold-start `basecamp://app/b1_probe` via `logosctl call ... open_link url=@-`,
#      and exits 0 cleanly!
#   2. `logosctl` verifies `"shell"` is `ready` and `wait_window` + `open_link url=@-` succeed.
#   3. Live `NC-B1-4` CA isolation check: `logosctl call basecamp_shell --instance shell
#      --contract <consent_prompt.root> prompt_secret ...` is DENIED (`NOT_AUTHORISED`)!
#   4. Live `D1` `configure-module-install` / `install-config` / `clear-install` roundtrip using
#      `B1-C1` omitted `target_instance` (`surface:basecamp_shell+display`) + `qt-view-host` +
#      `logos-core-nim.display` on the verified Q5-packaged view (`b1_probe_view`)!
#   5. Managed-mode clean shutdown: `daemon stop` cleanly stops `lcn-qt-host` and `logosd` with
#      ZERO orphan processes!
{ pkgs
, common
, src
, logosSdkCpp
, lcnCommon
, logosCppGen
, lcnPkg
, logosdPkg
, logosctlPkg
, shellModule
, launcherPkg
, qtHostPkg
, lcnViewKit
}:

let
  stdenv = common.stdenv;

  # Build `libb1_probe_backend.so` + its `.lcnbd` / `.root` / `.schema.cbor` + Q5 `b1_probe_view` package!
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
      mkdir -p work/gen work/qml work/view_stage
      cp ${src}/tests/b1/e2e_fixture/b1_probe_backend.cddl work/
      cp ${src}/tests/b1/e2e_fixture/B1ProbeBackend.cpp work/
      cp ${src}/tests/b1/e2e_fixture/Main.qml work/qml/

      lcn-common describe --out:work/gen work/b1_probe_backend.cddl
      logos-cpp-gen render work/gen/b1_probe_backend.lcnbd --out:work/gen

      # Extract primary contract root & schema_response CBOR for `Logos.View 1.0`.
      python3 - work/gen/b1_probe_backend.lcnbd work/gen <<'PY'
import os, sys
d = open(sys.argv[1], "rb").read()
out_dir = sys.argv[2]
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
open(os.path.join(out_dir, "b1_probe_backend.root"), "w").write(primary["root"].hex() + "\n")
schema_resp = {"schema": primary["source"], "interface_schemas": [], "supporting_schemas": []}
open(os.path.join(out_dir, "b1_probe_backend.schema.cbor"), "wb").write(enc(schema_resp))
commitment = {
    "commitment_model": "logos.commitment-model.2026-10",
    "hash_profile": "logos.hash-profile.2026-08.choice-index",
    "hash_suite": "logos.hash-suite.blake3-256",
    "schema_root": primary["root"],
}
open(os.path.join(out_dir, "b1_probe_backend.commitment.hex"), "w").write(enc(commitment).hex() + "\n")
PY

      # Compile `libb1_probe_backend.so`
      c++ -std=c++20 -O2 -fPIC -shared -fvisibility=hidden -fvisibility-inlines-hidden \
        -Iwork/gen -I${logosSdkCpp}/include \
        work/B1ProbeBackend.cpp work/gen/b1_probe_backend_module.cpp \
        -Wl,--version-script=work/gen/b1_probe_backend.map \
        -o work/libb1_probe_backend.so

      # Stage paired view resources (`backend.lcnbd` + `backend.schema.cbor` + `Main.qml`)
      cp work/gen/b1_probe_backend.lcnbd work/qml/backend.lcnbd
      cp work/gen/b1_probe_backend.schema.cbor work/qml/backend.schema.cbor
      COMMIT_HEX=$(tr -d '\r\n' < work/gen/b1_probe_backend.commitment.hex)

      lcn-view-kit stage \
        --package b1_probe_app \
        --version 1.0.0 \
        --module b1_probe_view \
        --qml-dir work/qml \
        --entry Main.qml \
        --title "B1 Probe View" \
        --stub-format 1 \
        --schema-cddl "${lcnViewKit}/share/lcn-view-kit/qt_view_config.cddl" \
        --requires "$COMMIT_HEX=single" \
        --out work/view_stage

      lcn-pkg manifest build work/view_stage/manifest.edn \
        --variants:work/view_stage/variants \
        --out:work/view_stage/manifest.cbor

      # Generate ephemeral SLH-DSA-SHA2-192s signing key, sign manifest, pack .lgx, and repo-sync!
      lcn-pkg keygen --out:work/test.key > work/keygen.out
      grep -oE '[0-9a-fA-F]{96}' work/keygen.out | head -n 1 | tr 'A-F' 'a-f' > work/pubkey.hex
      test -s work/pubkey.hex || { echo "FAIL: could not extract 96-hex pubkey from keygen"; cat work/keygen.out; exit 1; }
      lcn-pkg sign work/view_stage/manifest.cbor \
        --kid:b1-probe-key \
        --key:work/test.key \
        --out:work/view_stage/manifest.cose
      mkdir -p work/repo work/objects
      lcn-pkg lgx pack \
        --manifest:work/view_stage/manifest.cbor \
        --cose:work/view_stage/manifest.cose \
        --variants:work/view_stage/variants \
        --out:work/repo/b1_probe_app.lgx
      lcn-pkg repo-sync \
        --dir:work/repo \
        --storage:local \
        --sequence:2 \
        --objects-dir:work/objects \
        --out:work/catalog.cbor
      b3sum --no-names work/catalog.cbor > work/catalog.hex
    '';
    installPhase = ''
      mkdir -p "$out/lib" "$out/gen" "$out/view_stage" "$out/objects"
      cp work/libb1_probe_backend.so "$out/lib/"
      cp work/gen/b1_probe_backend.{lcnbd,root,schema.cbor,commitment.hex} "$out/gen/"
      cp -R work/view_stage/. "$out/view_stage/"
      cp -R work/objects/. "$out/objects/"
      cp work/catalog.cbor work/catalog.hex work/pubkey.hex "$out/"
    '';
  };
in
pkgs.runCommand "logos-basecamp-b1-e2e-test" {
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
  BUNDLE="$WORK/bundle"
  SESS="$WORK/sess"
  USER_DIR="$WORK/user"
  mkdir -p "$BUNDLE/bin" "$BUNDLE/libexec/lcn-qt-host" "$BUNDLE/lib/logos-core" \
           "$BUNDLE/share/logos-basecamp/contracts" "$USER_DIR"

  # 1. Stage a realistic B1-A Linux bundle directory
  cp -L "${launcherPkg}/bin/LogosBasecamp" "$BUNDLE/bin/LogosBasecamp"
  cp -L "${logosdPkg}/bin/logosd" "$BUNDLE/bin/logosd"
  cp -L "${logosctlPkg}/bin/logosctl" "$BUNDLE/bin/logosctl"
  cp -L "${logosdPkg}/libexec/logos-core/logos-module-host" "$BUNDLE/bin/logos-module-host"
  cp -L "${qtHostPkg}/bin/lcn-qt-host" "$BUNDLE/bin/lcn-qt-host"
  cp -L "${qtHostPkg}/bin/lcn-qt-view-host" "$BUNDLE/bin/lcn-qt-view-host"
  chmod 0755 "$BUNDLE/bin/"*

  cp -L "${qtHostPkg}/libexec/lcn-qt-host/liblcn_qml_adapter.so" "$BUNDLE/libexec/lcn-qt-host/"
  cp -L "${shellModule}/lib/logos-core/libbasecamp_shell.so" "$BUNDLE/lib/logos-core/"
  for lib in liblcn_call.so liblcn_local_store.so liblogos_package_manager.so; do
    if [ -f "${logosdPkg}/lib/logos-core/$lib" ]; then
      cp -L "${logosdPkg}/lib/logos-core/$lib" "$BUNDLE/lib/logos-core/"
    fi
  done
  if [ -d "${logosdPkg}/share/logos-core/lcn_local_store" ]; then
    mkdir -p "$BUNDLE/share/logos-core/lcn_local_store"
    cp -L "${logosdPkg}/share/logos-core/lcn_local_store/"* "$BUNDLE/share/logos-core/lcn_local_store/"
  fi
  cp -L "${shellModule}/share/logos-basecamp/contracts/"* "$BUNDLE/share/logos-basecamp/contracts/"

  printf 'Logos Basecamp\n' > "$BUNDLE/bin/embedder-name.txt"
  python3 "${src}/scripts/write-shell-digest.py" \
    --shell-lib "$BUNDLE/lib/logos-core/libbasecamp_shell.so" \
    --trusted-native-out "$BUNDLE/bin/trusted-native.list" \
    --digest-json-out "$BUNDLE/share/logos-basecamp/shell-digest.json" \
    --link-root "$BUNDLE/share/logos-basecamp/contracts/basecamp_shell_link.root" \
    --consent-root "$BUNDLE/share/logos-basecamp/contracts/consent_prompt.root" \
    --shell-root "$BUNDLE/share/logos-basecamp/contracts/basecamp_shell.root"

  export HOME="$WORK/home"
  mkdir -p "$HOME"
  export QT_QPA_PLATFORM=offscreen
  export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
  export LCN_QT_QML_DIR="${pkgs.qt6.qtdeclarative}/lib/qt-6/qml"
  export LCN_QT_PLUGINS_DIR="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
  export QML_IMPORT_PATH=""
  export QML2_IMPORT_PATH=""

  LINK_ROOT=$(tr -d '\r\n' < "$BUNDLE/share/logos-basecamp/contracts/basecamp_shell_link.root")
  CONSENT_ROOT=$(tr -d '\r\n' < "$BUNDLE/share/logos-basecamp/contracts/consent_prompt.root")

  cleanup() {
    local rc=$?
    if [ "$rc" -ne 0 ]; then
      echo "--- DIAGNOSTIC: session logs ---"
      for f in "$SESS"/logs/*; do
        [ -f "$f" ] && { echo "=== $f ==="; tail -n 80 "$f"; }
      done
      echo "--- DIAGNOSTIC: logosctl daemon config check ---"
      "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon config check 2>&1 || true
    fi
    "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop >/dev/null 2>&1 || true
    sleep 1
    pkill -f "$BUNDLE/bin/" >/dev/null 2>&1 || true
  }
  trap cleanup EXIT

  echo "== Stage 1: Lightweight launcher cold-start + wait_window + basecamp:// link via stdin =="
  "$BUNDLE/bin/LogosBasecamp" \
    --session-dir "$SESS" \
    --user-dir "$USER_DIR" \
    --dev-trust \
    --timeout-ms 30000 \
    "basecamp://app/b1_probe"

  echo "Launcher exited 0!"

  echo "== Stage 2: Verify logosd + lcn-qt-host + basecamp_shell (instance 'shell') are ready =="
  STATUS_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" module status basecamp_shell --instance shell)
  echo "shell status: $STATUS_OUT"
  grep -qi "ready" <<< "$STATUS_OUT"

  WW_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" call basecamp_shell --instance shell --contract "$LINK_ROOT" wait_window timeout_ms=5000)
  echo "wait_window: $WW_OUT"
  grep -qi "true" <<< "$WW_OUT"

  LINK_OUT=$(printf 'basecamp://app/b1_probe' | "$BUNDLE/bin/logosctl" --session-dir "$SESS" call basecamp_shell --instance shell --contract "$LINK_ROOT" open_link url=@-)
  echo "open_link: $LINK_OUT"
  grep -qi "true" <<< "$LINK_OUT"

  # Verify lcn-qt-host process is actually running from our bundle (check /proc/<pid>/exe)!
  QT_HOST_PID=""
  for p in /proc/[0-9]*; do
    exe=$(readlink -f "$p/exe" 2>/dev/null || true)
    if [ "$exe" = "$(readlink -f "$BUNDLE/bin/lcn-qt-host")" ]; then
      QT_HOST_PID=$(basename "$p")
      break
    fi
  done
  if [ -z "$QT_HOST_PID" ]; then
    echo "FAIL: lcn-qt-host not running!"
    ps -ef || true
    exit 1
  fi
  echo "Verified live lcn-qt-host PID=$QT_HOST_PID"

  echo "== Stage 3: Live NC-B1-4 — lcn_call calling consent_prompt.prompt_secret MUST be DENIED =="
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

  echo "== Stage 4: Live Q5 package install + D1 configure-install + sandboxed lcn-qt-view-host + clear-install =="
  # Add the probe fixture's SLH-DSA-SHA2-192s signing anchor offline (and verify LogosBasecamp
  # relaunch preserves the existing initialized session cleanly!).
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop --wait
  for _ in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
    if ! pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1; then break; fi
    sleep 0.25
  done
  PUBKEY_HEX=$(tr -d '\r\n' < "${probeFixture}/pubkey.hex")
  CAT_HEX=$(tr -d '\r\n' < "${probeFixture}/catalog.hex")
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" trust anchor add \
    --kid b1-probe-key --key "$PUBKEY_HEX" --development b1_probe_app
  cp -L "${probeFixture}/objects/"* "$SESS/state/local-store/"
  chmod 0600 "$SESS/state/local-store/"*

  # Relaunch via LogosBasecamp (warm existing session — must NOT clobber daemon-config or trust!)
  "$BUNDLE/bin/LogosBasecamp" --session-dir "$SESS" --user-dir "$USER_DIR" --dev-trust --timeout-ms 30000

  # Refresh live lcn-qt-host PID after relaunch
  QT_HOST_PID=""
  for p in /proc/[0-9]*; do
    exe=$(readlink -f "$p/exe" 2>/dev/null || true)
    if [ "$exe" = "$(readlink -f "$BUNDLE/bin/lcn-qt-host")" ]; then
      QT_HOST_PID=$(basename "$p")
      break
    fi
  done
  test -n "$QT_HOST_PID" || { echo "FAIL: lcn-qt-host not running after relaunch!"; exit 1; }

  "$BUNDLE/bin/logosctl" --session-dir "$SESS" reload-package-catalog \
    --storage local --object "hex:$CAT_HEX" --digest "$CAT_HEX"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" package install b1_probe_app 1.0.0

  CREATE_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module create b1_probe_view \
    --package b1_probe_app@1.0.0 --placement sandbox --request-key b1-e2e-view)
  echo "module create: $CREATE_OUT"
  VIEW_INST=$(python3 -c 'import json,sys; print(json.loads(sys.argv[1])["result"]["instance"])' "$CREATE_OUT")
  test -n "$VIEW_INST"
  echo "Created sandboxed view instance: $VIEW_INST"

  # Verify B1-C1: `surface:basecamp_shell+display` sets target_module="basecamp_shell", target_instance omitted!
  CFG_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module configure-install b1_probe_view \
    --instance "$VIEW_INST" \
    --host-program qt-view-host \
    --resource-subdir b1_probe_view \
    --resource-config-field resource_folder \
    --host-channel surface:basecamp_shell+display \
    --permission logos-core-nim.display)
  echo "configure-install: $CFG_OUT"
  grep -q '"channels_set":1' <<< "$CFG_OUT" || grep -q '"channels_set": 1' <<< "$CFG_OUT"
  grep -q '"permissions_applied":true' <<< "$CFG_OUT" || grep -q '"permissions_applied": true' <<< "$CFG_OUT"

  INSPECT_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module install-config b1_probe_view)
  echo "install-config: $INSPECT_OUT"
  python3 - "$INSPECT_OUT" << 'PY'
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
print("Verified B1-C1 install-config invariants (qt-view-host, surface -> basecamp_shell, omitted target_instance, require_display=true)!")
PY

  # Start sandboxed Q5 view in `lcn-qt-view-host` (connected over C2 `"surface"` channel to `basecamp_shell`!)
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module start b1_probe_view --instance "$VIEW_INST"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module wait b1_probe_view --instance "$VIEW_INST" --state ready

  VIEW_HOST_PID=""
  for p in /proc/[0-9]*; do
    exe=$(readlink -f "$p/exe" 2>/dev/null || true)
    if [ "$exe" = "$(readlink -f "$BUNDLE/bin/lcn-qt-view-host")" ]; then
      VIEW_HOST_PID=$(basename "$p")
      break
    fi
  done
  test -n "$VIEW_HOST_PID" || { echo "FAIL: lcn-qt-view-host not running!"; exit 1; }
  echo "Verified live sandboxed lcn-qt-view-host PID=$VIEW_HOST_PID"
  grep -E '^(NoNewPrivs|Seccomp):' "/proc/$VIEW_HOST_PID/status"
  grep -Eq '^NoNewPrivs:[[:space:]]*1$' "/proc/$VIEW_HOST_PID/status"
  grep -Eq '^Seccomp:[[:space:]]*2$' "/proc/$VIEW_HOST_PID/status"
  if grep -q 'libQt6Widgets' "/proc/$VIEW_HOST_PID/maps"; then
    echo "FAIL: libQt6Widgets mapped in lcn-qt-view-host!"
    exit 1
  fi
  echo "Verified sandbox confinement (NoNewPrivs=1, Seccomp=2) and ZERO libQt6Widgets in lcn-qt-view-host!"

  # Stop view and verify D1 reverse clear-install!
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module stop b1_probe_view --instance "$VIEW_INST"
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" module wait b1_probe_view --instance "$VIEW_INST" --state unloaded
  CLEAR_OUT=$("$BUNDLE/bin/logosctl" --session-dir "$SESS" --json module clear-install b1_probe_view --instance "$VIEW_INST")
  echo "clear-install: $CLEAR_OUT"
  grep -qiE '"status":"ok"|"status": "ok"|cleared' <<< "$CLEAR_OUT"

  echo "== Stage 5: Managed-mode clean shutdown (B1-C5) — zero orphan processes =="
  "$BUNDLE/bin/logosctl" --session-dir "$SESS" daemon stop
  for i in 1 2 3 4 5 6 7 8 9 10; do
    if ! kill -0 "$QT_HOST_PID" 2>/dev/null && \
       ! pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1; then
      break
    fi
    sleep 0.5
  done
  if kill -0 "$QT_HOST_PID" 2>/dev/null || pgrep -f "$BUNDLE/bin/logosd" >/dev/null 2>&1; then
    echo "FAIL: orphan daemon/host processes left after shutdown!"
    ps -ef || true
    exit 1
  fi

  echo "=== B1-A LIVE LINUX FORM A E2E TEST: ALL 5 STAGES PASSED! ==="
  mkdir -p "$out"
  echo ok > "$out/result"
''

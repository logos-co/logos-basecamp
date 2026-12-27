# [B2 Wave 3, B2-C4] Stages a built-in Q5 multi-module app (`package_manager_ui`, `app_manager_ui`) directly from its
# `app-lgx` build: backend library + config decl in `lib/logos-core/`, untouched format-1 view stub + `<view>/` Q5 folder
# in `share/logos-basecamp/builtins/<appId>/`, verified by `lcn-viewstub digest` & `logos-qml-check`.
#
# `variant`: the id that the package has it under. `stubPlatform`: the same system as `lcn-viewstub` calls it. `pkgs`,
# `lcnQtHost` and `lcnViewKit` are of the system that builds.
{ pkgs, lcnQtHost, lcnViewKit, variant, stubPlatform }:
appId: pkgName: backendName: viewName: appQ5Pkg:
pkgs.runCommand "q5-builtin-${appId}" {
  nativeBuildInputs = [ pkgs.b3sum pkgs.python3 lcnQtHost lcnViewKit ];
} ''
  set -euo pipefail
  python3 - "${appQ5Pkg}" "${appId}" "${pkgName}" "${backendName}" "${viewName}" "$out" "${variant}" <<'PY'
import json, os, shutil, sys
drv, app_id, pkg_name, backend, view, out, variant = sys.argv[1:8]
def dec(d, p=0):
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
        for _ in range(n): v, p = dec(d, p); arr.append(v)
        return arr, p
    if m == 5:
        n, p = ru(a, p); mp = {}
        for _ in range(n): k, p = dec(d, p); v, p = dec(d, p); mp[k] = v
        return mp, p
    return (False if a == 20 else True if a == 21 else None), p

m, _ = dec(open(os.path.join(drv, "staged/manifest.cbor"), "rb").read())
v0 = next((v for v in m["variants"] if v["id"] == variant), None)
if v0 is None:
    sys.exit(f"{app_id}: no variant {variant} in {[v['id'] for v in m['variants']]}")
vdir = os.path.join(drv, "staged/variants", v0["id"])
libdst = os.path.join(out, "lib/logos-core")
bdir = os.path.join(out, "share/logos-basecamp/builtins", app_id)
os.makedirs(libdst, exist_ok=True)
os.makedirs(bdir, exist_ok=True)

backend_lib = None
stub_file = None
stub_hash = None
for art in v0["artifacts"]:
    if art["kind"] != "module-binary":
        continue
    src_f = os.path.join(vdir, art["path"])
    if art["id"] == backend:
        backend_lib = os.path.basename(art["path"])
        shutil.copy2(src_f, os.path.join(libdst, backend_lib))
    elif art["id"] == view:
        stub_file = os.path.basename(art["path"])
        stub_hash = art["hash"].hex()
        shutil.copy2(src_f, os.path.join(bdir, stub_file))

if not backend_lib:
    sys.exit(f"{app_id}: missing backend module-binary {backend}")
if not stub_file:
    sys.exit(f"{app_id}: missing view stub module-binary {view}")

view_src = os.path.join(vdir, view)
if not os.path.isdir(view_src):
    sys.exit(f"{app_id}: missing Q5 view directory {view_src}")
shutil.copytree(view_src, os.path.join(bdir, view), symlinks=True)

with open(os.path.join(bdir, "builtin.json"), "w", encoding="utf-8") as f:
    json.dump({
        "app": app_id,
        "package": pkg_name,
        "backend": backend,
        "view": view,
        "stub": stub_file,
        "stub_digest": stub_hash,
    }, f, indent=2, sort_keys=True)
    f.write("\n")
PY
  ${pkgs.lib.optionalString (appQ5Pkg ? configDeclaration && appQ5Pkg.configDeclaration != null) ''
    cp -L "${appQ5Pkg.configDeclaration}/share/logos-core/configuration-declaration.cbor" \
      "$out/lib/logos-core/${backendName}.configuration-declaration.cbor"
  ''}
  # Verify untouched format-1 stub digest (`STUB-FORMAT.md` §6.1) + QML security check!
  STUB_PATH=$(ls "$out/share/logos-basecamp/builtins/${appId}/lib${viewName}.view."*)
  ACTUAL_DIGEST=$(b3sum --no-names "$STUB_PATH")
  EXPECT_DIGEST=$(lcn-viewstub digest --format 1 --platform "${stubPlatform}" "${viewName}")
  [ "$ACTUAL_DIGEST" = "$EXPECT_DIGEST" ] || {
    echo "FATAL: ${viewName} stub digest mismatch: $ACTUAL_DIGEST != $EXPECT_DIGEST" >&2
    exit 1
  }
  logos-qml-check --view-dir "$out/share/logos-basecamp/builtins/${appId}/${viewName}"
''

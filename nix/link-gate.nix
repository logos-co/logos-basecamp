# The duplicate-library link gate.
#
# Ensures that whenever a shared library name is staged both in `lib/` and beside
# a plugin/module directory, both copies satisfy every import of sibling consumers
# (preventing macOS `@rpath` vs Linux `$ORIGIN` silent skew).
#
# Also checks that zero legacy `liblogos_core` / `liblogos_protocol` / `liblgx`
# libraries exist anywhere in the bundle.
{ pkgs, bundlePkg, negativeControl ? false }:

let
  isDarwin = pkgs.stdenv.isDarwin;
  tp = pkgs.stdenv.cc.targetPrefix;
  ext = if isDarwin then "dylib" else "so";
  fmt = if isDarwin then "macho" else "elf";
in
pkgs.runCommand "logos-basecamp-link-gate${pkgs.lib.optionalString negativeControl "-negative"}" {
  nativeBuildInputs = [ pkgs.coreutils pkgs.findutils pkgs.python3 pkgs.stdenv.cc.bintools ];
} ''
  set -uo pipefail

  ROOT=$TMPDIR/bundle
  mkdir -p "$ROOT"
  cp -R ${bundlePkg}/. "$ROOT"/ 2>/dev/null || true
  chmod -R u+w "$ROOT"

  # Fail if any legacy library leaked into the bundle.
  for bad in liblogos_core liblogos_protocol liblogos_qt_host liblgx; do
    if find -L "$ROOT" -name "$bad.${ext}*" | grep -q .; then
      echo "LINK GATE FAIL: legacy library $bad.${ext} found in bundle!" >&2
      exit 1
    fi
  done

  ${pkgs.lib.optionalString negativeControl ''
    # Plant a genuine duplicate-library skew: locate a real (consumer, dep) pair
    # in lib/ where consumer imports >=1 symbol defined by dep, plus a distinct
    # third library `other`. Copy consumer + dep into plugins/negative_control/
    # and overwrite lib/<dep> with `other`, so lib/<dep> satisfies none of the
    # symbols consumer expects from beside-copy <dep>.
    python3 - "$ROOT" "${tp}nm" "${fmt}" <<'PLANT_PY'
import os, shutil, subprocess, sys
root, nm, fmt = sys.argv[1], sys.argv[2], sys.argv[3]
macho = fmt == "macho"
suffix = ".dylib" if macho else ".so"
libdir = os.path.join(root, "lib")
def syms(path, which):
    args = (["-gU"] if which == "defined" else ["-u"]) if macho else ["-D", "--" + which + "-only"]
    out = subprocess.run([nm] + args + [path], capture_output=True, text=True).stdout
    return {line.split()[-1] for line in out.splitlines() if line.strip()}
libfiles = sorted(
    os.path.join(libdir, n) for n in os.listdir(libdir)
    if not os.path.islink(os.path.join(libdir, n)) and (n.endswith(suffix) or (suffix + ".") in n)
)
chosen = None
for c in libfiles:
    u = syms(c, "undefined")
    for d in libfiles:
        if d == c:
            continue
        d_def = syms(d, "defined")
        if u & d_def:
            others = [
                o for o in libfiles
                if o != d and o != c and syms(o, "defined") != d_def
            ]
            if others:
                chosen = (c, d, others[0])
                break
    if chosen:
        break
if not chosen:
    sys.exit(f"NEGATIVE CONTROL: could not find a (consumer, dep, other) triple in {libdir}: {libfiles}")
consumer, dep, other = chosen
negdir = os.path.join(root, "plugins", "negative_control")
os.makedirs(negdir, exist_ok=True)
shutil.copy2(consumer, os.path.join(negdir, os.path.basename(consumer)))
shutil.copy2(dep, os.path.join(negdir, os.path.basename(dep)))
shutil.copy2(other, dep)
print(f"NEGATIVE CONTROL: planted skewed lib/{os.path.basename(dep)} (replaced by {os.path.basename(other)}) vs plugins/negative_control/{os.path.basename(dep)} for consumer {os.path.basename(consumer)}; gate MUST reject.")
PLANT_PY
  ''}

  rc=0
  python3 - "$ROOT" "${tp}nm" "${fmt}" <<'PY' || rc=$?
import collections, os, subprocess, sys

root, nm, fmt = sys.argv[1], sys.argv[2], sys.argv[3]
macho = fmt == "macho"
suffix = ".dylib" if macho else ".so"
libdir = os.path.join(root, "lib")

def syms(path, which):
    args = (["-gU"] if which == "defined" else ["-u"]) if macho else ["-D", "--" + which + "-only"]
    out = subprocess.run([nm] + args + [path], capture_output=True, text=True).stdout
    return {line.split()[-1] for line in out.splitlines() if line.strip()}

libs = []
for parent, _, names in os.walk(root):
    for name in names:
        path = os.path.join(parent, name)
        if not os.path.islink(path) and (name.endswith(suffix) or (suffix + ".") in name):
            libs.append(path)

if not libs:
    sys.exit(f"VACUOUS: no shared libraries found under {root}")

staged_in_lib = {os.path.basename(p) for p in libs if os.path.dirname(p) == libdir}
elsewhere = collections.defaultdict(list)
for path in libs:
    base = os.path.basename(path)
    if base in staged_in_lib and os.path.dirname(path) != libdir:
        elsewhere[base].append(path)

failures = 0
examined = 0
for base in sorted(elsewhere):
    in_lib = syms(os.path.join(libdir, base), "defined")
    for sibling in sorted(elsewhere[base]):
        beside = syms(sibling, "defined")
        if beside == in_lib:
            continue
        for consumer in sorted(libs):
            if os.path.dirname(consumer) != os.path.dirname(sibling) or consumer == sibling:
                continue
            wanted = syms(consumer, "undefined")
            from_lib, from_beside = wanted & in_lib, wanted & beside
            examined += 1
            if from_lib != from_beside:
                failures += 1
                print(f"FAIL {os.path.relpath(consumer, root)} vs {base}: lib={len(from_lib)} beside={len(from_beside)}")

print(f"Scanned {len(libs)} shared libraries; duplicates={len(elsewhere)}; examined={examined}; failures={failures}")
sys.exit(1 if failures else 0)
PY

  echo
  ${if negativeControl then ''
    if [ "$rc" -ne 0 ]; then
      echo "NEGATIVE CONTROL: PASS — the gate rejected a planted skew."
      mkdir -p $out; echo ok > $out/result; exit 0
    fi
    echo "NEGATIVE CONTROL: FAIL — the gate ACCEPTED a planted skew."
    exit 1
  '' else ''
    if [ "$rc" -eq 0 ]; then
      echo "LINK GATE: PASS"; mkdir -p $out; echo ok > $out/result; exit 0
    fi
    echo "LINK GATE: FAIL"; exit 1
  ''}
''

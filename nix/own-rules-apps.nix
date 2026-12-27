# The app of the intents test (tests/b1/intents_e2e/probe) for tests/b1/launcher_end/launcher_own_rules_apps.py:
# 1.0.0; 1.1.0 with a contract that has a method more; 1.2.0 with the first contract, signed with another key; 1.3.0 with another
# name for its module and its contract; 1.4.0 with that name for its module, and the first contract.
{ pkgs
, src
, mkLogosAppLgxPackage
, lcnPkg
, intentsClientHeaders
, intentsRoot
}:

let
  probeWith = names: import ./probe-app.nix ({
    inherit pkgs src mkLogosAppLgxPackage intentsClientHeaders intentsRoot;
    packageName = "own-rules-probe";
    title = "Own Rules Probe";
  } // names);
  probe = probeWith { };
in
pkgs.runCommand "own-rules-apps" { nativeBuildInputs = [ lcnPkg ]; } ''
  set -euo pipefail
  mkdir -p repo "$out/objects"
  for key in one two; do
    lcn-pkg keygen --out:$key.key > keygen.out
    grep -oE '[0-9a-fA-F]{96}' keygen.out | head -n 1 | tr 'A-F' 'a-f' > "$out/$key.hex"
    test -s "$out/$key.hex"
  done
  pack() {
    lcn-pkg sign "$3/staged/manifest.cbor" --kid:"$2" --key:"$2.key" --out:manifest.cose
    lcn-pkg lgx pack --manifest:"$3/staged/manifest.cbor" --cose:manifest.cose \
      --variants:"$3/staged/variants" --out:"repo/$1.lgx"
  }
  pack 1.0.0 one ${probe "1.0.0" false}
  pack 1.1.0 one ${probe "1.1.0" true}
  pack 1.2.0 two ${probe "1.2.0" false}
  pack 1.3.0 one ${probeWith { renamed = true; } "1.3.0" false}
  pack 1.4.0 one ${probeWith { renamed = true; keepsContract = true; } "1.4.0" false}
  lcn-pkg repo-sync --dir:repo --storage:local --sequence:2 --objects-dir:"$out/objects" --out:"$out/catalog.cbor"
''

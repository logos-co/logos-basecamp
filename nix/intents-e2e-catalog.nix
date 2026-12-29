# The catalogue of tests/b1/intents_e2e/intents_e2e.py: an app as its repository builds it, and two versions of an app of the
# test's own that asks for what it may not, the second with another contract. With `windowsPkgs` both are for x86_64 Windows, and
# there is one more that is for Linux alone.
{ pkgs
, src
, mkLogosAppLgxPackage
, lcnPkg
, intentsClientHeaders
, uiContracts
, intentsRoot
, appOpenmetricsUiQ5
, windowsPkgs ? null
}:

let
  inherit (pkgs) lib;
  linuxOnly = import ./probe-app.nix {
    inherit pkgs src mkLogosAppLgxPackage intentsClientHeaders uiContracts intentsRoot;
    packageName = "linux-only-app";
    title = "Linux Only";
  };
  probe = import ./probe-app.nix {
    inherit pkgs src mkLogosAppLgxPackage intentsClientHeaders uiContracts intentsRoot windowsPkgs;
    packageName = "intents-probe-app";
    title = "Intents Probe";
  };
in
pkgs.runCommand "intents-e2e-catalog" { nativeBuildInputs = [ lcnPkg ]; } ''
  set -euo pipefail
  mkdir -p repo "$out/objects"
  lcn-pkg keygen --out:test.key > keygen.out
  grep -oE '[0-9a-fA-F]{96}' keygen.out | head -n 1 | tr 'A-F' 'a-f' > "$out/pubkey.hex"
  test -s "$out/pubkey.hex"
  pack() {
    lcn-pkg sign "$2/staged/manifest.cbor" --kid:intents-e2e-key --key:test.key --out:manifest.cose
    lcn-pkg lgx pack --manifest:"$2/staged/manifest.cbor" --cose:manifest.cose \
      --variants:"$2/staged/variants" --out:"repo/$1.lgx"
  }
  pack openmetrics-ui ${appOpenmetricsUiQ5}
  pack intents-probe-app-1.0.0 ${probe "1.0.0" false}
  pack intents-probe-app-1.1.0 ${probe "1.1.0" true}
  ${lib.optionalString (windowsPkgs != null) "pack linux-only-app ${linuxOnly "1.0.0" false}"}
  lcn-pkg repo-sync --dir:repo --storage:local --sequence:2 --objects-dir:"$out/objects" --out:"$out/catalog.cbor"
''

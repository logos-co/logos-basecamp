# What the apps ask through intents_module, end to end: the shell in lcn-qt-host with its window on an X
# server, a person's answers from that server's keyboard, both managers, an app as its repository builds
# it, and an app of the test's own that asks for what it may not. The steps are in
# tests/b1/intents_e2e/intents_e2e.py. With Form B's package the same steps also show the question
# whether an installed app may share the window, its "no" and its "yes".
{ pkgs
, src
, mkLogosAppLgxPackage
, lcnPkg
, intentsClientHeaders
, intentsRoot
, appOpenmetricsUiQ5
, appPkg
, name ? "intents-e2e-test"
}:

let
  probe = version: mkLogosAppLgxPackage {
    packageName = "intents-probe-app";
    inherit version;
    src = "${src}/tests/b1/intents_e2e/probe";
    moduleName = "intents_probe_backend";
    contractFile = "${src}/tests/b1/intents_e2e/probe/intents_probe_backend.cddl";
    backendRequires = [ { schemaRootHex = intentsRoot; cardinality = "single"; } ];
    viewModuleName = "intents_probe_view";
    qmlDir = "${src}/tests/b1/intents_e2e/probe/qml";
    title = "Intents Probe";
    cmakeFlags = [ "-DLOGOS_CLIENTS_DIR=${intentsClientHeaders}" ];
    # It opens its routes only when it is asked to: conformance has nothing to see.
    runConform = false;
  };

  catalog = pkgs.runCommand "intents-e2e-catalog" { nativeBuildInputs = [ lcnPkg ]; } ''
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
    pack intents-probe-app-1.0.0 ${probe "1.0.0"}
    pack intents-probe-app-1.1.0 ${probe "1.1.0"}
    lcn-pkg repo-sync --dir:repo --storage:local --sequence:2 --objects-dir:"$out/objects" --out:"$out/catalog.cbor"
  '';
in
pkgs.runCommand "logos-basecamp-${name}" {
  nativeBuildInputs = [ pkgs.openbox pkgs.procps pkgs.python3 pkgs.xdotool pkgs.xorg.xorgserver ];
  passthru = { inherit catalog; };
} ''
  set -o pipefail
  python3 -I ${src}/tests/b1/intents_e2e/intents_e2e.py ${appPkg} ${catalog} "$TMPDIR/e2e" | tee "$out"
''

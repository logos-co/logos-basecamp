# The tests' own app (tests/b1/intents_e2e/probe): it asks intents_module for what it is told to. With `more` its contract has a
# method more, so the contract is another one. With `renamed` its module has the name intents_probe_worker. With `windowsPkgs` it is
# for x86_64 Windows.
{ pkgs
, src
, mkLogosAppLgxPackage
, intentsClientHeaders
, intentsRoot
, packageName
, title
, renamed ? false
, windowsPkgs ? null
}:

let
  inherit (pkgs) lib;
  first = "intents_probe_backend";
  moduleName = if renamed then "intents_probe_worker" else first;
  probe = "${src}/tests/b1/intents_e2e/probe";
in
version: more: mkLogosAppLgxPackage ({
  inherit packageName version title;
  inherit moduleName;
  src = if !renamed then probe else pkgs.runCommand "probe-renamed" { } ''
    cp -r ${probe} "$out"
    chmod -R u+w "$out"
    mv "$out/IntentsProbeBackend.cpp" "$out/IntentsProbeWorker.cpp"
    mv "$out/${first}.cddl" "$out/${moduleName}.cddl"
    sed -i "s/${first}/${moduleName}/g; s/IntentsProbeBackend/IntentsProbeWorker/g" "$out"/*.*
  '';
  contractFile = pkgs.writeTextDir "${moduleName}.cddl" (builtins.replaceStrings [ first ] [ moduleName ] (
    # The path itself: "${src}" would have to be in the store before `nix flake check --no-build` can read it.
    builtins.readFile (src + "/tests/b1/intents_e2e/probe/${first}.cddl")
    + lib.optionalString more ''

      ${first}.more_request = {}

      ${first}.more_response = {
        ? number: uint32,
      }
    '')) + "/${moduleName}.cddl";
  backendRequires = [ { schemaRootHex = intentsRoot; cardinality = "single"; } ];
  viewModuleName = "intents_probe_view";
  qmlDir = "${src}/tests/b1/intents_e2e/probe/qml";
  cmakeFlags = [ "-DLOGOS_CLIENTS_DIR=${intentsClientHeaders}" ]
    ++ lib.optional more "-DCMAKE_CXX_FLAGS=-DINTENTS_PROBE_MORE";
  # It opens its routes only when it is asked to: conformance has nothing to see.
  runConform = false;
} // lib.optionalAttrs (windowsPkgs != null) { inherit windowsPkgs; })

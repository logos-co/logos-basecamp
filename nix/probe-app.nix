# The tests' own app (tests/b1/intents_e2e/probe): it asks intents_module for what it is told to. With `more` its contract has a
# method more, so the contract is another one. With `windowsPkgs` it is for x86_64 Windows.
{ pkgs
, src
, mkLogosAppLgxPackage
, intentsClientHeaders
, intentsRoot
, packageName
, title
, windowsPkgs ? null
}:

let
  inherit (pkgs) lib;
in
version: more: mkLogosAppLgxPackage ({
  inherit packageName version title;
  src = "${src}/tests/b1/intents_e2e/probe";
  moduleName = "intents_probe_backend";
  contractFile = pkgs.writeTextDir "intents_probe_backend.cddl" (
    # The path itself: "${src}" would have to be in the store before `nix flake check --no-build` can read it.
    builtins.readFile (src + "/tests/b1/intents_e2e/probe/intents_probe_backend.cddl")
    + lib.optionalString more ''

      intents_probe_backend.more_request = {}

      intents_probe_backend.more_response = {
        ? number: uint32,
      }
    '') + "/intents_probe_backend.cddl";
  backendRequires = [ { schemaRootHex = intentsRoot; cardinality = "single"; } ];
  viewModuleName = "intents_probe_view";
  qmlDir = "${src}/tests/b1/intents_e2e/probe/qml";
  cmakeFlags = [ "-DLOGOS_CLIENTS_DIR=${intentsClientHeaders}" ]
    ++ lib.optional more "-DCMAKE_CXX_FLAGS=-DINTENTS_PROBE_MORE";
  # It opens its routes only when it is asked to: conformance has nothing to see.
  runConform = false;
} // lib.optionalAttrs (windowsPkgs != null) { inherit windowsPkgs; })

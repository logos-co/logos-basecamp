# The tests' own app (tests/b1/intents_e2e/probe): it asks intents_module for what it is told to. With `more` its contract has a
# method more, so the contract is another one. With `renamed` its module and its contract have the name intents_probe_worker, with
# `keepsContract` too its module alone: the contract then has the first one's root. With `windowsPkgs` it is for x86_64 Windows.
{ pkgs
, mkLogosAppLgxPackage
, intentsClientHeaders
, uiContracts
, intentsRoot
, packageName
, title
, renamed ? false
, keepsContract ? false
, windowsPkgs ? null
}:

let
  inherit (pkgs) lib;
  first = "intents_probe_backend";
  moduleName = if renamed then "intents_probe_worker" else first;
  probe = ../tests/b1/intents_e2e/probe;
  clients = pkgs.runCommand "probe-clients" { } ''
    mkdir "$out"
    cp -L ${intentsClientHeaders}/*.{h,hpp} ${uiContracts}/contracts/generated/consent_prompt_types.h "$out/"
    cp ${../contracts/generated/consent_prompt.hpp} "$out/consent_prompt.hpp"
    cp ${../contracts/generated/consent_prompt_client.hpp} "$out/consent_prompt_client.hpp"
  '';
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
    ${lib.optionalString keepsContract ''sed -i "s/::${moduleName}::/::${first}::/g; /publish(/s/\"${moduleName}\\./\"${first}./" "$out/IntentsProbeWorker.cpp"''}
  '';
  contractFile = pkgs.writeTextDir "${moduleName}.cddl" (builtins.replaceStrings
    (if keepsContract then [ "_module = \"${first}\"" ] else [ first ])
    (if keepsContract then [ "_module = \"${moduleName}\"" ] else [ moduleName ]) (
    # The path itself: "${probe}" would have to be in the store before `nix flake check --no-build` can read it.
    builtins.readFile (probe + "/${first}.cddl")
    + lib.optionalString more ''

      ${first}.more_request = {}

      ${first}.more_response = {
        ? number: uint32,
      }
    '')) + "/${moduleName}.cddl";
  backendRequires = [
    { schemaRootHex = intentsRoot; cardinality = "single"; }
    { schemaRootHex = lib.trim (builtins.readFile ../contracts/generated/consent_prompt.root); cardinality = "single"; }
  ];
  viewModuleName = "intents_probe_view";
  qmlDir = probe + "/qml";
  cmakeFlags = [ "-DLOGOS_CLIENTS_DIR=${clients}" ]
    ++ lib.optional more "-DCMAKE_CXX_FLAGS=-DINTENTS_PROBE_MORE";
  # It opens its routes only when it is asked to: conformance has nothing to see.
  runConform = false;
} // lib.optionalAttrs (windowsPkgs != null) { inherit windowsPkgs; })

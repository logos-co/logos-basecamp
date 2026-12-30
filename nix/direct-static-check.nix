# Phase 6 `WS6-5` / `P6-C8` (`G1320`): Desktop `direct_static` multi-module C++20 co-link check.
#
# Builds:
#   1. `-d:lcnDirectStaticOnly` `liblogos_runtime.so` (asserting ZERO `dlopen`/`dlsym`/`posix_spawn`
#      dynamic imports via `nm -D -u`!),
#   2. `basecamp_shell_static` (`libbasecamp_shell_static.a`) + `b1_probe_backend` (generated via
#      `lcn-common describe` + `logos-cpp-gen render`) + `direct_static_view`, ALL co-linked into
#      ONE executable `tst_direct_static_modules`,
#   3. Executes `tst_direct_static_modules`: verifies `NC-P6-10` `host_groups` refusal, live
#      realization of all 3 modules under `strategy: "direct_static"`, and live direct-transport
#      calls to BOTH `b1_probe_backend` (`ping`/`stats`) AND `basecamp_shell` (`shell_status`)!
{ pkgs
, common
, src
, logosCoreNim
, lcnCommon
, logosCppGen
, shellModuleStatic
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard
, lcnQtHost
, lcnViewKit
, lcnQtEmbed
, qtHostPkg
}:

let
  stdenv = common.stdenv;

  # Build `liblogos_runtime.so` with `-d:lcnDirectStaticOnly` using `logos-core-nim.lib.mkLiblogosRuntime`.
  directStaticRuntime = (logosCoreNim.lib.mkLiblogosRuntime { inherit pkgs; }).overrideAttrs (old: {
    pname = "liblogos-runtime-direct-static";
    buildPhase = builtins.replaceStrings
      [ "-d:release" ]
      [ "-d:release -d:lcnDirectStaticOnly" ]
      old.buildPhase;
  });
in
stdenv.mkDerivation {
  pname = "logos-basecamp-direct-static-modules";
  version = common.version;

  inherit src;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.pkg-config
    pkgs.stdenv.cc.bintools
    lcnCommon
    logosCppGen
  ];

  buildInputs = [
    directStaticRuntime
    shellModuleStatic
    pkgs.qt6.qtbase
    pkgs.qt6.qtdeclarative
    pkgs.qt6.qtwayland
    pkgs.wayland
    pkgs.libxkbcommon
    pkgs.icu
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
    basecampInstallerCommon
    lcnQtGuard
    lcnQtHost
    lcnViewKit
    lcnQtEmbed
    qtHostPkg
  ];

  dontUseCmakeConfigure = true;
  dontWrapQtApps = true;

  buildPhase = ''
    runHook preBuild
    set -euo pipefail

    # 1. Audit `-d:lcnDirectStaticOnly` `liblogos_runtime.so` for ZERO dynamic loading / spawning!
    echo "== Auditing direct-static liblogos_runtime.so for forbidden dlopen/dlsym/posix_spawn =="
    UNDEF=$(nm -D -u "${directStaticRuntime}/lib/liblogos_runtime.so" | awk '{print $NF}' | sed 's/@.*//')
    for sym in dlopen dlsym dlvsym posix_spawn posix_spawnp fork vfork execve execvp; do
      if printf '%s\n' "$UNDEF" | grep -qx "$sym"; then
        echo "FATAL (WS6-5): direct-static liblogos_runtime.so imports forbidden symbol: $sym" >&2
        exit 1
      fi
    done

    # 2. Generate C++20 provider bindings for `b1_probe_backend` (second `logos-cpp-gen` module)
    #    and canonical `logos.schema_response` CBOR blobs via `logos-cpp-gen schema`.
    mkdir -p "$TMPDIR/probe-gen"
    lcn-common describe \
      --out:"$TMPDIR/probe-gen" \
      tests/b1/e2e_fixture/b1_probe_backend.cddl
    logos-cpp-gen render \
      "$TMPDIR/probe-gen/b1_probe_backend.lcnbd" \
      --out:"$TMPDIR/probe-gen"
    logos-cpp-gen schema "$TMPDIR/probe-gen/b1_probe_backend.lcnbd" \
      | ${pkgs.python3}/bin/python3 -c 'import sys; sys.stdout.buffer.write(bytes.fromhex(sys.stdin.read().strip()))' \
      > "$TMPDIR/probe-gen/b1_probe_backend.schema.cbor"
    logos-cpp-gen schema "${shellModuleStatic}/share/logos-basecamp/contracts/basecamp_shell.lcnbd" \
      | ${pkgs.python3}/bin/python3 -c 'import sys; sys.stdout.buffer.write(bytes.fromhex(sys.stdin.read().strip()))' \
      > "$TMPDIR/probe-gen/basecamp_shell.schema.cbor"

    # 3. Co-link `basecamp_shell_static` + `b1_probe_backend` + `direct_static_view` into ONE binary!
    cmake -S tests/direct_static -B build-direct-static -GNinja -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${lcnQtGuard};${lcnQtEmbed};${qtHostPkg}" \
      -DLCN_RUNTIME_DIR="${directStaticRuntime}" \
      -DLCN_BASECAMP_SHELL_STATIC_DIR="${shellModuleStatic}" \
      -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
      -DLCN_VIEW_KIT_DIR="${lcnViewKit}" \
      -DLCN_QT_HOST_INCLUDE_DIR="${qtHostPkg}/include" \
      -DB1_PROBE_GEN_DIR="$TMPDIR/probe-gen"
    cmake --build build-direct-static
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    set -euo pipefail
    export QT_QPA_PLATFORM=offscreen
    export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    export DIRECT_STATIC_CONTRACTS_DIR="${shellModuleStatic}/share/logos-basecamp/contracts"
    export DIRECT_STATIC_PROBE_DIR="$TMPDIR/probe-gen"
    ctest --test-dir build-direct-static --output-on-failure -V
    runHook postCheck
  '';

  installPhase = ''
    runHook preInstall
    mkdir -p "$out"
    echo "WS6-5 direct-static multi-module co-link & live realization passed" > "$out/result.txt"
    runHook postInstall
  '';
}

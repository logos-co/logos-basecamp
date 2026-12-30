# Builds the shells, each on shell-common/, as Qt plugins:
#   Legacy (shells/legacy/)           plugins/main_ui/main_ui.{so,dylib,dll}
#   Basecampium (shells/basecampium/) plugins/basecampium/basecampium.{so,dylib,dll}
# app/utils/ShellChoice.h names the same paths.
#
# The shell talks to the host through IShellHost and compiles against Qt plus
# app/interfaces/ alone. logosDesignSystem is the only logos input, and it is
# QML-only. If this ever needs a logos input that carries CODE, something has
# leaked across the boundary -- check nix/symbol-gate.nix before adding it.
{ pkgs, common, src, logosDesignSystem, distributed ? false }:

pkgs.stdenv.mkDerivation {
  pname = "${common.pname}-main-ui-plugin";
  version = common.version;

  inherit src;
  inherit (common) meta;

  nativeBuildInputs = common.nativeBuildInputs;

  buildInputs = [
    pkgs.qt6.qtbase
    pkgs.qt6.qtdeclarative
    logosDesignSystem
  ];

  configurePhase = ''
    runHook preConfigure

    # Match the deployment target the Qt frameworks were built against.
    export MACOSX_DEPLOYMENT_TARGET=12.0

    # $cmakeFlags FIRST -- this hand-rolled configurePhase bypasses the cmake
    # setup hook, so without it -DCMAKE_SYSTEM_NAME=Windows is dropped and
    # FindThreads probes for pthreads: "Qt6 could not be found because
    # dependency Threads could not be found". The next line carries Qt's
    # host-TOOL package paths. Both are empty on native builds.
    for _shell in legacy basecampium; do
      cmake -S shells/$_shell -B build-$_shell \
        $cmakeFlags \
        ${pkgs.lib.escapeShellArgs (pkgs.logosQtCrossCmakeFlags or [ ])} \
        -GNinja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_OSX_DEPLOYMENT_TARGET=12.0 \
        -DLOGOS_DISTRIBUTED_BUILD=${if distributed then "ON" else "OFF"} \
        -DLOGOS_PORTABLE_BUILD=${if distributed then "ON" else "OFF"} \
        -DLogosDesignSystem_DIR=${logosDesignSystem}/lib/cmake/LogosDesignSystem
    done

    runHook postConfigure
  '';

  buildPhase = ''
    runHook preBuild
    cmake --build build-legacy
    cmake --build build-basecampium
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall

    # plugins/<dir>/, not lib/: the layout app/window.cpp resolves and
    # nix/app.nix's PE import sweep walks.
    _install() {
      local _build=$1 _name=$2 _found=""
      mkdir -p "$out/plugins/$_name"
      for _ext in dylib dll so; do
        if [ -f "$_build/$_name.$_ext" ]; then
          cp "$_build/$_name.$_ext" "$out/plugins/$_name/"
          _found="$_build/$_name.$_ext"
          break
        fi
      done
      # Fail loudly: a silently missing plugin is an app that starts, finds
      # no shell, and qFatal()s far from this derivation.
      if [ -z "$_found" ]; then
        echo "error: no $_name library was produced in $_build/"
        ls -la "$_build/" || true
        exit 1
      fi
      echo "Installed $_found"
    }
    _install build-legacy main_ui
    _install build-basecampium basecampium

    runHook postInstall
  '';
}

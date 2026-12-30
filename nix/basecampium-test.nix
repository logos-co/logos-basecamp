# Builds Basecampium (shells/basecampium/) and runs its tests
# (tests/basecampium/): basecampium_shell_test.cpp, which loads it as Basecamp
# loads a shell, on shell-preview's fixture host, and
# basecampium_frame_test.cpp, its frame over Basecamp's frame service.
# Build: nix build .#basecampium-test
{ pkgs, src, logosDesignSystem }:

pkgs.stdenv.mkDerivation {
  pname = "logos-basecamp-basecampium-test";
  version = "0.0.0";

  inherit src;

  nativeBuildInputs = [
    pkgs.cmake
    pkgs.ninja
    pkgs.qt6.wrapQtAppsHook
  ];
  buildInputs = [
    pkgs.qt6.qtbase
    pkgs.qt6.qtdeclarative
    pkgs.qt6.qtsvg   # the design system's icons
    # STATIC QML modules: linked into the shell.
    logosDesignSystem
  ];

  dontUseCmakeConfigure = true;

  buildPhase = ''
    runHook preBuild
    cmake -S tests/basecampium -B build-basecampium -GNinja -DCMAKE_BUILD_TYPE=Debug \
      -DLogosDesignSystem_DIR=${logosDesignSystem}/lib/cmake/LogosDesignSystem
    cmake --build build-basecampium
    runHook postBuild
  '';

  doCheck = true;
  checkPhase = ''
    runHook preCheck
    export QT_QPA_PLATFORM=offscreen
    export XDG_CACHE_HOME="$TMPDIR/cache"
    export QML2_IMPORT_PATH="${pkgs.qt6.qtdeclarative}/${pkgs.qt6.qtbase.qtQmlPrefix}''${QML2_IMPORT_PATH:+:$QML2_IMPORT_PATH}"
    export QT_QML_IMPORT_PATH="$QML2_IMPORT_PATH"
    ${pkgs.lib.optionalString pkgs.stdenv.isLinux ''
      export QT_PLUGIN_PATH="${pkgs.qt6.qtbase}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    ''}
    # The design system's own icons are .svg files: Qt SVG's image plugin.
    export QT_PLUGIN_PATH="''${QT_PLUGIN_PATH:+$QT_PLUGIN_PATH:}${pkgs.qt6.qtsvg}/${pkgs.qt6.qtbase.qtPluginPrefix}"
    ctest --test-dir build-basecampium --output-on-failure
    runHook postCheck
  '';

  # The plugin too, to run by hand on the fixture host:
  # nix run .#shell-preview -- --shell "$PWD/result/plugins/basecampium.<so|dylib>"
  installPhase = ''
    runHook preInstall
    mkdir -p $out/plugins
    cp build-basecampium/basecampium/basecampium.* $out/plugins/
    echo "basecampium tests passed" > $out/result.txt
    runHook postInstall
  '';
}

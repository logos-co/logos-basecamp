# Builds the Logos Basecamp application on logos-core-nim / logosd-nim.
#
# Zero legacy core/SDK/QtRO/ui-host linkage:
#   - Uses `LogosSdk::sdk`, `LogosViewModule::view_cbor`, `LogosViewModuleRuntime::runtime`
#     (`LogosSdkQt::qt` + `LogosQmlBridge` v2), `BasecampInstaller::qt` + `BasecampInstaller::core`.
#   - Stages `logosd`, `logosctl`, `libexec/logos-core/{logos-module-host,logos_keyholder,logos_remote}`,
#     `lib/logos-core/{libbasecamp_view,liblogos_package_manager,liblcn_local_store,liblogos_https_fetch_module,liblogos_intents_module}.{so,dylib}`
#     and the built-in apps' backends (`libpackage_manager_ui_backend`, `libapp_manager_ui_backend`)
#     when `useMockBackend = false`.
#   - Stages `plugins/main_ui/main_ui.{so,dylib}` (100% Logos-symbol-free, enforced by `symbol-gate`).
{ pkgs
, common
, src
, logosSdkCpp
, logosViewModule
, logosViewModuleRuntime
, basecampInstallerCommon
, lcnQtGuard  # [G1159] logos-qt-host's guard library (LcnQt::guard)
, lcnQtHost   # [B1] liblcn_stubcheck.a + liblcn_viewstub.a + liblcn_blake3.a
, lcnViewKit  # [B1] liblcn_view_kit_core.a + lcn-view-kit
, qtHostPkg ? null  # [B1] lcn-qt-host + lcn-qt-view-host + liblcn_qml_adapter + trusted_qt_host.h
, shellModule ? null  # [B1] libbasecamp_shell.{so,dylib} + contracts metadata
, launcherPkg ? null  # [B1] lightweight zero-Qt LogosBasecamp launcher
, logosDesignSystem
, logosdPkg ? null
, logosctlPkg ? null
, httpsFetchModule ? null
, intentsModule ? null
, buildInfo
, logosQtMcp ? null
, mainUIPlugin
, preinstalledApps ? []
, portable ? false
, enableInspector ? false
, useMockBackend ? false
, viewHostSandbox ? null  # [G1060] core's view-host confinement entry, Linux only (required there)
}:

let
  buildInfoHeader = import ./build-info.nix { inherit pkgs buildInfo; };
  stdenv = common.stdenv;
  isDarwin = stdenv.hostPlatform.isDarwin;
  ext = if isDarwin then "dylib" else "so";
in
stdenv.mkDerivation rec {
  pname = "logos-basecamp";
  version = common.version;

  inherit src;
  inherit (common) meta;

  nativeBuildInputs = common.nativeBuildInputs
    ++ pkgs.lib.optionals (!isDarwin) [ pkgs.patchelf ]
    ++ [ pkgs.removeReferencesTo pkgs.python3 pkgs.b3sum ];

  buildInputs = common.buildInputs ++ [
    logosSdkCpp
    logosViewModule
    logosViewModuleRuntime
    basecampInstallerCommon
    lcnQtGuard
    lcnQtHost
    lcnViewKit
    logosDesignSystem
    pkgs.spdlog
    pkgs.yaml-cpp
  ] ++ pkgs.lib.optionals stdenv.isLinux [
    pkgs.qt6.qtwayland
    pkgs.wayland
  ] ++ pkgs.lib.optional (viewHostSandbox != null) viewHostSandbox;

  qtLibPath = pkgs.lib.makeLibraryPath (
    [
      pkgs.qt6.qtbase
      pkgs.qt6.qtdeclarative
      pkgs.qt6.qtsvg
      pkgs.zstd
      pkgs.zlib
      pkgs.glib
      stdenv.cc.cc
      pkgs.freetype
      pkgs.fontconfig
      pkgs.spdlog
      pkgs.yaml-cpp
      pkgs.fmt
      pkgs.icu
    ]
    ++ pkgs.lib.optionals stdenv.isLinux [
      pkgs.libglvnd
      pkgs.mesa
      pkgs.xorg.libX11
      pkgs.xorg.libXext
      pkgs.xorg.libXrender
      pkgs.xorg.libXrandr
      pkgs.xorg.libXcursor
      pkgs.xorg.libXi
      pkgs.xorg.libXfixes
      pkgs.xorg.libxcb
      pkgs.qt6.qtwayland
      pkgs.wayland
    ]
  );

  qtPluginPath = pkgs.lib.concatStringsSep ":" (
    [
      "${pkgs.qt6.qtbase}/lib/qt-6/plugins"
      "${pkgs.qt6.qtsvg}/lib/qt-6/plugins"
    ]
    ++ pkgs.lib.optionals stdenv.isLinux [
      "${pkgs.qt6.qtwayland}/lib/qt-6/plugins"
    ]
  );

  qmlImportPath = pkgs.lib.concatStringsSep ":" [
    "${placeholder "out"}/lib"
    "${pkgs.qt6.qtdeclarative}/lib/qt-6/qml"
    "${pkgs.qt6.qtsvg}/lib/qt-6/qml"
  ];

  passthru = {
    extraDirs = [ "libexec" "lib/logos-core" "modules" "plugins" "share/logos-basecamp" ];
    extraClosurePaths = [ pkgs.qt6.qtsvg ]
      ++ pkgs.lib.optionals stdenv.isLinux [ pkgs.qt6.qtwayland ];
  };

  dontStrip = true;
  dontWrapQtApps = true;

  preConfigure = ''
    runHook prePreConfigure
    export MACOSX_DEPLOYMENT_TARGET=14.4

    mkdir -p ./app/generated
    cp ${buildInfoHeader} ./app/generated/logos_build_info.h
    chmod +w ./app/generated/logos_build_info.h

    ${pkgs.lib.optionalString (enableInspector && logosQtMcp != null) ''
      mkdir -p ./logos-qt-mcp
      cp -r ${logosQtMcp}/* ./logos-qt-mcp/
    ''}

    runHook postPreConfigure
  '';

  configurePhase = ''
    runHook preConfigure

    cmake -S app -B build \
      $cmakeFlags \
      -GNinja \
      -DCMAKE_BUILD_TYPE=Release \
      -DCMAKE_OSX_DEPLOYMENT_TARGET=14.4 \
      -DQT_QML_NO_QML_PREVIEW=ON \
      -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntime};${basecampInstallerCommon};${logosDesignSystem};${lcnQtGuard}" \
      -DLCN_STUBCHECK_DIR="${lcnQtHost}" \
      -DLCN_VIEW_KIT_DIR="${lcnViewKit}" \
      ${pkgs.lib.optionalString (qtHostPkg != null) "-DLCN_QT_HOST_INCLUDE_DIR=${qtHostPkg}/include"} \
      -DLogosDesignSystem_DIR=${logosDesignSystem}/lib/cmake/LogosDesignSystem \
      -DLOGOS_DISTRIBUTED_BUILD=${if portable then "ON" else "OFF"} \
      -DLOGOS_PORTABLE_BUILD=${if portable then "ON" else "OFF"} \
      -DLOGOS_USE_MOCK_BACKEND=${if useMockBackend then "ON" else "OFF"} \
      -DENABLE_QML_INSPECTOR=${if (enableInspector && logosQtMcp != null) then "ON" else "OFF"} \
      ${pkgs.lib.optionalString (enableInspector && logosQtMcp != null) "-DLOGOS_QT_MCP_ROOT=$(pwd)/logos-qt-mcp"}

    runHook postConfigure
  '';

  buildPhase = ''
    runHook preBuild
    cmake --build build
    runHook postBuild
  '';

  installPhase = ''
    runHook preInstall

    mkdir -p $out/bin $out/lib $out/lib/logos-core $out/libexec/logos-core $out/modules $out/plugins/main_ui

    test -f build/LogosBasecamp || { echo "Error: LogosBasecamp binary missing" >&2; exit 1; }

    ${if portable then ''
      cp build/LogosBasecamp $out/bin/LogosBasecamp
    '' else ''
      cp build/LogosBasecamp $out/bin/.LogosBasecamp
      cat > $out/bin/LogosBasecamp << 'WRAPPER_EOF'
#!/bin/sh
BINDIR="$(cd "$(dirname "$0")" && pwd)"
APPDIR="$(cd "$BINDIR/.." && pwd)"
WRAPPER_EOF
      echo "export QT_PLUGIN_PATH=\"${qtPluginPath}\"" >> $out/bin/LogosBasecamp
      echo "export QML2_IMPORT_PATH=\"${qmlImportPath}\"" >> $out/bin/LogosBasecamp
      echo "export DYLD_LIBRARY_PATH=\"\$APPDIR/lib:${qtLibPath}''${DYLD_LIBRARY_PATH:+:\$DYLD_LIBRARY_PATH}\"" >> $out/bin/LogosBasecamp
      echo "export LD_LIBRARY_PATH=\"\$APPDIR/lib:${qtLibPath}''${LD_LIBRARY_PATH:+:\$LD_LIBRARY_PATH}\"" >> $out/bin/LogosBasecamp
      ${pkgs.lib.optionalString stdenv.isLinux ''
        echo "export __EGL_VENDOR_LIBRARY_DIRS=\"\''${__EGL_VENDOR_LIBRARY_DIRS:-${pkgs.mesa}/share/glvnd/egl_vendor.d}\"" >> $out/bin/LogosBasecamp
      ''}
      cat >> $out/bin/LogosBasecamp << 'WRAPPER_EOF'
export PATH="$BINDIR:$PATH"
if [ "$(uname)" = "Linux" ]; then
  export XDG_DATA_DIRS="$APPDIR/share''${XDG_DATA_DIRS:+:$XDG_DATA_DIRS}"
  if [ -n "$WAYLAND_DISPLAY" ] && [ -z "$QT_QPA_PLATFORM" ]; then
    export QT_QPA_PLATFORM=wayland
  fi
fi
exec "$BINDIR/.LogosBasecamp" "$@"
WRAPPER_EOF
      chmod +x $out/bin/LogosBasecamp
    ''}

    # Stage Linux out-of-process QML view host (`basecamp-qml-host`, §1B.2)
    ${pkgs.lib.optionalString stdenv.isLinux ''
      test -f build/qml_host/basecamp-qml-host || { echo "Error: basecamp-qml-host binary missing" >&2; exit 1; }
      cp build/qml_host/basecamp-qml-host $out/libexec/basecamp-qml-host
      chmod 0755 $out/libexec/basecamp-qml-host
      ln -s ../libexec/basecamp-qml-host $out/bin/basecamp-qml-host
      # [§5.2] The gate's unconfined control host and the shell's acceptance of it are test builds
      # only (wayland-isolation-test): no shipped binary carries their marker.
      if grep -l "UNCONFINED-CONTROL" build/LogosBasecamp $out/libexec/basecamp-qml-host; then
        echo "Error: a shipped binary carries the unconfined control's marker" >&2; exit 1
      fi
      # [G1159] The view host links logos-qt-host's LcnQt::guard without its trusted-dialog helper: no
      # Qt Widgets in its process, so none of Qt Widgets' resources is a qrc: address a view can load.
      # The controls: the shell links it, and the view host's own list is read (it links Qt Quick), so
      # a readelf that fails on it cannot pass the gate.
      ''${READELF:-readelf} -d build/LogosBasecamp | grep NEEDED | grep -E 'libQt6Widgets' > /dev/null
      ''${READELF:-readelf} -d $out/libexec/basecamp-qml-host | grep NEEDED > view-host-needed.txt
      grep -E 'libQt6Quick\.so' view-host-needed.txt > /dev/null
      if grep -E 'libQt6(Quick)?Widgets' view-host-needed.txt; then
        echo "Error: the view host links Qt Widgets" >&2; exit 1
      fi
      # The same for the test build that keeps Qt's own opener (wayland-isolation-test, subtest H).
      if grep -l "QT-OPENER-KEPT" build/LogosBasecamp $out/libexec/basecamp-qml-host; then
        echo "Error: a shipped binary keeps Qt's own opener" >&2; exit 1
      fi
      # And for the test build without the window guard (wayland-isolation-test, the compositor's rule).
      if grep -l "NO-WINDOW-GUARD" build/LogosBasecamp $out/libexec/basecamp-qml-host; then
        echo "Error: a shipped binary lets a view show its own windows" >&2; exit 1
      fi
    ''}

    # Stage privilege-free main_ui shell plugin (zero Logos symbols)
    cp -L "${mainUIPlugin}/plugins/main_ui/main_ui.${ext}" "$out/plugins/main_ui/main_ui.${ext}"

    # Stage yaml-cpp & spdlog shared libs for flat RPATH
    for libdir in "${pkgs.yaml-cpp}/lib" "${pkgs.spdlog}/lib" "${pkgs.fmt}/lib"; do
      for f in "$libdir"/*.${ext}*; do
        [ -e "$f" ] && cp -aL "$f" "$out/lib/" 2>/dev/null || true
      done
    done

    ${pkgs.lib.optionalString (!useMockBackend && logosdPkg != null) ''
      # Stage logosd + libexec/logos-core + lib/logos-core companion libraries
      cp -L "${logosdPkg}/bin/logosd" "$out/bin/logosd"
      if [ -d "${logosdPkg}/libexec/logos-core" ]; then
        cp -aL "${logosdPkg}/libexec/logos-core/." "$out/libexec/logos-core/"
        chmod -R u+w "$out/libexec/logos-core"
      fi
      if [ -d "${logosdPkg}/lib/logos-core" ]; then
        cp -aL "${logosdPkg}/lib/logos-core/." "$out/lib/logos-core/"
        chmod -R u+w "$out/lib/logos-core"
      fi
      if [ -d "${logosdPkg}/share/logos-core" ]; then
        mkdir -p "$out/share/logos-core"
        cp -aL "${logosdPkg}/share/logos-core/." "$out/share/logos-core/"
        chmod -R u+w "$out/share/logos-core"
      fi
    ''}

    ${pkgs.lib.optionalString (!useMockBackend && logosctlPkg != null) ''
      if [ -f "${logosctlPkg}/bin/logosctl" ]; then
        cp -L "${logosctlPkg}/bin/logosctl" "$out/bin/logosctl"
      fi
    ''}

    ${pkgs.lib.optionalString (!useMockBackend && httpsFetchModule != null) ''
      for f in "${httpsFetchModule}/lib/"liblogos_https_fetch_module*.${ext}; do
        [ -f "$f" ] && cp -L "$f" "$out/lib/logos-core/"
      done
    ''}

    ${pkgs.lib.optionalString (!useMockBackend && intentsModule != null) ''
      for f in "${intentsModule}/lib/"liblogos_intents_module*.${ext}; do
        [ -f "$f" ] && cp -L "$f" "$out/lib/logos-core/"
      done
      # G985: the module's configuration declaration, beside its library, for managed mode.
      if [ -f "${intentsModule}/share/logos-core/configuration-declaration.cbor" ]; then
        cp -L "${intentsModule}/share/logos-core/configuration-declaration.cbor" \
          "$out/lib/logos-core/logos_intents_module.configuration-declaration.cbor"
      fi
      # G985: the module's description and its root, for basecamp_shell's `ui_views.intents` and
      # the built-in backends' intents rules.
      if [ -f "${intentsModule}/intents_module.lcnbd" ] && [ -f "${intentsModule}/intents_module.root" ]; then
        cp -L "${intentsModule}/intents_module.lcnbd" "$out/lib/logos-core/logos_intents_module.lcnbd"
        cp -L "${intentsModule}/intents_module.root" "$out/lib/logos-core/logos_intents_module.root"
      fi
    ''}

    ${pkgs.lib.concatMapStringsSep "\n" (appDir: ''
      if [ -d "${appDir}/plugins" ]; then
        cp -rL "${appDir}/plugins/." "$out/plugins/"
      fi
      if [ -d "${appDir}/modules" ]; then
        cp -rL "${appDir}/modules/." "$out/modules/"
      fi
      if [ -d "${appDir}/lib/logos-core" ]; then
        cp -L "${appDir}/lib/logos-core/"* "$out/lib/logos-core/"
        chmod u+w "$out/lib/logos-core/"*
      fi
    '') preinstalledApps}

    # Desktop metadata on Linux
    ${pkgs.lib.optionalString stdenv.isLinux ''
      mkdir -p $out/share/applications $out/share/icons/hicolor/256x256/apps
      if [ -f ${src}/assets/logos-basecamp.desktop ]; then
        cp ${src}/assets/logos-basecamp.desktop $out/share/applications/
      fi
      if [ -f ${src}/app/icons/logos.png ]; then
        cp ${src}/app/icons/logos.png $out/share/icons/hicolor/256x256/apps/logos-basecamp.png
      fi
    ''}

    # [B1-A] Stage module-shell runtime binaries (`lcn-qt-host`, `lcn-qt-view-host`,
    # `liblcn_qml_adapter`, `libbasecamp_shell`, `LogosBasecamp-launcher`) and
    # single-source shell digest (`trusted-native.list` + `shell-digest.json`, `G1270`).
    ${pkgs.lib.optionalString (stdenv.isLinux && !useMockBackend && qtHostPkg != null && shellModule != null) ''
      mkdir -p "$out/libexec/lcn-qt-host" "$out/share/logos-basecamp/contracts"
      cp -L "${qtHostPkg}/bin/lcn-qt-host" "$out/bin/lcn-qt-host"
      cp -L "${qtHostPkg}/bin/lcn-qt-view-host" "$out/bin/lcn-qt-view-host"
      chmod 0755 "$out/bin/lcn-qt-host" "$out/bin/lcn-qt-view-host"
      cp -L "${qtHostPkg}/libexec/lcn-qt-host/liblcn_qml_adapter.${ext}" \
        "$out/libexec/lcn-qt-host/liblcn_qml_adapter.${ext}"
      cp -L "${shellModule}/lib/logos-core/libbasecamp_shell.${ext}" \
        "$out/lib/logos-core/libbasecamp_shell.${ext}"
      chmod u+w "$out/lib/logos-core/libbasecamp_shell.${ext}"
      cp -L "${shellModule}/share/logos-basecamp/contracts/"* "$out/share/logos-basecamp/contracts/"
      printf 'Logos Basecamp\n' > "$out/bin/embedder-name.txt"
      python3 "${src}/scripts/write-shell-digest.py" \
        --shell-lib "$out/lib/logos-core/libbasecamp_shell.${ext}" \
        --trusted-native-out "$out/bin/trusted-native.list" \
        --digest-json-out "$out/share/logos-basecamp/shell-digest.json" \
        --link-root "$out/share/logos-basecamp/contracts/basecamp_shell_link.root" \
        --consent-root "$out/share/logos-basecamp/contracts/consent_prompt.root" \
        --shell-root "$out/share/logos-basecamp/contracts/basecamp_shell.root"
      ${pkgs.lib.optionalString (launcherPkg != null) ''
        cp -L "${launcherPkg}/bin/LogosBasecamp" "$out/bin/LogosBasecamp-launcher"
        chmod 0755 "$out/bin/LogosBasecamp-launcher"
      ''}
      # [G1159, B1-A] Enforce zero Qt Widgets in `lcn-qt-view-host`!
      ''${READELF:-readelf} -d "$out/bin/lcn-qt-view-host" | grep NEEDED > lcn-qt-view-host-needed.txt
      grep -E 'libQt6Quick\.so' lcn-qt-view-host-needed.txt > /dev/null
      if grep -E 'libQt6(Quick)?Widgets' lcn-qt-view-host-needed.txt; then
        echo "Error: lcn-qt-view-host links Qt Widgets" >&2; exit 1
      fi
    ''}

    runHook postInstall
  '';
}

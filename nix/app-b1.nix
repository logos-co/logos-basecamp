# Builds the cut-over Linux Phase 5 Stage `B1-A` Logos Basecamp application (`G1260`–`G1271`, `B1A-R1`, `B1A-R2`):
#   - `bin/LogosBasecamp` = lightweight zero-Qt launcher (`launcherPkg`)
#   - `bin/lcn-qt-host` + `bin/lcn-qt-view-host` + `libexec/lcn-qt-host/liblcn_qml_adapter.so`
#   - `lib/logos-core/libbasecamp_shell.so` (real `Window` + `MainUIBackend` + `FormAViewManager` + `ConsentPromptService` + `ViewPackageVerifier`)
#   - `plugins/main_ui/main_ui.so` = `mainUIPluginShell` (ZERO duplicate `Logos::DesignSystem`, `[B2-C2]`)
#   - `bin/own-rules-reader`, which reads the person's own access rules for the launcher
#   - `bin/logosd`, `bin/logosctl`, `libexec/logos-core/*`, `lib/logos-core/*`, `share/logos-basecamp/contracts/*`
#   - Single-source shell digest (`bin/trusted-native.list` + `share/logos-basecamp/shell-digest.json`, `[G1270]`).
{ pkgs
, common
, src
, qtHostPkg
, shellModule
, launcherPkg
, mainUIPluginShell
, logosdPkg
, logosctlPkg
, ownRulesReader
, httpsFetchModule ? null
, intentsModule ? null
, installerClientHeaders ? null
, lcnViewKit ? null
, builtInQ5Apps ? []
, preinstalledQ5Apps ? []
, useFormB ? false
}:

let
  stdenv = common.stdenv;
  isLinux = stdenv.hostPlatform.isLinux;
  isLinuxFormB = isLinux && useFormB;
  ext = if stdenv.hostPlatform.isDarwin then "dylib" else "so";
  notice = import ./notice.nix { inherit pkgs common src; };
in
stdenv.mkDerivation {
  pname = "logos-basecamp" + pkgs.lib.optionalString isLinuxFormB "-form-b";
  version = common.version;

  dontUnpack = true;
  dontStrip = true;
  dontWrapQtApps = true;

  nativeBuildInputs = [
    pkgs.b3sum
    pkgs.coreutils
    pkgs.gnugrep
    pkgs.python3
    pkgs.stdenv.cc.bintools
  ];

  passthru = {
    extraDirs = [ "libexec" "lib/logos-core" "modules" "plugins" "share/logos-basecamp" "share/logos-core" ];
    extraClosurePaths = [ pkgs.qt6.qtsvg ]
      ++ pkgs.lib.optionals (isLinux && !useFormB) [ pkgs.qt6.qtwayland ];
  };

  installPhase = ''
    runHook preInstall
    set -euo pipefail

    mkdir -p "$out/bin" "$out/lib" "$out/lib/logos-core" "$out/libexec/logos-core" \
             "$out/libexec/lcn-qt-host" "$out/modules" "$out/plugins/main_ui" \
             "$out/share/logos-basecamp/contracts"

    # 1. Cut-over lightweight zero-Qt launcher as `bin/LogosBasecamp` (`G1269`, `B1A-R1`).
    cp -L "${launcherPkg}/bin/LogosBasecamp" "$out/bin/LogosBasecamp"
    chmod 0755 "$out/bin/LogosBasecamp"
    ${pkgs.lib.optionalString isLinux ''
      install -m 0755 "${notice}/bin/basecamp-notice" "$out/bin/basecamp-notice"
    ''}

    # 2. `lcn-qt-host`, Linux Form A `lcn-qt-view-host` (omitted in Form B), and `liblcn_qml_adapter`.
    cp -L "${qtHostPkg}/bin/lcn-qt-host" "$out/bin/lcn-qt-host"
    chmod 0755 "$out/bin/lcn-qt-host"
    ${pkgs.lib.optionalString (isLinux && !useFormB) ''
      cp -L "${qtHostPkg}/bin/lcn-qt-view-host" "$out/bin/lcn-qt-view-host"
      chmod 0755 "$out/bin/lcn-qt-view-host"
    ''}
    cp -L "${qtHostPkg}/libexec/lcn-qt-host/liblcn_qml_adapter.${ext}" \
      "$out/libexec/lcn-qt-host/liblcn_qml_adapter.${ext}"

    # 3. Real `libbasecamp_shell.so` + contracts (including `qt_view_config.configuration-declaration.cbor`,
    #    `logos_package_manager.lcnbd`, and `lcn_NS_storage_fetch.lcnbd`).
    cp -L "${shellModule}/lib/logos-core/libbasecamp_shell.${ext}" \
      "$out/lib/logos-core/libbasecamp_shell.${ext}"
    chmod u+w "$out/lib/logos-core/libbasecamp_shell.${ext}"
    cp -L "${shellModule}/share/logos-basecamp/contracts/"* "$out/share/logos-basecamp/contracts/"
    ${pkgs.lib.optionalString (installerClientHeaders != null) ''
      cp -L "${installerClientHeaders}/logos_package_manager.lcnbd" \
        "$out/share/logos-basecamp/contracts/logos_package_manager.lcnbd"
      cp -L "${installerClientHeaders}/lcn_NS_storage_fetch.lcnbd" \
        "$out/share/logos-basecamp/contracts/lcn_NS_storage_fetch.lcnbd"
    ''}

    # 4. Privilege-free `main_ui.so` built with `BASECAMP_LINK_DESIGN_SYSTEM=OFF` (`B2-C2`).
    cp -L "${mainUIPluginShell}/plugins/main_ui/main_ui.${ext}" "$out/plugins/main_ui/main_ui.${ext}"

    # 5. Stage `logosd`, `logosctl`, `libexec/logos-core/*`, `lib/logos-core/*`, `share/logos-core/*`.
    cp -L "${logosdPkg}/bin/logosd" "$out/bin/logosd"
    cp -L "${logosctlPkg}/bin/logosctl" "$out/bin/logosctl"
    cp -L "${ownRulesReader}/bin/own-rules-reader" "$out/bin/own-rules-reader"
    chmod 0755 "$out/bin/logosd" "$out/bin/logosctl" "$out/bin/own-rules-reader"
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

    ${pkgs.lib.optionalString (httpsFetchModule != null) ''
      for f in "${httpsFetchModule}/lib/"liblogos_https_fetch_module*.${ext}; do
        [ -f "$f" ] && cp -L "$f" "$out/lib/logos-core/"
      done
    ''}

    ${pkgs.lib.optionalString (intentsModule != null) ''
      for f in "${intentsModule}/lib/"liblogos_intents_module*.${ext}; do
        [ -f "$f" ] && cp -L "$f" "$out/lib/logos-core/"
      done
      if [ -f "${intentsModule}/share/logos-core/configuration-declaration.cbor" ]; then
        cp -L "${intentsModule}/share/logos-core/configuration-declaration.cbor" \
          "$out/lib/logos-core/logos_intents_module.configuration-declaration.cbor"
      fi
      if [ -f "${intentsModule}/intents_module.lcnbd" ] && [ -f "${intentsModule}/intents_module.root" ]; then
        cp -L "${intentsModule}/intents_module.lcnbd" "$out/lib/logos-core/logos_intents_module.lcnbd"
        cp -L "${intentsModule}/intents_module.root" "$out/lib/logos-core/logos_intents_module.root"
      fi
    ''}

    # [B2 Wave 3, B2-C4] Stage built-in Q5 system apps (`package_manager_ui`, `app_manager_ui`)
    # directly from `app-lgx` (untouched format-1 view stubs + `<view>/` Q5 folders + backends;
    # ZERO legacy Stage 2 `mkEmbeddedUiApp` / `basecamp-app.cbor`).
    ${pkgs.lib.optionalString (builtInQ5Apps != []) ''
      mkdir -p "$out/share/logos-basecamp/builtins"
    ''}
    ${pkgs.lib.concatMapStringsSep "\n" (appDir: ''
      if [ -d "${appDir}/lib/logos-core" ]; then
        cp -L "${appDir}/lib/logos-core/"* "$out/lib/logos-core/"
        chmod u+w "$out/lib/logos-core/"*
      fi
      if [ -d "${appDir}/share/logos-basecamp/builtins" ]; then
        cp -RP "${appDir}/share/logos-basecamp/builtins/." "$out/share/logos-basecamp/builtins/"
        chmod -R u+w "$out/share/logos-basecamp/builtins"
      fi
    '') builtInQ5Apps}

    # [B2 Wave 3] Stage all 8 real multi-module Q5 `.lgx` packages (from `app-lgx`) so the bundle
    # carries every verified Q5 app archive without raw ELF exposure to `patchelf` / `glibc-gate`.
    ${pkgs.lib.optionalString (preinstalledQ5Apps != []) ''
      mkdir -p "$out/share/logos-basecamp/preinstalled"
    ''}
    ${pkgs.lib.concatMapStringsSep "\n" (pkgQ5: ''
      lgxFound=0
      for lgx in "${pkgQ5}"/*.lgx; do
        [ -f "$lgx" ] || continue
        cp -L "$lgx" "$out/share/logos-basecamp/preinstalled/$(basename "$lgx")"
        chmod 0644 "$out/share/logos-basecamp/preinstalled/$(basename "$lgx")"
        lgxFound=$((lgxFound + 1))
      done
      [ "$lgxFound" -eq 1 ] || { echo "FATAL: expected exactly 1 .lgx in ${pkgQ5}, got $lgxFound" >&2; exit 1; }
    '') preinstalledQ5Apps}

    # Enforce ZERO Stage 2 `basecamp-app.cbor` files in B1/B2 bundle!
    if find "$out" -name 'basecamp-app.cbor' | grep -q .; then
      echo "FATAL: Stage 2 basecamp-app.cbor leaked into B1/B2 bundle!" >&2
      find "$out" -name 'basecamp-app.cbor' >&2
      exit 1
    fi

    # Stage spdlog/fmt/yaml-cpp in `lib/` (consistent with Stage-2 flat lib dir for link-gate).
    for libdir in "${pkgs.yaml-cpp}/lib" "${pkgs.spdlog}/lib" "${pkgs.fmt}/lib"; do
      for f in "$libdir"/*.${ext}*; do
        [ -e "$f" ] && cp -aL "$f" "$out/lib/" 2>/dev/null || true
      done
    done

    # 6. Embedder name, desktop metadata, and single-source BLAKE3-256 shell digest (`G1270`, `G1222`).
    printf 'Logos Basecamp\n' > "$out/bin/embedder-name.txt"
    python3 "${src}/scripts/write-shell-digest.py" \
      --shell-lib "$out/lib/logos-core/libbasecamp_shell.${ext}" \
      --trusted-native-out "$out/bin/trusted-native.list" \
      --embedder-module-out "$out/bin/embedder-module" \
      --digest-json-out "$out/share/logos-basecamp/shell-digest.json" \
      --link-root "$out/share/logos-basecamp/contracts/basecamp_shell_link.root" \
      --consent-root "$out/share/logos-basecamp/contracts/consent_prompt.root" \
      --shell-root "$out/share/logos-basecamp/contracts/basecamp_shell.root"

    ${pkgs.lib.optionalString stdenv.isDarwin ''
      # [B1-B, G1266] Ensure plain backend host `logos-module-host` has ZERO reference to `liblcn_qml_adapter`.
      if otool -L "$out/libexec/logos-core/logos-module-host" | grep -q "liblcn_qml_adapter"; then
        echo "Error: logos-module-host references liblcn_qml_adapter" >&2; exit 1
      fi
    ''}

    ${pkgs.lib.optionalString isLinux ''
      mkdir -p "$out/share/applications" "$out/share/icons/hicolor/256x256/apps"
      if [ -f "${src}/assets/logos-basecamp.desktop" ]; then
        cp "${src}/assets/logos-basecamp.desktop" "$out/share/applications/"
      fi
      if [ -f "${src}/app/icons/logos.png" ]; then
        cp "${src}/app/icons/logos.png" "$out/share/icons/hicolor/256x256/apps/logos-basecamp.png"
      fi
    ''}
    ${pkgs.lib.optionalString (isLinux && !useFormB) ''
      # [G1159, B1-A] Enforce zero Qt Widgets in `lcn-qt-view-host`!
      ''${READELF:-readelf} -d "$out/bin/lcn-qt-view-host" | grep NEEDED > lcn-qt-view-host-needed.txt
      grep -E 'libQt6Quick\.so' lcn-qt-view-host-needed.txt > /dev/null
      if grep -E 'libQt6(Quick)?Widgets' lcn-qt-view-host-needed.txt; then
        echo "Error: lcn-qt-view-host links Qt Widgets" >&2; exit 1
      fi
    ''}
    ${pkgs.lib.optionalString isLinuxFormB ''
      # [LFB-C2] Linux Form B (non-Wayland shared host group `"ui"`):
      #   1. ZERO `lcn-qt-view-host` binary;
      #   2. `lcn-qt-host` exports `lcn_form_b_host_v1` and links ZERO Wayland;
      #   3. `libbasecamp_shell.so` links ZERO Wayland!
      ! test -e "$out/bin/lcn-qt-view-host"
      ''${NM:-nm} -D "$out/bin/lcn-qt-host" | grep -E 'T _*lcn_form_b_host_v1' > /dev/null
      if ''${READELF:-readelf} -d "$out/bin/lcn-qt-host" | grep -i wayland; then
        echo "Error: Form B lcn-qt-host links Wayland" >&2; exit 1
      fi
      if ''${READELF:-readelf} -d "$out/lib/logos-core/libbasecamp_shell.so" | grep -i wayland; then
        echo "Error: Form B libbasecamp_shell.so links Wayland" >&2; exit 1
      fi
    ''}

    runHook postInstall
  '';
}

# Builds the cut-over Linux Phase 5 Stage `B1-A` Logos Basecamp application (`G1260`–`G1271`, `B1A-R1`, `B1A-R2`):
#   - `bin/LogosBasecamp` = lightweight zero-Qt launcher (`launcherPkg`)
#   - `bin/lcn-qt-host` + `bin/lcn-qt-view-host` + `libexec/lcn-qt-host/liblcn_qml_adapter.so`
#   - `lib/logos-core/libbasecamp_shell.so` (real `Window` + `MainUIBackend` + `FormAViewManager` + `ConsentPromptService` + `ViewPackageVerifier`)
#   - `plugins/main_ui/main_ui.so` = `mainUIPluginShell` (ZERO duplicate `Logos::DesignSystem`, `[B2-C2]`)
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
, httpsFetchModule ? null
, intentsModule ? null
, preinstalledApps ? []
}:

let
  stdenv = common.stdenv;
  ext = if stdenv.hostPlatform.isDarwin then "dylib" else "so";
in
stdenv.mkDerivation {
  pname = "logos-basecamp";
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
      ++ pkgs.lib.optionals stdenv.isLinux [ pkgs.qt6.qtwayland ];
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

    # 2. `lcn-qt-host`, `lcn-qt-view-host`, and `liblcn_qml_adapter`.
    cp -L "${qtHostPkg}/bin/lcn-qt-host" "$out/bin/lcn-qt-host"
    cp -L "${qtHostPkg}/bin/lcn-qt-view-host" "$out/bin/lcn-qt-view-host"
    chmod 0755 "$out/bin/lcn-qt-host" "$out/bin/lcn-qt-view-host"
    cp -L "${qtHostPkg}/libexec/lcn-qt-host/liblcn_qml_adapter.${ext}" \
      "$out/libexec/lcn-qt-host/liblcn_qml_adapter.${ext}"

    # 3. Real `libbasecamp_shell.so` + contracts (including `qt_view_config.configuration-declaration.cbor`).
    cp -L "${shellModule}/lib/logos-core/libbasecamp_shell.${ext}" \
      "$out/lib/logos-core/libbasecamp_shell.${ext}"
    chmod u+w "$out/lib/logos-core/libbasecamp_shell.${ext}"
    cp -L "${shellModule}/share/logos-basecamp/contracts/"* "$out/share/logos-basecamp/contracts/"

    # 4. Privilege-free `main_ui.so` built with `BASECAMP_LINK_DESIGN_SYSTEM=OFF` (`B2-C2`).
    cp -L "${mainUIPluginShell}/plugins/main_ui/main_ui.${ext}" "$out/plugins/main_ui/main_ui.${ext}"

    # 5. Stage `logosd`, `logosctl`, `libexec/logos-core/*`, `lib/logos-core/*`, `share/logos-core/*`.
    cp -L "${logosdPkg}/bin/logosd" "$out/bin/logosd"
    cp -L "${logosctlPkg}/bin/logosctl" "$out/bin/logosctl"
    chmod 0755 "$out/bin/logosd" "$out/bin/logosctl"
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

    # Stage spdlog/fmt/yaml-cpp in `lib/` (consistent with Stage-2 flat lib dir for link-gate).
    for libdir in "${pkgs.yaml-cpp}/lib" "${pkgs.spdlog}/lib" "${pkgs.fmt}/lib"; do
      for f in "$libdir"/*.${ext}*; do
        [ -e "$f" ] && cp -aL "$f" "$out/lib/" 2>/dev/null || true
      done
    done

    # 6. Embedder name, desktop metadata, and single-source BLAKE3-256 shell digest (`G1270`).
    printf 'Logos Basecamp\n' > "$out/bin/embedder-name.txt"
    python3 "${src}/scripts/write-shell-digest.py" \
      --shell-lib "$out/lib/logos-core/libbasecamp_shell.${ext}" \
      --trusted-native-out "$out/bin/trusted-native.list" \
      --digest-json-out "$out/share/logos-basecamp/shell-digest.json" \
      --link-root "$out/share/logos-basecamp/contracts/basecamp_shell_link.root" \
      --consent-root "$out/share/logos-basecamp/contracts/consent_prompt.root" \
      --shell-root "$out/share/logos-basecamp/contracts/basecamp_shell.root"

    ${pkgs.lib.optionalString stdenv.isLinux ''
      mkdir -p "$out/share/applications" "$out/share/icons/hicolor/256x256/apps"
      if [ -f "${src}/assets/logos-basecamp.desktop" ]; then
        cp "${src}/assets/logos-basecamp.desktop" "$out/share/applications/"
      fi
      if [ -f "${src}/app/icons/logos.png" ]; then
        cp "${src}/app/icons/logos.png" "$out/share/icons/hicolor/256x256/apps/logos-basecamp.png"
      fi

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

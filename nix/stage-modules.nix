# What the packages of all systems stage in the same way, as shell text for a build with `$out` and `set -e`: the two modules
# from repositories of their own, the built-in apps and the `.lgx` files. `ext`: so, dylib or dll. One that is given has to
# be whole: a file that is missing stops the build.
{ lib, ext, httpsFetchModule ? null, intentsModule ? null, builtInQ5Apps ? [ ], preinstalledQ5Apps ? [ ] }:
''
  mkdir -p "$out/lib/logos-core"
  ${lib.optionalString (httpsFetchModule != null) ''
    cp -L "${httpsFetchModule}/lib/liblogos_https_fetch_module.${ext}" "$out/lib/logos-core/"
    cp -L "${httpsFetchModule}/configuration-declaration.cbor" \
      "$out/lib/logos-core/logos_https_fetch_module.configuration-declaration.cbor"
    cp -L "${httpsFetchModule}/https_fetch_module.lcnbd" "$out/lib/logos-core/logos_https_fetch_module.lcnbd"
  ''}
  ${lib.optionalString (intentsModule != null) ''
    cp -L "${intentsModule}/lib/liblogos_intents_module.${ext}" "$out/lib/logos-core/"
    cp -L "${intentsModule}/share/logos-core/configuration-declaration.cbor" \
      "$out/lib/logos-core/logos_intents_module.configuration-declaration.cbor"
    cp -L "${intentsModule}/intents_module.lcnbd" "$out/lib/logos-core/logos_intents_module.lcnbd"
    cp -L "${intentsModule}/intents_module.root" "$out/lib/logos-core/logos_intents_module.root"
  ''}

  # [B2 Wave 3, B2-C4] Built-in Q5 system apps (`package_manager_ui`, `app_manager_ui`) directly from `app-lgx` (untouched
  # format-1 view stubs + `<view>/` Q5 folders + backends; ZERO legacy Stage 2 `mkEmbeddedUiApp` / `basecamp-app.cbor`).
  ${lib.concatMapStringsSep "\n" (appDir: ''
    mkdir -p "$out/share/logos-basecamp/builtins"
    cp -L "${appDir}/lib/logos-core/"* "$out/lib/logos-core/"
    chmod u+w "$out/lib/logos-core/"*
    cp -RP "${appDir}/share/logos-basecamp/builtins/." "$out/share/logos-basecamp/builtins/"
    chmod -R u+w "$out/share/logos-basecamp/builtins"
  '') builtInQ5Apps}

  # [B2 Wave 3] The real multi-module Q5 `.lgx` packages (from `app-lgx`), so that the bundle carries every verified Q5 app
  # archive without raw ELF exposure to `patchelf` / `glibc-gate`.
  ${lib.concatMapStringsSep "\n" (pkgQ5: ''
    mkdir -p "$out/share/logos-basecamp/preinstalled"
    lgxFound=0
    for lgx in "${pkgQ5}"/*.lgx; do
      [ -f "$lgx" ] || continue
      cp -L "$lgx" "$out/share/logos-basecamp/preinstalled/$(basename "$lgx")"
      chmod 0644 "$out/share/logos-basecamp/preinstalled/$(basename "$lgx")"
      lgxFound=$((lgxFound + 1))
    done
    [ "$lgxFound" -eq 1 ] || { echo "FATAL: expected exactly 1 .lgx in ${pkgQ5}, got $lgxFound" >&2; exit 1; }
  '') preinstalledQ5Apps}
''

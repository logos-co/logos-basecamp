{
  description = "Logos Basecamp — Qt6 desktop host shell on logos-core-nim";

  inputs = {
    logos-sdk-common.url = "github:logos-co/logos-sdk-common/c38d1503e55884950caa6f3179025ba713ceba78";

    # [G1142, G1159; G1210-G1219; Q4] logos-qt-host: the guard library (`LcnQt::guard`, `LcnQt::guard_widgets`),
    # Form A & Form B embedder (`LcnQt::embed`), Qt-free View Kit (`lcn-view-kit`), Qt host programs
    # (`lcn-qt-host`, `lcn-qt-view-host`), and `hostPkgs` (release-26.11, Qt 6.12.1).
    # Root nixpkgs follows it, never the reverse; its `logos-core-nim` follows ours so `logosd` and
    # `lcn-qt-host` share the exact post-C3 `carrier.cddl` digest (`b1a-shell-module-code-review.md`).
    # So do the SDK and the common package: its programs never keep a route with another SDK than the shell.
    logos-qt-host = {
      url = "github:logos-co/logos-qt-host/bff73c4c9ecf5a0f8df2bf5e7f8c51020deeea98";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };
    nixpkgs.follows = "logos-qt-host/nixpkgs";

    # [G1170-G1173] Interface contracts for deployment UI (`consent_prompt`).
    logos-ui-contracts = {
      url = "github:logos-co/logos-ui-contracts/2d2c3f036cf9a29939c37603e9fc5ab6593ab0f5";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
    };

    logos-sdk-cpp = {
      url = "github:logos-co/logos-sdk-cpp/57a920ff827bf640c9af0016dd66e86470f574bc";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
    };

    # Logos Core (C1 + C2 + C3 + G1248 + WS6-1 direct_static + Stage R-A view-host-sandbox removal).
    logos-core-nim = {
      url = "github:logos-co/logos-core-nim/79721e63b8f2967d923bfa21fed11a4c7e62d386";
    };

    logosd-nim = {
      url = "github:logos-co/logosd-nim/58cb9c43a3221fa987607bdb87d313bd51778ca3";
      inputs.logos-core-nim.follows = "logos-core-nim";
    };

    # Headers and a contract only (view_cbor): nothing compiled enters Basecamp's process, so it stays
    # on logos-sdk-common's nixpkgs, and the six UI apps that follow it are unchanged.
    logos-view-module = {
      url = "github:logos-co/logos-view-module/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    # Its static libraries link Qt and go into Basecamp's process, so on hostPkgs (q1 item 5 plan §3).
    # The UI apps' module builder reads only its source (logos-view-module-runtime-v2), which this
    # does not change.
    logos-view-module-runtime = {
      url = "github:logos-co/logos-view-module-runtime/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    # Two instances of one input (q1 item 5 plan §9.1; Fable's plan review §1): Package Manager UI and
    # App Manager UI link this one's compiled archive into their backends, which run in
    # logos-module-host, outside Basecamp's process, so it keeps logos-sdk-common's nixpkgs;
    # basecamp-installer-common-qt, the same URL at the same revision on hostPkgs, is the one Basecamp
    # links (BasecampInstaller::qt and ::core). No recipe is copied. The check `installer-revisions`
    # holds both locked revisions equal.
    basecamp-installer-common = {
      url = "github:logos-co/basecamp-installer-common/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-view-module.follows = "logos-view-module";
    };

    basecamp-installer-common-qt = {
      url = "github:logos-co/basecamp-installer-common/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-view-module.follows = "logos-view-module";
      # Its own test inputs: the first instance's, so the lock holds one copy of each.
      inputs.intents-module.follows = "basecamp-installer-common/intents-module";
      inputs.logos-core-nim.follows = "basecamp-installer-common/logos-core-nim";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    https-fetch-module = {
      url = "github:logos-co/https-fetch-module/main";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    logos-intents-module = {
      url = "github:dlipicar/logos-intents-module/logos-core-nim";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    logos-module-builder = {
      url = "github:logos-co/logos-module-builder/87f8ac1dfc06168d225a6e1821dfd0720fd7a4a3";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-qt-host.follows = "logos-qt-host";
      inputs.logos-view-module-v2.follows = "logos-view-module";
      inputs.logos-view-module-runtime-v2.follows = "logos-view-module-runtime";
    };

    logos-package-manager-ui = {
      url = "github:dlipicar/logos-package-manager-ui/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
      inputs.basecamp-installer-common.follows = "basecamp-installer-common";
    };

    logos-app-manager-ui = {
      url = "github:dlipicar/logos-app-manager-ui/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
      inputs.basecamp-installer-common.follows = "basecamp-installer-common";
    };

    logos-storage-ui = {
      url = "github:dlipicar/logos-storage-ui/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-delivery-demo = {
      url = "github:dlipicar/logos-delivery-demo/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
      inputs.logos-ui-contracts.follows = "logos-ui-contracts";
    };

    logos-chat-ui = {
      url = "github:dlipicar/logos-chat-ui/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-design-system.follows = "logos-design-system";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-blockchain-ui = {
      url = "github:dlipicar/logos-blockchain-ui/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
      inputs.intents-module.follows = "logos-intents-module";
    };

    openmetrics-ui = {
      url = "github:dlipicar/openmetrics-ui/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-lez-wallet-ui = {
      url = "github:dlipicar/logos-execution-zone-wallet-ui/logos-core-nim";
      inputs.nixpkgs.follows = "logos-sdk-common/nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
      inputs.logos-ui-contracts.follows = "logos-ui-contracts";
      inputs.intents-module.follows = "logos-intents-module";
    };

    logos-nix = {
      url = "github:logos-co/logos-nix/6e0f4a7120fced10829b0b3a698ff619a11d4605";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    logos-design-system = {
      url = "github:logos-co/logos-design-system/8ddc2ba453724ac48c589e990063fc3bd79925b9";
      inputs.logos-nix.follows = "logos-nix";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    logos-qt-mcp = {
      url = "github:logos-co/logos-qt-mcp/89d1d498d37700ccdc864fe93cd98ec840f95ffb";
      inputs.logos-nix.follows = "logos-nix";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    nix-bundle-dir = {
      url = "github:logos-co/nix-bundle-dir/66d7f61792c4be0b7e3e6b9890dc1d58f52a4beb";
      inputs.logos-nix.follows = "logos-nix";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    nix-bundle-appimage = {
      url = "github:logos-co/nix-bundle-appimage/677e6fce32369016a405d4129d2d0598d35d03ba";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    nix-bundle-macos-app = {
      url = "github:logos-co/nix-bundle-macos-app/3cf5c5941a791c1935acecfb4761f42941115b90";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.nix-bundle-dir.follows = "nix-bundle-dir";
    };
  };

  nixConfig = {
    extra-substituters = [ "https://cache.nix.logos.co/public" ];
    extra-trusted-public-keys = [ "public:zaDAOkd+E3cQyFm9J7qejQYd9HoLJc1SJvnk68hNWeI=" ];
  };

  outputs =
    { self
    , nixpkgs
    , logos-sdk-common
    , logos-sdk-cpp
    , logos-core-nim
    , logosd-nim
    , logos-view-module
    , logos-view-module-runtime
    , logos-qt-host
    , logos-ui-contracts
    , basecamp-installer-common
    , basecamp-installer-common-qt
    , https-fetch-module
    , logos-intents-module
    , logos-module-builder
    , logos-package-manager-ui
    , logos-app-manager-ui
    , logos-storage-ui
    , logos-chat-ui
    , logos-delivery-demo
    , logos-blockchain-ui
    , openmetrics-ui
    , logos-lez-wallet-ui
    , logos-nix
    , logos-design-system
    , logos-qt-mcp
    , nix-bundle-dir
    , nix-bundle-appimage
    , nix-bundle-macos-app
    }:
    let
      inherit (nixpkgs) lib;
      systems = [ "aarch64-darwin" "x86_64-linux" "aarch64-linux" ];
      revOf = input: input.rev or input.dirtyRev or "dirty";

      # `basecamp`: the commit that a build names as its own.
      buildInfoOf = basecamp: {
        version = if builtins.pathExists ./VERSION
          then lib.removeSuffix "\n" (builtins.readFile ./VERSION)
          else if (basecamp ? rev) then "pre-release-${builtins.substring 0 7 basecamp.rev}" else "";
        commits = [
          { name = "logos-basecamp"; commit = revOf basecamp; }
          { name = "logos-sdk-common"; commit = revOf logos-sdk-common; }
          { name = "logos-sdk-cpp"; commit = revOf logos-sdk-cpp; }
          { name = "logos-core-nim"; commit = revOf logos-core-nim; }
          { name = "logosd-nim"; commit = revOf logosd-nim; }
          { name = "logos-view-module"; commit = revOf logos-view-module; }
          { name = "logos-view-module-runtime"; commit = revOf logos-view-module-runtime; }
          { name = "basecamp-installer-common"; commit = revOf basecamp-installer-common; }
          { name = "https-fetch-module"; commit = revOf https-fetch-module; }
          { name = "logos-intents-module"; commit = revOf logos-intents-module; }
          { name = "logos-design-system"; commit = revOf logos-design-system; }
        ];
      };
      buildInfo = buildInfoOf self;
      # [G1481] What the checks build names no commit, or each commit would build it again, one that only touches a test too.
      # A release's checks run on what is released.
      noCommit = "0000000000000000000000000000000000000000";
      checksInfo = if builtins.pathExists ./VERSION then buildInfo else buildInfoOf { rev = noCommit; };

      # The catalogue of the test of what the apps ask, also for Windows.
      intentsE2ECatalogOf = { system, ... }@args: import ./nix/intents-e2e-catalog.nix ({
        mkLogosAppLgxPackage = logos-module-builder.lib.mkLogosAppLgxPackageFor system;
        intentsClientHeaders = basecamp-installer-common.packages.${system}.clientHeaders;
        uiContracts = logos-ui-contracts;
        intentsRoot = lib.trim (builtins.readFile "${logos-app-manager-ui}/contracts/generated/intents_module.root");
      } // removeAttrs args [ "system" ]);

      forAllSystems = f: lib.mapAttrs (_: f) perSystem;
      perSystem = lib.genAttrs systems (system:
        let
          # [G1142] hostPkgs: root nixpkgs follows logos-qt-host's, and this asserts its Qt.
          pkgs = logos-qt-host.lib.hostPkgsFor system;
          # [G1202, B1A-R2, LFB-C3] On Linux every bundle (bin-bundle-dir, the mock bundle, the AppImage) goes through
          # nix/glibc-repoint.nix (Ubuntu 26.04 glibc 2.43 floor) AND re-seals `trusted-native.list` +
          # `shell-digest.json` AFTER all `patchelf` / `glibc-repoint` mutations on `libbasecamp_shell.so`!
          # For Linux Form B (`stripWayland = true`), also strip the Wayland client plugins & libs that
          # `nix-bundle-dir`'s generic `qtApp` bundler copies unconditionally on Linux.
          # [G1481] All of it in one derivation, since each one keeps a whole copy of the bundle. It is a runCommand: a normal
          # derivation's fixup phase would strip the files and shrink their rpaths.
          dirBundlerWith = { stripWayland ? false }: drv:
            let
              rawBundle = nix-bundle-dir.bundlers.${system}.qtApp drv;
              repoint = import ./nix/glibc-repoint.nix { inherit pkgs; };
              ext = if pkgs.stdenv.isDarwin then "dylib" else "so";
            in
            pkgs.runCommand "${rawBundle.name}-sealed" {
              nativeBuildInputs = [ pkgs.b3sum pkgs.python3 ] ++ pkgs.lib.optionals pkgs.stdenv.isLinux repoint.nativeBuildInputs;
              passthru.unrepointed = rawBundle;
              meta.mainProgram = "LogosBasecamp";
            } ''
              set -euo pipefail
              cp -a ${rawBundle} "$out"
              chmod -R u+w "$out"
              ${pkgs.lib.optionalString (pkgs.stdenv.isLinux && stripWayland) ''
                rm -rf \
                  "$out"/lib/qt/plugins/platforms/libqwayland*.so \
                  "$out"/lib/qt/plugins/wayland-* \
                  "$out"/lib/qt/plugins/platformthemes/libqgtk3.so \
                  "$out"/lib/libQt6Wayland*.so* \
                  "$out"/lib/libQt6WlShellIntegration*.so* \
                  "$out"/lib/libwayland-*.so* \
                  "$out"/lib/libgtk-3.so* \
                  "$out"/lib/libgdk-3.so*
              ''}
              ${pkgs.lib.optionalString pkgs.stdenv.isLinux repoint.script}
              if [ -f "$out/lib/logos-core/libbasecamp_shell.${ext}" ]; then
                ${pkgs.lib.optionalString pkgs.stdenv.isLinux ''
                  # Unwrap B1-A executables so `logosd` execs native ELFs directly (`lcn-qt-view-host`
                  # runs with empty `env`, zero `/bin/sh` wrapper, zero `QT_QPA_PLATFORMTHEME`).
                  for binName in LogosBasecamp lcn-qt-host lcn-qt-view-host logosd logosctl lcn-pkg own-rules-reader; do
                    if [ -f "$out/bin/.$binName.elf" ]; then
                      mv -f "$out/bin/.$binName.elf" "$out/bin/$binName"
                      chmod 0755 "$out/bin/$binName"
                    fi
                  done
                  # `HostPaths` in `lcn-qt-host` / `lcn-qt-view-host` resolves bundle-local Qt assets at
                  # `<prefix>/lib/qt-6/{plugins,qml}` (and adds them to Landlock RO rules).
                  if [ -d "$out/lib/qt" ] && [ ! -e "$out/lib/qt-6" ]; then
                    ln -s qt "$out/lib/qt-6"
                  fi
                  # [B2 Wave 3, G1202] Expose `libexec/lcn-qt-host/liblcn_qml_adapter.so` in `lib/`
                  # via a bundle-internal relative symlink so `host-sonames-gate` verifies that every
                  # untouched format-1 `.view.so` stub's sole `DT_NEEDED` (`liblcn_qml_adapter.so`,
                  # loaded RTLD_GLOBAL by `lcn-qt-view-host` before `dlopen`) is carried in the bundle.
                  if [ -f "$out/libexec/lcn-qt-host/liblcn_qml_adapter.so" ] && [ ! -e "$out/lib/liblcn_qml_adapter.so" ]; then
                    ln -s ../libexec/lcn-qt-host/liblcn_qml_adapter.so "$out/lib/liblcn_qml_adapter.so"
                  fi
                ''}
                # [B2 Wave 3, STUB-FORMAT.md §6.1] Restore untouched format-1 view stubs from `${drv}`
                # after `nix-bundle-dir` so `patchelf` / `install_name_tool` never alters a built-in Q5 stub's BLAKE3-256!
                if [ -d "${drv}/share/logos-basecamp/builtins" ]; then
                  while IFS= read -r -d "" stub; do
                    rel="''${stub#${drv}/}"
                    mkdir -p "$(dirname "$out/$rel")"
                    cp -f "$stub" "$out/$rel"
                    chmod 0644 "$out/$rel"
                  done < <(find "${drv}/share/logos-basecamp/builtins" -type f -name 'lib*.view.*' -print0)
                fi
                python3 ${./scripts/write-shell-digest.py} \
                  --shell-lib "$out/lib/logos-core/libbasecamp_shell.${ext}" \
                  --trusted-native-out "$out/bin/trusted-native.list" \
                  --embedder-module-out "$out/bin/embedder-module" \
                  --digest-json-out "$out/share/logos-basecamp/shell-digest.json" \
                  --link-root "$out/share/logos-basecamp/contracts/basecamp_shell_link.root" \
                  --consent-root "$out/share/logos-basecamp/contracts/consent_prompt.root" \
                  --shell-root "$out/share/logos-basecamp/contracts/basecamp_shell.root"
              fi
            '';
        in
        {
          inherit system pkgs;
          logosSdkCpp = logos-sdk-cpp.packages.${system}.logos-sdk-cpp;
          logosViewModule = logos-view-module.packages.${system}.logos-view-module;
          logosViewModuleRuntime = logos-view-module-runtime.packages.${system}.logos-view-module-runtime;
          basecampInstallerCommon = basecamp-installer-common-qt.packages.${system}.qt;
          # [G1159] The QML sandbox, the window guard, the trusted-dialog helper and the resource checks.
          lcnQtGuard = logos-qt-host.packages.${system}.lcn-qt-guard;
          lcnRouteKeeper = logos-qt-host.packages.${system}.lcn-route-keeper;
          lcnQtHost = logos-qt-host.packages.${system}.default;
          lcnViewKit = logos-qt-host.packages.${system}.lcn-view-kit;
          qtHostPkg = logos-qt-host.packages.${system}.qt-host;
          # [Q4, B1-B] `LcnQt::embed` is cross-platform (Form B on all OSes + Form A on Linux).
          lcnQtEmbed = logos-qt-host.packages.${system}.lcn-qt-embed;
          lcnQtEmbedFormB = logos-qt-host.packages.${system}.lcn-qt-embed-form-b;
          lcnCommonPkg = logos-sdk-common.packages.${system}.lcn-common;
          logosCppGenPkg = logos-sdk-cpp.packages.${system}.cppGen;
          uiContractsPkg = logos-ui-contracts.packages.${system}.default;
          logosdPkg = logosd-nim.packages.${system}.logosd;
          logosctlPkg = logosd-nim.packages.${system}.logosctl;
          # Reads the person's own access rules (`own-changes`) for the launcher. The Windows package has the same one.
          ownRulesReader = logosd-nim.packages.${system}.own-rules-reader;
          lcnPkg = logos-core-nim.packages.${system}.lcn-pkg;
          httpsFetchModule = https-fetch-module.packages.${system}.default;
          intentsModule = logos-intents-module.packages.${system}.default;
          appPackageManagerUi = logos-package-manager-ui.packages.${system}.default;
          appAppManagerUi = logos-app-manager-ui.packages.${system}.default;
          appStorageUi = logos-storage-ui.packages.${system}.default;
          appChatUi = logos-chat-ui.packages.${system}.default;
          appDeliveryDemo = logos-delivery-demo.packages.${system}.default;
          appBlockchainUi = logos-blockchain-ui.packages.${system}.default;
          appOpenmetricsUi = openmetrics-ui.packages.${system}.default;
          # [B2 Wave 3, G1280] Multi-module Q5 `qt-host.presentation.2` `.lgx` packages (`app-lgx`).
          appPackageManagerUiQ5 = logos-package-manager-ui.packages.${system}.app-lgx;
          appAppManagerUiQ5 = logos-app-manager-ui.packages.${system}.app-lgx;
          appStorageUiQ5 = logos-storage-ui.packages.${system}.app-lgx;
          appChatUiQ5 = logos-chat-ui.packages.${system}.app-lgx;
          appDeliveryDemoQ5 = logos-delivery-demo.packages.${system}.app-lgx;
          appBlockchainUiQ5 = logos-blockchain-ui.packages.${system}.app-lgx;
          appOpenmetricsUiQ5 = openmetrics-ui.packages.${system}.app-lgx;
          appLezWalletUiQ5 = logos-lez-wallet-ui.packages.${system}.app-lgx;
          installerClientHeaders = basecamp-installer-common.packages.${system}.clientHeaders;
          logosDesignSystem = logos-design-system.packages.${system}.default;
          logosQtMcp = logos-qt-mcp.packages.${system}.default;
          dirBundler = dirBundlerWith { };
          dirBundlerFormB = dirBundlerWith { stripWayland = true; };
        }
      );

      # All that the flake builds, with `buildInfo` in the app.
      partsWith = buildInfo: forAllSystems (
        { pkgs
        , system
        , logosSdkCpp
        , logosViewModule
        , logosViewModuleRuntime
        , basecampInstallerCommon
        , lcnQtGuard
        , lcnRouteKeeper
        , lcnQtHost
        , lcnViewKit
        , qtHostPkg
        , lcnQtEmbed
        , lcnQtEmbedFormB
        , lcnCommonPkg
        , logosCppGenPkg
        , uiContractsPkg
        , logosdPkg
        , logosctlPkg
        , ownRulesReader
        , lcnPkg
        , httpsFetchModule
        , intentsModule
        , appPackageManagerUi
        , appAppManagerUi
        , appStorageUi
        , appChatUi
        , appDeliveryDemo
        , appBlockchainUi
        , appOpenmetricsUi
        , appPackageManagerUiQ5
        , appAppManagerUiQ5
        , appStorageUiQ5
        , appChatUiQ5
        , appDeliveryDemoQ5
        , appBlockchainUiQ5
        , appOpenmetricsUiQ5
        , appLezWalletUiQ5
        , installerClientHeaders
        , logosDesignSystem
        , logosQtMcp
        , dirBundler
        , dirBundlerFormB
        }:
        let
          common = import ./nix/default.nix { inherit pkgs; };
          sources = import ./nix/sources.nix { inherit lib; };
          src = sources.tests;

          mainUIPlugin = import ./nix/main-ui.nix {
            inherit pkgs common sources logosDesignSystem logosViewModuleRuntime lcnQtGuard;
          };

          mainUIPluginShell = import ./nix/main-ui.nix {
            inherit pkgs common sources logosDesignSystem logosViewModuleRuntime lcnQtGuard;
            linkDesignSystem = false;
          };

          shellModule = import ./nix/shell-module.nix {
            inherit pkgs common sources buildInfo logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnRouteKeeper lcnQtHost lcnViewKit lcnQtEmbed qtHostPkg;
            portable = false;
          };

          shellModulePortable = import ./nix/shell-module.nix {
            inherit pkgs common sources buildInfo logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnRouteKeeper lcnQtHost lcnViewKit lcnQtEmbed qtHostPkg;
            portable = true;
          };

          # [WS6-5, P6-C8, G1320] Static archive (`libbasecamp_shell_static.a`) for direct_static co-link.
          shellModuleStatic = import ./nix/shell-module.nix {
            inherit pkgs common sources buildInfo logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnRouteKeeper lcnQtHost lcnViewKit lcnQtEmbed qtHostPkg;
            portable = false;
            buildStatic = true;
          };

          launcherPkg = import ./nix/launcher.nix {
            inherit pkgs common sources buildInfo logosSdkCpp lcnQtHost;
          };

          # [LFB-C1..C4] Linux Form B (non-Wayland, shared `"ui"` host group matching macOS):
          # zero Qt6::WaylandCompositor, zero qtwayland, zero lcn-qt-view-host!
          shellModuleFormB = import ./nix/shell-module.nix {
            inherit pkgs common sources buildInfo logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnRouteKeeper lcnQtHost lcnViewKit qtHostPkg;
            lcnQtEmbed = lcnQtEmbedFormB;
            portable = false;
            useFormB = true;
          };

          shellModuleFormBPortable = import ./nix/shell-module.nix {
            inherit pkgs common sources buildInfo logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnRouteKeeper lcnQtHost lcnViewKit qtHostPkg;
            lcnQtEmbed = lcnQtEmbedFormB;
            portable = true;
            useFormB = true;
          };

          launcherPkgFormB = import ./nix/launcher.nix {
            inherit pkgs common sources buildInfo logosSdkCpp lcnQtHost;
            useFormB = true;
          };

          # Stages an LGX v1 built-in UI app (resources + ui/basecamp-app.cbor +
          # ui/<backend>.lcnbd + verified BLAKE3-256 artifacts.cbor) into plugins/<appId>/
          # so Basecamp's BuiltInApps anti-hijack check loads it directly from the app bundle,
          # and its backend's library into lib/logos-core/, where managed mode takes it as a
          # configured module (Fable's built-in-apps ruling: a configured view pair).
          mkEmbeddedUiApp = appId: backendName: uiPkg:
            pkgs.runCommand "embedded-ui-${appId}" { nativeBuildInputs = [ pkgs.python3 ]; } ''
              python3 - "${uiPkg}" "${appId}" "${backendName}" "$out/plugins/${appId}" "$out/lib/logos-core" <<'PY'
import os, shutil, sys
drv, app_id, backend, dst, libdst = sys.argv[1:6]
def dec(d, p=0):
    b = d[p]; p += 1; m, a = b >> 5, b & 31
    def ru(a, p):
        if a < 24: return a, p
        if a == 24: return d[p], p + 1
        if a == 25: return int.from_bytes(d[p:p+2], 'big'), p + 2
        if a == 26: return int.from_bytes(d[p:p+4], 'big'), p + 4
        return int.from_bytes(d[p:p+8], 'big'), p + 8
    if m == 0: return ru(a, p)
    if m == 1: v, p = ru(a, p); return -1 - v, p
    if m == 2: n, p = ru(a, p); return d[p:p+n], p + n
    if m == 3: n, p = ru(a, p); return d[p:p+n].decode('utf-8'), p + n
    if m == 4:
        n, p = ru(a, p); arr = []
        for _ in range(n): v, p = dec(d, p); arr.append(v)
        return arr, p
    if m == 5:
        n, p = ru(a, p); mp = {}
        for _ in range(n): k, p = dec(d, p); v, p = dec(d, p); mp[k] = v
        return mp, p
    return (False if a == 20 else True if a == 21 else None), p
def head(m, n):
    if n < 24: return bytes([(m << 5) | n])
    if n < 256: return bytes([(m << 5) | 24, n])
    if n < 65536: return bytes([(m << 5) | 25]) + n.to_bytes(2, 'big')
    return bytes([(m << 5) | 26]) + n.to_bytes(4, 'big')
def enc(v):
    if isinstance(v, bytes): return head(2, len(v)) + v
    if isinstance(v, str): b = v.encode('utf-8'); return head(3, len(b)) + b
    if isinstance(v, list): return head(4, len(v)) + b"".join(enc(x) for x in v)
    if isinstance(v, dict):
        it = sorted(((enc(k), enc(val)) for k, val in v.items()), key=lambda kv: (len(kv[0]), kv[0]))
        return head(5, len(it)) + b"".join(k + val for k, val in it)
    raise TypeError(type(v))

m, _ = dec(open(os.path.join(drv, "staged/manifest.cbor"), "rb").read())
v0 = m["variants"][0]
vdir = os.path.join(drv, "staged/variants", v0["id"])
os.makedirs(os.path.join(dst, "ui"), exist_ok=True)
records = []
libs = 0
for art in v0["artifacts"]:
    kind = art["kind"]
    rel = art["path"]
    src_f = os.path.join(vdir, rel)
    if kind == "module-binary":
        if art["id"] != backend:
            sys.exit(f"{app_id}: a module binary {art['id']} that is not its backend {backend}")
        os.makedirs(libdst, exist_ok=True)
        shutil.copy2(src_f, os.path.join(libdst, os.path.basename(rel)))
        libs += 1
        continue
    if kind == "resource" and rel.startswith("resources/"):
        out_rel = rel[len("resources/"):]
    elif art["id"] == "basecamp-app-meta":
        out_rel = "ui/basecamp-app.cbor"
    elif art["id"] == "backend-lcnbd":
        out_rel = f"ui/{backend}.lcnbd"
    else:
        continue
    out_f = os.path.join(dst, out_rel)
    os.makedirs(os.path.dirname(out_f), exist_ok=True)
    shutil.copy2(src_f, out_f)
    records.append({"id": art["id"], "kind": kind, "local_path": out_rel, "hash": art["hash"]})
if libs != 1:
    sys.exit(f"{app_id}: {libs} backend libraries, not one")
cfg_decl = os.path.join(drv, "share/logos-core/configuration-declaration.cbor")
if os.path.isfile(cfg_decl):
    shutil.copy2(cfg_decl, os.path.join(libdst, f"{backend}.configuration-declaration.cbor"))
records.sort(key=lambda r: r["id"])
with open(os.path.join(dst, "artifacts.cbor"), "wb") as f:
    f.write(enc(records))
PY
            '';

          embeddedBuiltInApps = [
            (mkEmbeddedUiApp "package_manager_ui" "package_manager_ui_backend" appPackageManagerUi)
            (mkEmbeddedUiApp "app_manager_ui" "app_manager_ui_backend" appAppManagerUi)
          ];

          stubPlatform =
            if system == "x86_64-linux" then "linux-x86_64"
            else if system == "aarch64-linux" then "linux-aarch64"
            else if system == "aarch64-darwin" then "darwin-arm64"
            else throw "unsupported system for Q5 stub platform: ${system}";
          mkQ5BuiltInApp = import ./nix/built-in-q5-app.nix {
            inherit pkgs lcnQtHost lcnViewKit stubPlatform;
            variant = if system == "aarch64-darwin" then "darwin-aarch64" else stubPlatform;
          };

          builtInQ5Apps = [
            (mkQ5BuiltInApp "package_manager_ui" "logos-package-manager-ui" "package_manager_ui_backend" "package_manager_ui_view" appPackageManagerUiQ5)
            (mkQ5BuiltInApp "app_manager_ui" "logos-app-manager-ui" "app_manager_ui_backend" "app_manager_ui_view" appAppManagerUiQ5)
          ];

          # [G1479] The apps that Basecamp comes without, as an offline catalogue.
          catalogue = import ./nix/catalogue {
            inherit pkgs lcnPkg lcnQtHost lcnViewKit stubPlatform;
            commit = revOf self;
            apps = [
              appStorageUiQ5
              appChatUiQ5
              appOpenmetricsUiQ5
              appBlockchainUiQ5
              appDeliveryDemoQ5
              appLezWalletUiQ5
            ];
          };

          appStage2 = import ./nix/app.nix {
            inherit pkgs common sources logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit qtHostPkg shellModule launcherPkg
                    logosDesignSystem logosdPkg logosctlPkg
                    httpsFetchModule intentsModule buildInfo logosQtMcp mainUIPlugin;
            preinstalledApps = embeddedBuiltInApps;
            enableInspector = false;
            useMockBackend = false;
          };

          # [B1A-R1, B1-B, B2 Wave 3] Cut over BOTH Linux (Form A) and macOS (Form B shared host group
          # `"ui"`) `app` / `appDistributed` to the module-shell with the two built-in Q5 apps,
          # while keeping Stage-2 as `app-stage2` (`D32` / `P6-C7`) until Stage R-B.
          app = import ./nix/app-b1.nix {
            inherit pkgs common sources qtHostPkg shellModule launcherPkg mainUIPluginShell
                    logosdPkg logosctlPkg lcnPkg ownRulesReader httpsFetchModule intentsModule
                    installerClientHeaders lcnViewKit builtInQ5Apps;
          };

          appInspector = import ./nix/app.nix {
            inherit pkgs common sources logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit qtHostPkg shellModule launcherPkg
                    logosDesignSystem logosdPkg logosctlPkg
                    httpsFetchModule intentsModule buildInfo logosQtMcp mainUIPlugin;
            preinstalledApps = embeddedBuiltInApps;
            enableInspector = true;
            useMockBackend = false;
          };

          appMock = import ./nix/app.nix {
            inherit pkgs common sources logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit qtHostPkg
                    logosDesignSystem buildInfo mainUIPlugin;
            enableInspector = false;
            useMockBackend = true;
          };

          appDistributed = import ./nix/app-b1.nix {
            inherit pkgs common sources qtHostPkg launcherPkg mainUIPluginShell
                    logosdPkg logosctlPkg lcnPkg ownRulesReader httpsFetchModule intentsModule
                    installerClientHeaders lcnViewKit builtInQ5Apps;
            shellModule = shellModulePortable;
          };

          appFormB = import ./nix/app-b1.nix {
            inherit pkgs common sources qtHostPkg mainUIPluginShell
                    logosdPkg logosctlPkg lcnPkg ownRulesReader httpsFetchModule intentsModule
                    installerClientHeaders lcnViewKit builtInQ5Apps;
            shellModule = shellModuleFormB;
            launcherPkg = launcherPkgFormB;
            useFormB = true;
          };

          appDistributedFormB = import ./nix/app-b1.nix {
            inherit pkgs common sources qtHostPkg mainUIPluginShell
                    logosdPkg logosctlPkg lcnPkg ownRulesReader httpsFetchModule intentsModule
                    installerClientHeaders lcnViewKit builtInQ5Apps;
            shellModule = shellModuleFormBPortable;
            launcherPkg = launcherPkgFormB;
            useFormB = true;
          };

          appMockPortable = import ./nix/app.nix {
            inherit pkgs common sources logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit qtHostPkg
                    logosDesignSystem buildInfo mainUIPlugin;
            portable = true;
            enableInspector = false;
            useMockBackend = true;
          };

          binBundleDir = dirBundler appDistributed;
          binBundleDirFormB = dirBundlerFormB appDistributedFormB;
          binBundleDirMock = dirBundler appMockPortable;

          symbolGate = import ./nix/symbol-gate.nix { inherit pkgs; appPkg = app; };
          symbolGateFormB = import ./nix/symbol-gate.nix { inherit pkgs; appPkg = appFormB; };
          symbolGateNegative = import ./nix/symbol-gate.nix {
            inherit pkgs; appPkg = app; negativeControl = true;
          };

          shellSingleImageGate = import ./nix/shell-single-image-gate.nix {
            inherit pkgs shellModule qtHostPkg lcnQtHost lcnViewKit;
            bundlePkg = app;
          };
          shellSingleImageGateBundle = import ./nix/shell-single-image-gate.nix {
            inherit pkgs qtHostPkg lcnQtHost lcnViewKit;
            shellModule = shellModulePortable;
            bundlePkg = binBundleDir;
            label = "bundle";
          };
          shellSingleImageGateFormB = import ./nix/shell-single-image-gate.nix {
            inherit pkgs qtHostPkg lcnQtHost lcnViewKit;
            shellModule = shellModuleFormB;
            bundlePkg = appFormB;
            useFormB = true;
            label = "form-b";
          };
          shellSingleImageGateBundleFormB = import ./nix/shell-single-image-gate.nix {
            inherit pkgs qtHostPkg lcnQtHost lcnViewKit;
            shellModule = shellModuleFormBPortable;
            bundlePkg = binBundleDirFormB;
            useFormB = true;
            label = "bundle-form-b";
          };
          shellSingleImageGateNegative = import ./nix/shell-single-image-gate.nix {
            inherit pkgs shellModule qtHostPkg lcnQtHost lcnViewKit;
            bundlePkg = app;
            negativeControl = true;
          };

          generatedCurrent = import ./nix/generated-current.nix {
            inherit pkgs;
            src = sources.contracts;
            lcnCommon = logos-sdk-common.packages.${system}.lcn-common;
            logosCppGen = logos-sdk-cpp.packages.${system}.cppGen;
            logosUiContracts = logos-ui-contracts.packages.${system}.default;
          };

          # [q1 item 5 plan §9.9, LFB-C2] Qt's QML debugger and preview stay off in what is released.
          qmlDebuggerTest = import ./nix/qml-debugger-test.nix {
            inherit pkgs;
            appPkg = appStage2;
            appPkgs = [ app appDistributed appStage2 ]
              ++ lib.optionals pkgs.stdenv.hostPlatform.isLinux [ appFormB appDistributedFormB ];
          };

          linkGate = import ./nix/link-gate.nix { inherit pkgs; bundlePkg = app; };
          linkGateFormB = import ./nix/link-gate.nix { inherit pkgs; bundlePkg = appFormB; };
          linkGateNegative = import ./nix/link-gate.nix {
            inherit pkgs; bundlePkg = app; negativeControl = true;
          };

          unitTests = import ./nix/unit-tests.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem lcnQtGuard qtHostPkg;
            lcnCommon = logos-sdk-common.packages.${system}.lcn-common;
            # [Fable's port review §3] A built-in app with a backend, and its package.
            builtInApp = builtins.head embeddedBuiltInApps;
            uiPackage = appPackageManagerUi;
            builtInAppId = "package_manager_ui";
          };

          b1UnitTests = import ./nix/b1-unit-tests.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime basecampInstallerCommon
                    lcnQtGuard lcnRouteKeeper lcnQtHost lcnViewKit lcnPkg lcnQtEmbed qtHostPkg
                    ownRulesReader logosctlPkg logosdPkg;
            routeKeeperTests = "${logos-qt-host}/route-keeper/tests";
          };

          b1E2ETest = import ./nix/b1-e2e-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit lcnPkg
                    logosdPkg logosctlPkg;
            appPkg = app;
            lcnCommon = logos-sdk-common.packages.${system}.lcn-common;
            logosCppGen = logos-sdk-cpp.packages.${system}.cppGen;
          };

          intentsE2ETestOf = args: import ./nix/intents-e2e-test.nix ({
            inherit pkgs;
            catalog = intentsE2ECatalogOf { inherit system pkgs lcnPkg appOpenmetricsUiQ5; };
          } // args);
          intentsE2ETest = intentsE2ETestOf { appPkg = app; };
          intentsFormBE2ETest = intentsE2ETestOf { appPkg = appFormB; name = "intents-form-b-e2e-test"; };

          launcherEndTest = import ./nix/launcher-end-test.nix { inherit pkgs; appPkg = app; };
          launcherEndFormBTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = appFormB; name = "launcher-end-form-b-test"; };
          launcherWaitsTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = app; name = "launcher-waits-test"; script = "launcher_waits"; };
          launcherViewsTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = app; name = "launcher-views-test"; script = "launcher_views"; };
          launcherRenewTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = app; name = "launcher-renew-test"; script = "launcher_renew"; };
          launcherOwnRulesTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = app; name = "launcher-own-rules-test"; script = "launcher_own_rules"; };
          ownRulesApps = import ./nix/own-rules-apps.nix {
            inherit pkgs lcnPkg;
            mkLogosAppLgxPackage = logos-module-builder.lib.mkLogosAppLgxPackageFor system;
            intentsClientHeaders = installerClientHeaders;
            uiContracts = logos-ui-contracts;
            intentsRoot = pkgs.lib.trim (builtins.readFile "${logos-app-manager-ui}/contracts/generated/intents_module.root");
          };
          launcherOwnRulesAppsTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = app; name = "launcher-own-rules-apps-test"; script = "launcher_own_rules_apps";
            args = [ "${ownRulesApps}" "${b1E2ETest.storeDriver}/bin/b1_store_driver" ]; };
          launcherWebInstallTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = app; name = "launcher-web-install-test"; script = "launcher_web_install";
            args = [ "${ownRulesApps}" "${b1E2ETest.storeDriver}/bin/b1_store_driver" ]; };
          launcherRenewFormBTest = import ./nix/launcher-end-test.nix {
            inherit pkgs; appPkg = appFormB; name = "launcher-renew-form-b-test"; script = "launcher_renew"; };

          b2E2ETest = import ./nix/b2-e2e-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit;
            inherit (catalogue) testCatalogue;
            appPkg = app;
          };

          b2FormBE2ETest = import ./nix/b2-form-b-e2e-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit;
            inherit (catalogue) testCatalogue;
            appPkg = appFormB;
          };

          offlineCatalogueE2ETest = import ./nix/offline-catalogue-e2e-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime basecampInstallerCommon
                    lcnQtGuard lcnQtHost lcnViewKit lcnQtEmbed qtHostPkg shellModuleStatic lcnPkg catalogue;
            inherit (b1E2ETest) storeDriver;
            appPkg = app;
          };

          qmlTests = import ./nix/qml-tests.nix {
            inherit pkgs common src logosSdkCpp logosViewModule
                    basecampInstallerCommon logosDesignSystem;
          };

          mockTests = import ./nix/mock-tests.nix { inherit pkgs src; };
          sandboxTest = import ./nix/sandbox-test.nix { inherit pkgs src logosViewModuleRuntime logosDesignSystem lcnQtGuard; };

          liveDaemonTest = import ./nix/live-daemon-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit logosdPkg logosctlPkg lcnPkg
                    httpsFetchModule intentsModule appOpenmetricsUi appDeliveryDemo;
            builtInApps = embeddedBuiltInApps;
          };

          phase5E2ETest = import ./nix/phase5-e2e-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost qtHostPkg lcnViewKit logosdPkg logosctlPkg lcnPkg
                    httpsFetchModule intentsModule
                    appPackageManagerUi appAppManagerUi appStorageUi
                    appDeliveryDemo appBlockchainUi appOpenmetricsUi;
          };

          # [WS6-5, P6-C8, G1320] Desktop `direct_static` multi-module C++20 co-link check.
          directStaticModules = import ./nix/direct-static-check.nix {
            inherit pkgs common src shellModuleStatic logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon lcnQtGuard lcnQtHost lcnViewKit lcnQtEmbed qtHostPkg;
            logosCoreNim = logos-core-nim;
            lcnCommon = lcnCommonPkg;
            logosCppGen = logosCppGenPkg;
          };
        in
        {
          default = app;
          app = app;
          app-stage2 = appStage2;
          app-inspector = appInspector;
          logos-qt-mcp = logosQtMcp;
          app-mock = appMock;
          main-ui-plugin = mainUIPlugin;
          main-ui-plugin-shell = mainUIPluginShell;
          shell-module = shellModule;
          launcher = launcherPkg;
          bin-bundle-dir = binBundleDir;
          bin-bundle-dir-mock = binBundleDirMock;

          symbol-gate = symbolGate;
          symbol-gate-negative = symbolGateNegative;
          shell-single-image-gate = shellSingleImageGate;
          shell-single-image-gate-bundle = shellSingleImageGateBundle;
          shell-single-image-gate-negative = shellSingleImageGateNegative;
          generated-current = generatedCurrent;
          link-gate = linkGate;
          link-gate-negative = linkGateNegative;
          qml-debugger-test = qmlDebuggerTest;
          unit-tests = unitTests;
          b1-unit-tests = b1UnitTests;
          # For launcher_own_rules_apps.py by hand on macOS.
          own-rules-apps = ownRulesApps;
          b1-store-driver = b1E2ETest.storeDriver;
          # [G1479] `make-catalogue` joins the `catalogue-stages` of all systems. `catalogue-key-release` is red, and no
          # release is built, while Basecamp has the test key.
          catalogue-stages = catalogue.stages;
          make-catalogue = catalogue.make;
          test-catalogue = catalogue.testCatalogue;
          catalogue-test = catalogue.test;
          catalogue-key-release = catalogue.releaseKey;
          qml-tests = qmlTests;
          mock-tests = mockTests;
          sandbox-test = sandboxTest;
          # [G1165] The port's evil_app is the library's, apart from each one's own files.
          evil-app-same = import ./nix/evil-app-same.nix { inherit pkgs; library = logos-qt-host; };
          live-daemon-test = liveDaemonTest;
          phase5-e2e-test = phase5E2ETest;
        }
        // lib.optionalAttrs pkgs.stdenv.isLinux {
          # Every way to quit the program without a shell (`app-mock`, `app-stage2`), and that the X is none of them [G1483].
          shutdown-test = import ./nix/shutdown-test.nix { inherit pkgs src logosQtMcp; appPkg = appInspector; };
          # [G1202] The Linux floor, Ubuntu 26.04: the gate over what ships, its controls, and the step's test.
          glibc-gate = import ./nix/glibc-gate.nix { inherit pkgs; bundle = binBundleDir; };
          glibc-gate-negative = import ./nix/glibc-gate.nix {
            inherit pkgs;
            controls = [
              {
                name = "the bundle before the step";
                dir = binBundleDir.unrepointed;
                expect = [ "GLIBC_2.44 libQt6Qml.so.6.12.1" "GLIBC_2.44 libsqlite3.so.3.54.1" ];
              }
              {
                name = "26.11's own sqlite";
                dir = lib.getLib pkgs.sqlite;
                expect = [ "GLIBC_2.44 libsqlite3.so.3.54.1" "GLIBC_2.44 libsqlite3.54.1.so" ];
              }
              {
                name = "version needs only the dynamic section shows";
                dir = pkgs.runCommand "libsqlite3-without-sections" { nativeBuildInputs = [ pkgs.python3 ]; } ''
                  mkdir -p $out/lib
                  python3 ${./nix/glibc-repoint-test.py} drop-sections \
                    ${lib.getLib pkgs.sqlite}/lib/libsqlite3.so.3.54.1 $out/lib/libsqlite3.so.3.54.1
                '';
                expect = [ "- libsqlite3.so.3.54.1" ];
              }
            ] ++ lib.optional pkgs.stdenv.hostPlatform.isx86_64 {
              name = "26.11's spdlog, with no markers allowed";
              dir = lib.getLib pkgs.spdlog;
              markers = "";
              expect = [ "GLIBC_ABI_GNU2_TLS libspdlog.so.${pkgs.spdlog.version}" ];
            };
          };
          glibc-repoint-test = import ./nix/glibc-repoint-test.nix { inherit pkgs; };
          # [G1202] The host's libraries, held to nix/host-libraries.txt both ways, and four controls.
          host-sonames-gate = import ./nix/host-sonames.nix { inherit pkgs; bundle = binBundleDir; };
          host-sonames-gate-negative =
            let
              # A loader that is not this architecture's: the old rule (anything under /lib or /lib64) passed it.
              otherLoader = if pkgs.stdenv.hostPlatform.isx86_64 then "/lib/ld-linux-aarch64.so.1"
                else "/lib64/ld-linux-x86-64.so.2";
              # [Fable's second code review of the Q1 leftovers] On aarch64 a file built with the stack
              # protector needs the loader by name (glibc keeps __stack_chk_guard there); the controls' short
              # lists have no loader line, so their files drop that need. Nothing where it is absent.
              dropLoaderNeed = "patchelf --remove-needed ld-linux-aarch64.so.1";
              listWith = name: text: pkgs.runCommand name { } ''
                cat ${./nix/host-libraries.txt} > $out
                printf '%s\n' ${lib.escapeShellArg text} >> $out
              '';
            in
            import ./nix/host-sonames.nix {
              inherit pkgs;
              controls = [
                {
                  name = "the list without libvulkan.so.1";
                  dir = binBundleDir;
                  list = pkgs.runCommand "host-libraries-without-vulkan" { } ''
                    grep -v '^libvulkan\.so\.1 ' ${./nix/host-libraries.txt} > $out
                  '';
                  expect = [ "unlisted libvulkan.so.1" ];
                }
                {
                  name = "a line nothing needs";
                  dir = binBundleDir;
                  list = listWith "host-libraries-with-glu" "libGLU.so.1 libglu1-mesa";
                  expect = [ "unneeded libGLU.so.1" ];
                }
                {
                  name = "a line the gate cannot read";
                  dir = binBundleDir;
                  list = listWith "host-libraries-with-amd64" "libGLU.so.1 libglu1-mesa amd64";
                  expect = [ "unreadable libGLU.so.1" ];
                }
                {
                  # libpng in lib/, with zlib beside the bundle's share/ only: the loader does not find it.
                  name = "a library where the loader does not look";
                  dir = pkgs.runCommand "bundle-with-zlib-elsewhere" { nativeBuildInputs = [ pkgs.patchelf ]; } ''
                    mkdir -p $out/lib $out/share/elsewhere
                    cp ${lib.getLib pkgs.libpng}/lib/libpng16.so.16 $out/lib/
                    cp ${lib.getLib pkgs.zlib}/lib/libz.so.1 $out/share/elsewhere/
                    chmod u+w $out/lib/* $out/share/elsewhere/*
                    patchelf --set-rpath '$ORIGIN' $out/lib/libpng16.so.16
                    patchelf --remove-rpath $out/share/elsewhere/libz.so.1
                    ${dropLoaderNeed} $out/lib/libpng16.so.16 $out/share/elsewhere/libz.so.1
                  '';
                  list = pkgs.writeText "host-libraries-glibc" "libc.so.6 libc6\nlibm.so.6 libc6\n";
                  expect = [ "unlisted libz.so.1" "elsewhere libz.so.1" ];
                }
                # [Fable's code review of the Q1 leftovers, points 2 and 3] Real files from patchelf, so the
                # controls prove what the gate reads of what readelf prints, not only its logic.
                {
                  name = "run paths that leave the bundle";
                  dir = pkgs.runCommand "bundle-with-run-paths-out" { nativeBuildInputs = [ pkgs.patchelf ]; } ''
                    mkdir -p $out/lib
                    cp ${lib.getLib pkgs.libpng}/lib/libpng16.so.16 ${lib.getLib pkgs.zlib}/lib/libz.so.1 $out/lib/
                    chmod u+w $out/lib/*
                    patchelf --set-rpath '$ORIGIN:$ORIGIN/../../made-up:/opt/made-up/lib:$ORIGINAL/sub' $out/lib/libpng16.so.16
                    patchelf --remove-rpath $out/lib/libz.so.1
                    ${dropLoaderNeed} $out/lib/libpng16.so.16 $out/lib/libz.so.1
                  '';
                  list = pkgs.writeText "host-libraries-glibc" "libc.so.6 libc6\nlibm.so.6 libc6\n";
                  expect = [ "runpath $ORIGIN/../../made-up" "runpath /opt/made-up/lib" "runpath $ORIGINAL/sub" ];
                }
                {
                  name = "a program whose interpreter is the other architecture's loader";
                  dir = pkgs.runCommand "bundle-with-the-other-loader" { nativeBuildInputs = [ pkgs.patchelf ]; } ''
                    mkdir -p $out/lib $out/bin
                    cp ${pkgs.hello}/bin/hello $out/bin/
                    chmod u+w $out/bin/hello
                    patchelf --remove-rpath --set-interpreter ${otherLoader} $out/bin/hello
                    ${dropLoaderNeed} $out/bin/hello
                  '';
                  list = pkgs.writeText "host-libraries-libc" "libc.so.6 libc6\n";
                  expect = [ "interpreter ${otherLoader}" "unlisted ${baseNameOf otherLoader}" ];
                }
                {
                  name = "a link in lib/ to a library outside the bundle";
                  dir = pkgs.runCommand "bundle-with-a-link-out" { nativeBuildInputs = [ pkgs.patchelf ]; } ''
                    mkdir -p $out/lib
                    cp ${lib.getLib pkgs.libpng}/lib/libpng16.so.16 $out/lib/
                    chmod u+w $out/lib/*
                    patchelf --set-rpath '$ORIGIN' $out/lib/libpng16.so.16
                    ${dropLoaderNeed} $out/lib/libpng16.so.16
                    ln -s ${lib.getLib pkgs.zlib}/lib/libz.so.1 $out/lib/libz.so.1
                    # A folder named like a needed library carries nothing: libm stays a host need.
                    mkdir $out/lib/libm.so.6
                  '';
                  list = pkgs.writeText "host-libraries-glibc" "libc.so.6 libc6\nlibm.so.6 libc6\n";
                  expect = [ "unlisted libz.so.1" "outside lib/libz.so.1" ];
                }
              ];
            };
          b1-e2e-test = b1E2ETest;
          b2-e2e-test = b2E2ETest;
          offline-catalogue-e2e-test = offlineCatalogueE2ETest;
          intents-e2e-test = intentsE2ETest;
          intents-form-b-e2e-test = intentsFormBE2ETest;
          launcher-end-test = launcherEndTest;
          launcher-end-form-b-test = launcherEndFormBTest;
          launcher-waits-test = launcherWaitsTest;
          launcher-views-test = launcherViewsTest;
          launcher-renew-test = launcherRenewTest;
          launcher-renew-form-b-test = launcherRenewFormBTest;
          launcher-own-rules-test = launcherOwnRulesTest;
          launcher-own-rules-apps-test = launcherOwnRulesAppsTest;
          launcher-web-install-test = launcherWebInstallTest;
          direct-static-modules = directStaticModules;
          bin-appimage = nix-bundle-appimage.lib.${system}.mkAppImage {
            drv = appDistributed;
            name = "logos-basecamp";
            bundle = binBundleDir;
            desktopFile = ./assets/logos-basecamp.desktop;
            icon = ./app/icons/logos.png;
          };

          # [LFB-C1..C4] Linux Form B (non-Wayland, shared `"ui"` host group matching macOS)
          app-form-b = appFormB;
          bin-bundle-dir-form-b = binBundleDirFormB;
          bin-appimage-form-b = nix-bundle-appimage.lib.${system}.mkAppImage {
            drv = appDistributedFormB;
            name = "logos-basecamp-form-b";
            bundle = binBundleDirFormB;
            desktopFile = ./assets/logos-basecamp.desktop;
            icon = ./app/icons/logos.png;
          };
          symbol-gate-form-b = symbolGateFormB;
          link-gate-form-b = linkGateFormB;
          shell-single-image-gate-form-b = shellSingleImageGateFormB;
          shell-single-image-gate-bundle-form-b = shellSingleImageGateBundleFormB;
          glibc-gate-form-b = import ./nix/glibc-gate.nix { inherit pkgs; bundle = binBundleDirFormB; };
          host-sonames-gate-form-b = import ./nix/host-sonames.nix {
            inherit pkgs;
            bundle = binBundleDirFormB;
            list = ./nix/host-libraries-form-b.txt;
          };
          # [LFB-C3] Airtight zero-Wayland bundle audit (closes host-sonames carried-lib loophole)
          # + planted negative control proving `host-sonames-gate-form-b` rejects Form A `binBundleDir`!
          no-wayland-gate-form-b = pkgs.runCommand "logos-basecamp-no-wayland-gate-form-b" {
            nativeBuildInputs = [ pkgs.binutils-unwrapped pkgs.coreutils pkgs.findutils pkgs.gawk pkgs.gnugrep pkgs.gnused ];
          } ''
            set -euo pipefail
            if find "${binBundleDirFormB}" -mindepth 1 -iname '*wayland*' | grep -q .; then
              echo "FAIL (LFB-C3): Wayland file(s) carried inside bin-bundle-dir-form-b:" >&2
              find "${binBundleDirFormB}" -mindepth 1 -iname '*wayland*' >&2
              exit 1
            fi
            if [ -e "${binBundleDirFormB}/bin/lcn-qt-view-host" ]; then
              echo "FAIL (LFB-C3): lcn-qt-view-host present in bin-bundle-dir-form-b" >&2
              exit 1
            fi
            # Planted negative control: `host-libraries-form-b.txt` MUST reject Form A `binBundleDir`
            # specifically because Form A needs `libwayland-client.so.0`.
            rc=0
            HOST_LIBS=${./nix/host-libraries-form-b.txt} HOST_ARCH=${pkgs.stdenv.hostPlatform.parsed.cpu.name} \
              bash ${./nix/host-sonames.sh} "${binBundleDir}" > neg.report || rc=$?
            [ "$rc" -eq 1 ] || { echo "FAIL: negative control did not reject Form A bundle (rc=$rc)"; cat neg.report; exit 1; }
            grep -q 'unlisted libwayland-client\.so\.0' neg.report || {
              echo "FAIL: negative control rejected Form A bundle for wrong reason:"; cat neg.report; exit 1;
            }
            echo "no-wayland-gate-form-b: PASS (zero *wayland* files in bin-bundle-dir-form-b; planted negative control rejected Form A with unlisted libwayland-client.so.0)" | tee "$out"
          '';
          b2-form-b-e2e-test = b2FormBE2ETest;
        }
        // lib.optionalAttrs pkgs.stdenv.isDarwin {
          bin-macos-app = (nix-bundle-macos-app.lib.${system}.mkMacOSApp {
            drv = appDistributed;
            name = "LogosBasecamp";
            bundle = binBundleDir;
            icon = ./app/macos/logos.icns;
            infoPlist = ./app/macos/Info.plist.in;
            entitlements = ./app/macos/LogosBasecamp.entitlements;
          }).overrideAttrs (old:
            let
              # Keep `Frameworks/logos-core` Mach-O companion dylibs out of Resources/qt/qml
              # (so `Contents/lib/logos-core` stays directly reachable for `LcnCoreRuntime`),
              # and guard `grep '@loader_path'` against `set -o pipefail` when a dylib has
              # no `@loader_path` dependencies.
              bundlerLines = [
                "case \"$qmldirname\" in *.framework) continue;; esac"
                "otool -L \"$dylib\" 2>/dev/null | grep '@loader_path' | awk '{print $1}'"
              ];
              fixedLines = [
                "case \"$qmldirname\" in *.framework|logos-core) continue;; esac"
                "(otool -L \"$dylib\" 2>/dev/null | grep '@loader_path' || true) | awk '{print $1}'"
              ];
            in
            # [q1 item 5 plan §6] Each line the fix replaces is in the bundler's script: a bundler that
            # words one differently would otherwise lose the fix without a word.
            assert lib.all (line: lib.hasInfix line old.buildPhase) bundlerLines;
            {
            # Newer nixpkgs splits `xmllint` into `libxml2.bin`. Add `b3sum`, `python3`, and `darwin.sigtool`
            # (`codesign` for Mach-O ad-hoc signing inside the Darwin Nix sandbox, [B1B-R6]) for B1-B seal.
            nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [
              pkgs.libxml2.bin
              pkgs.b3sum
              pkgs.python3
              pkgs.darwin.sigtool
            ];
            buildPhase = builtins.replaceStrings bundlerLines fixedLines old.buildPhase;
            installPhase = ''
              appDir="$out/LogosBasecamp.app/Contents"

              # [B1B-R3a, B2 Wave 3, STUB-FORMAT.md §6.1] Stage full `share/` (contracts, built-in Q5
              # apps, `lcn_local_store`) under `Contents/Resources/share/` so Apple `codesign --strict` (TN2206)
              # seals non-code assets cleanly.
              rm -rf "$appDir/share" "$appDir/Resources/share"
              cp -RP "${appDistributed}/share" "$appDir/Resources/share"
              chmod -R u+w "$appDir/Resources/share"
              # The built-in apps' view libraries stay out: their bytes are fixed, so they cannot have our signature,
              # and Apple refuses an app with a library that has not. The launcher makes them in the session.
              rm "$appDir/Resources/share/logos-basecamp/builtins/"*/*.view.dylib

              # [B1B-R3c] On macOS APFS (case-insensitive by default), `Contents/plugins` (which holds
              # `main_ui/main_ui.dylib`) and `Contents/PlugIns` (Apple TN2206 Mach-O plugin directory
              # resolved by `logos-qt-host` `HostPaths.cpp`) refer to the same directory. Canonicalize
              # the directory name to `Contents/PlugIns`, move Qt plugins from `Resources/qt/plugins/*`
              # into `Contents/PlugIns/` (rewriting non-framework `@loader_path` refs relative to
              # `Frameworks/` so Seatbelt `--sandbox` only needs `Contents/PlugIns`), and point
              # `Resources/qt/plugins` -> `../../PlugIns` for `qt.conf` and wrapper compatibility.
              # On case-sensitive volumes, also expose `Contents/plugins` -> `PlugIns`.
              if [ -d "$appDir/plugins" ]; then
                mv "$appDir/plugins" "$appDir/.plugins-tmp"
                mv "$appDir/.plugins-tmp" "$appDir/PlugIns"
              else
                mkdir -p "$appDir/PlugIns"
              fi
              if [ -d "$appDir/Resources/qt/plugins" ] && [ ! -L "$appDir/Resources/qt/plugins" ]; then
                cp -a "$appDir/Resources/qt/plugins/." "$appDir/PlugIns/"
                rm -rf "$appDir/Resources/qt/plugins"
                ln -sfn "../../PlugIns" "$appDir/Resources/qt/plugins"
              fi
              if [ ! -e "$appDir/plugins" ]; then
                ln -sfn "PlugIns" "$appDir/plugins"
              fi
              find "$appDir/PlugIns" -name "*.dylib" -type f | while read -r dylib; do
                chmod u+w "$dylib"
                (otool -L "$dylib" 2>/dev/null | grep '@loader_path' || true) | awk '{print $1}' | while read -r dep; do
                  case "$dep" in *.framework/*) continue;; esac
                  lib_name=$(basename "$dep")
                  dylib_dir=$(dirname "$dylib")
                  rel_path=$(python3 -c "import os; print(os.path.relpath('$appDir/Frameworks', '$dylib_dir'))")
                  install_name_tool -change "$dep" "@loader_path/$rel_path/$lib_name" "$dylib" 2>/dev/null || true
                done
              done
              test -d "$appDir/PlugIns/platforms"
              test -f "$appDir/plugins/main_ui/main_ui.dylib"

              # [B1B-R3a] Apple TN2206 `codesign --strict` rejects non-Mach-O data files inside
              # `Contents/Frameworks/`. Relocate `logos-core` metadata (`.cbor`, `.lcnbd`, `.root`)
              # into `Contents/Resources/logos-core-meta/` and leave symlinks in `Frameworks/logos-core/`
              # so `Contents/lib/logos-core/*` paths resolve identically while codesign seals cleanly.
              mkdir -p "$appDir/Resources/logos-core-meta"
              for meta in "$appDir/Frameworks/logos-core/"*; do
                [ -f "$meta" ] && [ ! -L "$meta" ] || continue
                case "$meta" in
                  *.dylib) continue;;
                esac
                base=$(basename "$meta")
                mv "$meta" "$appDir/Resources/logos-core-meta/$base"
                ln -sfn "../../Resources/logos-core-meta/$base" "$appDir/Frameworks/logos-core/$base"
              done

              # [B1B-R3b] Rewrite `@loader_path/...` -> `@rpath/<dep>` on all staged `lib/logos-core/*.dylib`
              # so `logos-core-nim`'s Loader copying modules into `<session>/work/lcn-artifacts-XXXXXX/`
              # resolves bundled libraries via `lcn-qt-host` / `logos-module-host` `LC_RPATH` (`Contents/Frameworks`).
              for dylib in "$appDir/lib/logos-core/"*.dylib; do
                [ -f "$dylib" ] || continue
                chmod u+w "$dylib"
                install_name_tool -id "@rpath/$(basename "$dylib")" "$dylib"
                while IFS= read -r dep; do
                  [ -n "$dep" ] || continue
                  base=$(basename "$dep")
                  install_name_tool -change "$dep" "@rpath/$base" "$dylib"
                done < <((otool -L "$dylib" 2>/dev/null || true) | awk 'NR>2 && $1 ~ /^@loader_path\// { print $1 }')
              done
              chmod u+w "$appDir/libexec/lcn-qt-host/liblcn_qml_adapter.dylib"
              install_name_tool -id "@rpath/liblcn_qml_adapter.dylib" "$appDir/libexec/lcn-qt-host/liblcn_qml_adapter.dylib"

              # [B1B-R3d, B1B-R6] Ad-hoc Sign-Hash-Write-Sign ordering with host entitlements:
              #   1. Re-sign modified dylibs + `lcn-qt-host` (`disable-library-validation`) +
              #      `logos-module-host` (`allow-jit`) + `libexec/logos-core` helpers. Inside the Darwin
              #      Nix sandbox `/usr/bin/codesign` is not exposed, so fall back to `pkgs.darwin.sigtool`'s
              #      `codesign` for Mach-O files.
              #   2. Hash the ALREADY-SIGNED `libbasecamp_shell.dylib` and write `Contents/Resources/`
              #      `{trusted-native.list,embedder-module,shell-digest.json}` (`beside.c`, `[G1270]`).
              #   3. When Apple's `/usr/bin/codesign` is available (unsandboxed builds / release signing),
              #      re-sign the outer `.app` bundle so `CodeResources` seals all Resources files,
              #      then verify `codesign --verify --deep --strict`.
              CODESIGN_MACHO=/usr/bin/codesign
              [ -x "$CODESIGN_MACHO" ] || CODESIGN_MACHO=codesign
              for dylib in "$appDir/lib/logos-core/"*.dylib "$appDir/libexec/lcn-qt-host/liblcn_qml_adapter.dylib"; do
                [ -f "$dylib" ] || continue
                "$CODESIGN_MACHO" --force --sign - "$dylib"
              done
              find "$appDir/PlugIns" -name "*.dylib" -type f | while read -r dylib; do
                "$CODESIGN_MACHO" --force --sign - "$dylib"
              done
              "$CODESIGN_MACHO" --force --sign - --entitlements ${./app/macos/LogosBasecamp.entitlements} "$appDir/MacOS/lcn-qt-host"
              if [ -f "$appDir/MacOS/LogosBasecamp.bin" ]; then
                "$CODESIGN_MACHO" --force --sign - --entitlements ${./app/macos/LogosBasecamp.entitlements} "$appDir/MacOS/LogosBasecamp.bin"
              fi
              "$CODESIGN_MACHO" --force --sign - --entitlements ${./app/macos/logos_host.entitlements} "$appDir/libexec/logos-core/logos-module-host"
              "$CODESIGN_MACHO" --force --sign - "$appDir/libexec/logos-core/logos_keyholder"
              "$CODESIGN_MACHO" --force --sign - "$appDir/libexec/logos-core/logos_remote"

              contractsDir="$appDir/Resources/share/logos-basecamp/contracts"
              python3 ${./scripts/write-shell-digest.py} \
                --shell-lib "$appDir/lib/logos-core/libbasecamp_shell.dylib" \
                --trusted-native-out "$appDir/Resources/trusted-native.list" \
                --embedder-module-out "$appDir/Resources/embedder-module" \
                --digest-json-out "$appDir/Resources/shell-digest.json" \
                --link-root "$contractsDir/basecamp_shell_link.root" \
                --consent-root "$contractsDir/consent_prompt.root" \
                --shell-root "$contractsDir/basecamp_shell.root"
              if [ -f "$appDir/MacOS/embedder-name.txt" ]; then
                mv "$appDir/MacOS/embedder-name.txt" "$appDir/Resources/embedder-name.txt"
              fi
              rm -f "$appDir/MacOS/trusted-native.list" "$appDir/MacOS/embedder-module" "$appDir/MacOS/embedder-name.txt"

              if [ -x /usr/bin/codesign ]; then
                /usr/bin/codesign --force --sign - --entitlements ${./app/macos/LogosBasecamp.entitlements} "$out/LogosBasecamp.app"
                /usr/bin/codesign --verify --deep --strict "$out/LogosBasecamp.app"
              fi

              # Packaging conformance audit ([R2], [B1-B], [B1B-R2], [B1B-R3], strict Logos Basecamp naming):
              test -f "$appDir/Info.plist"
              grep -q "<string>Logos Basecamp</string>" "$appDir/Info.plist"
              grep -q "<string>co.logos.LogosBasecamp</string>" "$appDir/Info.plist"
              grep -q "<string>LogosBasecamp</string>" "$appDir/Info.plist"
              ! grep -q "com.apple.security.app-sandbox" ${./app/macos/LogosBasecamp.entitlements}
              test -x "$appDir/MacOS/LogosBasecamp"
              test -x "$appDir/MacOS/lcn-qt-host"
              ! test -e "$appDir/MacOS/lcn-qt-view-host"
              test -x "$appDir/MacOS/logosd"
              test -x "$appDir/MacOS/logosctl"
              test -x "$appDir/MacOS/lcn-pkg"
              test -x "$appDir/MacOS/own-rules-reader"
              python3 ${./nix/macos-signed.py} "$appDir" ${./scripts/sign-and-notarize.sh}
              grep -v 'MacOS/own-rules-reader' ${./scripts/sign-and-notarize.sh} > "$TMPDIR/unsigned.sh"
              if python3 ${./nix/macos-signed.py} "$appDir" "$TMPDIR/unsigned.sh"; then
                echo "macos-signed.py does not see a program that the script leaves out"; exit 1
              fi
              test -f "$appDir/libexec/lcn-qt-host/liblcn_qml_adapter.dylib"
              test -x "$appDir/libexec/logos-core/logos-module-host"
              test -x "$appDir/libexec/logos-core/logos_keyholder"
              test -x "$appDir/libexec/logos-core/logos_remote"
              test -f "$appDir/lib/logos-core/libbasecamp_shell.dylib"
              ! test -e "$appDir/lib/logos-core/libbasecamp_bridge.dylib"
              test -f "$appDir/plugins/main_ui/main_ui.dylib"
              test -f "$appDir/Resources/trusted-native.list"
              test -f "$appDir/Resources/embedder-module"
              test -f "$appDir/Resources/shell-digest.json"
              test -d "$appDir/Resources/share/logos-basecamp/contracts"
              test -d "$appDir/Resources/share/logos-basecamp/builtins"
              [ -z "$(find "$appDir" -name '*.lgx')" ]
              [ "$(tr -d ' \t\r\n' < "$appDir/Resources/embedder-module")" = "basecamp_shell" ]
              actualShellB3=$(b3sum --no-names "$appDir/lib/logos-core/libbasecamp_shell.dylib")
              grep -qx "basecamp_shell $actualShellB3" "$appDir/Resources/trusted-native.list"
              grep -q "\"$actualShellB3\"" "$appDir/Resources/shell-digest.json"
              ! otool -L "$appDir/lib/logos-core/"*.dylib | grep -q '@loader_path/'
              [ "$(otool -D "$appDir/libexec/lcn-qt-host/liblcn_qml_adapter.dylib" | tail -n 1)" = "@rpath/liblcn_qml_adapter.dylib" ]
              ! otool -L "$appDir/libexec/logos-core/logos-module-host" | grep -q "liblcn_qml_adapter"

              # [q1 item 5 plan §9.2] The bundle claims no macOS its Mach-O files do not run on:
              # LSMinimumSystemVersion is at least the highest minos in the bundle (Qt 6.12.1's
              # QtCore says 14.4).
              plistMin=$(xmllint --xpath 'string(//key[.="LSMinimumSystemVersion"]/following-sibling::string[1])' "$appDir/Info.plist")
              test -n "$plistMin"
              machos=0
              : > "$TMPDIR/minos.txt"
              while IFS= read -r -d "" f; do
                v=$( (otool -arch all -l "$f" 2>/dev/null || true) | awk '
                  /cmd LC_BUILD_VERSION/ { b = 1 } b && $1 == "minos" { print $2; b = 0 }
                  /cmd LC_VERSION_MIN_MACOSX/ { m = 1 } m && $1 == "version" { print $2; m = 0 }')
                [ -n "$v" ] || continue
                machos=$((machos + 1))
                for x in $v; do printf '%s %s\n' "$x" "''${f#$appDir/}" >> "$TMPDIR/minos.txt"; done
              done < <(find "$appDir" -type f -print0)
              [ "$machos" -gt 0 ] || { echo "minos gate: no Mach-O file read (vacuous)"; exit 1; }
              highest=$(sort -V "$TMPDIR/minos.txt" | tail -1)
              echo "minos gate: $machos Mach-O files, highest minos $highest; LSMinimumSystemVersion $plistMin"
              if [ "$(printf '%s\n%s\n' "''${highest%% *}" "$plistMin" | sort -V | tail -1)" != "$plistMin" ]; then
                echo "minos gate: LSMinimumSystemVersion $plistMin is below $highest"
                exit 1
              fi
            '';
          });
        }
      ) // {
        # [Phase 6 WS6-4, G1315-G1319, P6-C2, P6-C3, P6-C6, P6-C8, O11]
        # Windows x86_64 UCRT Form B (`"ui"` shared host group) cross-build from x86_64-linux.
        x86_64-windows =
          let
            hostPkgs = logos-qt-host.lib.hostPkgsFor "x86_64-linux";
            hostPkgsWin = logos-qt-host.lib.hostPkgsWindowsFor "x86_64-linux";
            windowsOf = flake: flake.lib.x86_64-linux.windowsFor { windowsPkgs = hostPkgsWin; };
            appPackageManagerUiQ5 = (windowsOf logos-package-manager-ui).app-lgx;
            appAppManagerUiQ5 = (windowsOf logos-app-manager-ui).app-lgx;
          in
          import ./nix/app-windows.nix {
            inherit hostPkgs hostPkgsWin;
            src = ./.;
            sources = import ./nix/sources.nix { inherit lib; };
            inherit buildInfo
                    logos-sdk-common
                    logos-sdk-cpp
                    logos-view-module
                    logos-view-module-runtime
                    basecamp-installer-common-qt
                    logos-design-system
                    logos-qt-host
                    logos-core-nim
                    logosd-nim;
            installerClientHeaders = basecamp-installer-common.packages.x86_64-linux.clientHeaders;
            httpsFetchModule = (windowsOf https-fetch-module).https-fetch-module;
            intentsModule = (windowsOf logos-intents-module).intents-module;
            inherit appPackageManagerUiQ5 appAppManagerUiQ5;
            preinstalledQ5Apps = [ appPackageManagerUiQ5 appAppManagerUiQ5 ];
          } // {
            # Copied to a Windows machine and run there with the installed package (tests/windows/run-basecamp-win-apps.ps1).
            win-apps-test = import ./nix/windows-apps-test.nix {
              pkgs = nixpkgs.legacyPackages.x86_64-linux;
              src = ./.;
              catalog = intentsE2ECatalogOf {
                system = "x86_64-linux";
                pkgs = hostPkgs;
                lcnPkg = logos-core-nim.packages.x86_64-linux.lcn-pkg;
                appOpenmetricsUiQ5 = (windowsOf openmetrics-ui).app-lgx;
                windowsPkgs = hostPkgsWin;
              };
            };
          };
      };
      checked = partsWith checksInfo;
      # The names under which `packages` has the checks' build: gates and tests. Any other stops the evaluation, or a new package for
      # people could be a build that names no commit.
      gateOrTest = name: builtins.match ".*-(gate|tests?)(-.*)?" name != null
        || lib.elem name [ "direct-static-modules" "evil-app-same" "generated-current" ]
        || throw "`${name}` is a package and a check. Call it `bin-*` or `app-*` if people get it, or list it at `gateOrTest` if it is a check only [G1481].";
    in
    {
      # [G1481] What people get (`app*`, `bin-*`, Windows) names its commit. The name of a check gives what `nix flake check` builds.
      packages = lib.mapAttrs (system: parts:
        parts
        // lib.filterAttrs (name: _: self.checks ? ${system}.${name} && !lib.hasPrefix "app" name && !lib.hasPrefix "bin-" name && gateOrTest name) checked.${system}
        // import ./nix/package-gates.nix {
          pkgs = perSystem.${if system == "x86_64-windows" then "x86_64-linux" else system}.pkgs;
          inherit parts buildInfo noCommit;
        }) (partsWith buildInfo);

      apps = forAllSystems ({ pkgs, system, ... }: {
        default = {
          type = "app";
          program = "${self.packages.${system}.app}/bin/LogosBasecamp";
        };
        app-mock = {
          type = "app";
          program = "${self.packages.${system}.app-mock}/bin/LogosBasecamp";
        };
      } // lib.optionalAttrs pkgs.stdenv.hostPlatform.isLinux {
        app-form-b = {
          type = "app";
          program = "${self.packages.${system}.app-form-b}/bin/LogosBasecamp";
        };
      });

      checks = forAllSystems ({ pkgs, system, ... }: {
        theme-literals = pkgs.runCommand "logos-basecamp-theme-literals" {
          nativeBuildInputs = [ pkgs.python3 ];
        } ''
          cd ${./.}
          python3 tests/theme-literals-check src/Basecamp --allow tests/theme-literals-allow.txt
          touch $out
        '';
        symbol-gate = self.packages.${system}.symbol-gate;
        symbol-gate-negative = self.packages.${system}.symbol-gate-negative;
        shell-single-image-gate = self.packages.${system}.shell-single-image-gate;
        shell-single-image-gate-bundle = self.packages.${system}.shell-single-image-gate-bundle;
        shell-single-image-gate-negative = self.packages.${system}.shell-single-image-gate-negative;
        generated-current = self.packages.${system}.generated-current;
        link-gate = self.packages.${system}.link-gate;
        link-gate-negative = self.packages.${system}.link-gate-negative;
        qml-debugger-test = self.packages.${system}.qml-debugger-test;
        unit-tests = self.packages.${system}.unit-tests;
        b1-unit-tests = self.packages.${system}.b1-unit-tests;
        qml-tests = self.packages.${system}.qml-tests;
        mock-tests = self.packages.${system}.mock-tests;
        sandbox-test = self.packages.${system}.sandbox-test;
        evil-app-same = self.packages.${system}.evil-app-same;
        live-daemon-test = self.packages.${system}.live-daemon-test;
        catalogue-test = self.packages.${system}.catalogue-test;
        phase5-e2e-test = self.packages.${system}.phase5-e2e-test;
        # [q1 item 5 plan §6] What is released is built and audited by the checks too, but for the commit that it names.
        bin-bundle-dir = checked.${system}.bin-bundle-dir;
        app-inputs = let
          # Between them they read every build of the app that the checks have.
          builds = parts: lib.attrVals (lib.filter (name: parts ? ${name}) [
            "app" "app-form-b" "app-inspector" "bin-appimage" "bin-appimage-form-b" "bin-macos-app"
          ]) parts;
        in import ./nix/app-inputs.nix {
          inherit pkgs;
          subjects = builds checked.${system};
          packages = builds self.packages.${system};
          release = builtins.pathExists ./VERSION;
          sources = lib.attrVals [ "mainUI" "launcher" "shell" "app" ] (import ./nix/sources.nix { inherit lib; });
          withRepository = pkgs.writeText "whole-repository" "${./.}";
          withCommit = self.packages.${system}.app;
        };
        ci-workflows = import ./nix/ci-workflows.nix {
          inherit pkgs;
          src = ./.;
          names = lib.mapAttrs (_: lib.mapAttrs (_: builtins.attrNames)) { inherit (self) packages checks; };
        };
        # src/Basecamp/Installer is a copy of basecamp-installer-common's QML, at the revision that the flake pins, and the
        # sentences that it has are not written a second time in Basecamp's own sources.
        shared-installer-words = pkgs.runCommand "logos-basecamp-shared-installer-words" { nativeBuildInputs = [ pkgs.python3 ]; } ''
          cd ${./.}
          diff -r ${basecamp-installer-common}/qml/Installer src/Basecamp/Installer \
            || { echo "src/Basecamp/Installer is not the pinned basecamp-installer-common: run scripts/sync-installer-common.sh"; exit 1; }
          python3 ${basecamp-installer-common}/tools/shared-words-check ${basecamp-installer-common}/qml/Installer src \
            --skip src/Basecamp/Installer --allow tests/shared-words-allow.txt
          touch $out
        '';
        # [q1 item 5 plan §9.1; Fable's plan review §1] The two instances of basecamp-installer-common
        # are one revision: the apps' (logos-sdk-common's nixpkgs) and Basecamp's (hostPkgs).
        installer-revisions = pkgs.runCommand "logos-basecamp-installer-revisions" { } ''
          apps=${basecamp-installer-common.rev or "unlocked"}
          qt=${basecamp-installer-common-qt.rev or "unlocked"}
          appsNar=${basecamp-installer-common.narHash or "none"}
          qtNar=${basecamp-installer-common-qt.narHash or "none"}
          echo "basecamp-installer-common:    $apps $appsNar"
          echo "basecamp-installer-common-qt: $qt $qtNar"
          [ "$apps" != unlocked ] && [ "$apps" = "$qt" ] && [ "$appsNar" = "$qtNar" ] || {
            echo "the two instances of basecamp-installer-common are at different revisions"; exit 1; }
          echo "$apps" > $out
        '';
        # The launcher tells the last logosd's crash from this one's by the Runtime's own sentence: a relock of the core
        # that changes the words goes red here.
        crash-words = pkgs.runCommand "logos-basecamp-crash-words" { } ''
          words='the Runtime ended without completing shutdown'
          grep -F "$words" ${./launcher/main.cpp}
          grep -rF "\"$words\"" ${logos-core-nim}/src/logos_core/runtime > $out
          cat $out
        '';
        # Where a part's state lies, the launcher takes from `logosctl state list` by core's words. With other words it would stop a
        # start, and its message would advise to give up a state that is there under its former name.
        state-words = pkgs.runCommand "logos-basecamp-state-words" { } ''
          says() {   # FILE CORE'S-WORDS THE-LAUNCHER'S
            echo "looking for: $2"
            grep -F -- "$2" ${logos-core-nim}/src/logos_core/runtime/$1 | tee -a $out
            grep -qF -- "$3" ${./launcher/SessionRenewal.cpp}
          }
          says stateadmin.nim 'hoLive = "live"' '== "live"'
          says stateadmin.nim '.moved = "to " & target & ", " & mode' 'kTo = "to ", kMove = ", move"'
          says plumbing.nim 'tmMove = "move"' 'kMove = ", move"'
        '';
        # A start of the shell that somebody else's stop ended has the exit status of one that failed. The launcher tries again after the
        # first, and knows it by logosctl's words.
        start-words = pkgs.runCommand "logos-basecamp-start-words" { } ''
          words='"a stop ended this start"'
          grep -F "$words" ${./launcher/main.cpp}
          grep -F "$words" ${logosd-nim}/logosctl.nim > $out
          cat $out
        '';
        # Core has no codes for the refusals that the shell acts on when an app opens in the running window, so the shell goes by
        # core's sentences (SharedWindowOpening.h). Without the first one the notice "Restart window" would not come any more.
        opening-words = pkgs.runCommand "logos-basecamp-opening-words" { } ''
          for words in "predates the group's current definition" "a member of host group " " is stopping" \
            " could not be asked for again" "the decisions on the members of its host group kept going stale" \
            "the module instance is stopping" "cleanup of the previous realization is pending"; do
            echo "looking for: $words"
            grep -qF "\"$words\"" ${./shell/SharedWindowOpening.h}
            grep -vE "^ *#" ${logos-core-nim}/src/logos_core/runtime/engine.nim | grep -E "[\" ]$words\"" | tee -a $out
          done
        '';
      } // lib.optionalAttrs pkgs.stdenv.isLinux {
        glibc-gate = self.packages.${system}.glibc-gate;
        glibc-gate-negative = self.packages.${system}.glibc-gate-negative;
        glibc-repoint-test = self.packages.${system}.glibc-repoint-test;
        host-sonames-gate = self.packages.${system}.host-sonames-gate;
        host-sonames-gate-negative = self.packages.${system}.host-sonames-gate-negative;
        b1-e2e-test = self.packages.${system}.b1-e2e-test;
        b2-e2e-test = self.packages.${system}.b2-e2e-test;
        offline-catalogue-e2e-test = self.packages.${system}.offline-catalogue-e2e-test;
        intents-e2e-test = self.packages.${system}.intents-e2e-test;
        intents-form-b-e2e-test = self.packages.${system}.intents-form-b-e2e-test;
        shutdown-test = self.packages.${system}.shutdown-test;
        launcher-end-test = self.packages.${system}.launcher-end-test;
        launcher-views-test = self.packages.${system}.launcher-views-test;
        launcher-end-form-b-test = self.packages.${system}.launcher-end-form-b-test;
        launcher-waits-test = self.packages.${system}.launcher-waits-test;
        launcher-renew-test = self.packages.${system}.launcher-renew-test;
        launcher-renew-form-b-test = self.packages.${system}.launcher-renew-form-b-test;
        launcher-own-rules-test = self.packages.${system}.launcher-own-rules-test;
        launcher-own-rules-apps-test = self.packages.${system}.launcher-own-rules-apps-test;
        launcher-web-install-test = self.packages.${system}.launcher-web-install-test;
        direct-static-modules = self.packages.${system}.direct-static-modules;
        bin-appimage = checked.${system}.bin-appimage;
        # [LFB-C1..C4] Linux non-Wayland Form B gates, bundles, and live E2E check
        symbol-gate-form-b = self.packages.${system}.symbol-gate-form-b;
        link-gate-form-b = self.packages.${system}.link-gate-form-b;
        shell-single-image-gate-form-b = self.packages.${system}.shell-single-image-gate-form-b;
        shell-single-image-gate-bundle-form-b = self.packages.${system}.shell-single-image-gate-bundle-form-b;
        glibc-gate-form-b = self.packages.${system}.glibc-gate-form-b;
        host-sonames-gate-form-b = self.packages.${system}.host-sonames-gate-form-b;
        no-wayland-gate-form-b = self.packages.${system}.no-wayland-gate-form-b;
        b2-form-b-e2e-test = self.packages.${system}.b2-form-b-e2e-test;
        bin-bundle-dir-form-b = checked.${system}.bin-bundle-dir-form-b;
        bin-appimage-form-b = checked.${system}.bin-appimage-form-b;
      } // lib.optionalAttrs pkgs.stdenv.isDarwin {
        bin-macos-app = checked.${system}.bin-macos-app;
      });

      devShells = forAllSystems (
        { pkgs
        , logosSdkCpp
        , logosViewModule
        , logosViewModuleRuntime
        , basecampInstallerCommon
        , logosDesignSystem
        , logosdPkg
        , logosctlPkg
        , ...
        }:
        {
          default = pkgs.mkShell {
            nativeBuildInputs = [ pkgs.cmake pkgs.ninja pkgs.pkg-config logosdPkg logosctlPkg ];
            buildInputs = [
              pkgs.qt6.qtbase
              pkgs.qt6.qtdeclarative
              pkgs.spdlog
              pkgs.yaml-cpp
              pkgs.icu
              logosSdkCpp
              logosViewModule
              logosViewModuleRuntime
              basecampInstallerCommon
              logosDesignSystem
            ];
          };
        }
      );
    };
}

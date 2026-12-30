{
  description = "Logos Basecamp - Qt application with UI plugins";

  inputs = {
    logos-nix.url = "github:logos-co/logos-nix";
    # Follow the same nixpkgs as logos-nix
    nixpkgs.follows = "logos-nix/nixpkgs";
    logos-cpp-sdk.url = "github:logos-co/logos-cpp-sdk";
    logos-protocol.url = "github:logos-co/logos-protocol";
    logos-plugin-qt.url = "github:logos-co/logos-plugin-qt";
    logos-qt-sdk.url = "github:logos-co/logos-qt-sdk";
    logos-module.url = "github:logos-co/logos-module";
    logos-module-loader-qt.url = "github:logos-co/logos-module-loader-qt";
    logos-liblogos.url = "github:logos-co/logos-liblogos";
    # ONE logos-protocol, and ONE logos-qt-host, in what the app stages.
    # logos-qt-host bakes sizeof(LogosAPIClient) into its own `operator new`
    # while logos-protocol DEFINES that constructor, so a second protocol is an
    # 8-byte heap overrun on every getClient() -- silent on macOS, where it
    # rounds up into the next malloc size class, and fatal on glibc. Without
    # these the app linked one protocol and qt-host was built against another.
    logos-cpp-sdk.inputs.logos-protocol.follows = "logos-protocol";
    logos-plugin-qt.inputs.logos-protocol.follows = "logos-protocol";
    logos-qt-sdk.inputs.logos-protocol.follows = "logos-protocol";
    logos-qt-sdk.inputs.logos-plugin-qt.follows = "logos-plugin-qt";
    logos-qt-sdk.inputs.logos-cpp-sdk.follows = "logos-cpp-sdk";
    logos-liblogos.inputs.logos-protocol.follows = "logos-protocol";
    logos-liblogos.inputs.logos-plugin-qt.follows = "logos-plugin-qt";
    logos-liblogos.inputs.logos-qt-sdk.follows = "logos-qt-sdk";
    logos-liblogos.inputs.logos-cpp-sdk.follows = "logos-cpp-sdk";
    logos-package-manager.url = "github:logos-co/logos-package-manager";
    # liblogos_core links libpackage_manager_lib, so liblogos otherwise puts
    # its OWN older liblgx in the bundle's flat lib/ — where the module's
    # newer copy can never win on macOS, and package_manager crashes.
    logos-liblogos.inputs.logos-package-manager.follows = "logos-package-manager";
    logos-package-manager-module.url = "github:logos-co/logos-package-manager-module";
    # The core picks which copy of a module runs, package_manager lists what is
    # installed: one scan for both, or the list names a copy that does not run.
    logos-package-manager-module.inputs.logos-package-manager.follows = "logos-package-manager";
    logos-package-downloader-module.url = "github:logos-co/logos-package-downloader-module";
    logos-storage-module.url = "github:logos-co/logos-storage-module/v3.1.1";
    logos-package-downloader-module.inputs.storage_module.follows = "logos-storage-module";
    logos-capability-module.url = "github:logos-co/logos-capability-module";
    logos-intents-module.url = "github:logos-co/logos-intents-module";
    logos-modules-state-module.url = "github:logos-co/logos-modules-state-module";
    logos-package.url = "github:logos-co/logos-package";
    logos-package-manager-ui.url = "github:logos-co/logos-package-manager-ui";
    # The UI otherwise brings its own package_manager and package_downloader,
    # so the closure carries two of each and the UI that drives installs sits
    # on the older one — the one with no VersionMismatch, and without the
    # signer-binding fix. Its shared library is the shell's revision too.
    logos-package-manager-ui.inputs.package_manager.follows = "logos-package-manager-module";
    logos-package-manager-ui.inputs.package_downloader.follows = "logos-package-downloader-module";
    logos-package-manager-ui.inputs.logos-intents-module.follows = "logos-intents-module";
    logos-package-manager-ui.inputs.logos-package.follows = "logos-package";
    logos-package-manager-ui.inputs.basecamp-installer-common.follows = "basecamp-installer-common";
    # App Manager, the Applications section, built in as the Package Manager
    # is, on the same modules and the same revision of their shared library.
    logos-app-manager-ui = {
      url = "github:logos-co/logos-app-manager-ui";
      inputs.package_manager.follows = "logos-package-manager-module";
      inputs.package_downloader.follows = "logos-package-downloader-module";
      inputs.logos-intents-module.follows = "logos-intents-module";
      inputs.logos-package.follows = "logos-package";
      inputs.basecamp-installer-common.follows = "basecamp-installer-common";
    };
    logos-design-system.url = "github:logos-co/logos-design-system";
    # It passes Qt SVG on, so it must build with our Qt: its own logos-nix gives
    # another Windows Qt ("detected mismatched Qt dependencies").
    logos-design-system.inputs.logos-nix.follows = "logos-nix";
    # The words and rules the two installer apps share. shell-common/Basecamp/Installer
    # holds a copy of its JavaScript; the shared-installer-words check keeps it
    # this revision.
    basecamp-installer-common = {
      url = "github:logos-co/basecamp-installer-common";
      inputs.logos-nix.follows = "logos-nix";
      inputs.logos-package.follows = "logos-package";
    };
    logos-view-module-runtime.url = "github:logos-co/logos-view-module-runtime";
    # ui-host links the same qt-host and protocol the app does.
    logos-view-module-runtime.inputs.logos-protocol.follows = "logos-protocol";
    logos-view-module-runtime.inputs.logos-plugin-qt.follows = "logos-plugin-qt";
    logos-view-module-runtime.inputs.logos-cpp-sdk.follows = "logos-cpp-sdk";
    nix-bundle-logos-module-install.url = "github:logos-co/nix-bundle-logos-module-install";
    nix-bundle-dir.url = "github:logos-co/nix-bundle-dir";
    logos-qt-mcp.url = "github:logos-co/logos-qt-mcp";
    nix-bundle-appimage.url = "github:logos-co/nix-bundle-appimage";
    nix-bundle-macos-app = {
      url = "github:logos-co/nix-bundle-macos-app";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.nix-bundle-dir.follows = "nix-bundle-dir";
    };
  };

  nixConfig = {
    extra-substituters = [ "https://cache.nix.logos.co/public" ];
    extra-trusted-public-keys = [ "public:zaDAOkd+E3cQyFm9J7qejQYd9HoLJc1SJvnk68hNWeI=" ];
  };

  outputs = { self, nixpkgs, logos-nix, logos-cpp-sdk, logos-protocol, logos-plugin-qt, logos-qt-sdk, logos-module, logos-module-loader-qt, logos-liblogos, logos-package-manager, logos-package-manager-module, logos-package-downloader-module, logos-storage-module, logos-capability-module, logos-intents-module, logos-modules-state-module, logos-package, logos-package-manager-ui, logos-app-manager-ui, logos-design-system, basecamp-installer-common, logos-view-module-runtime, logos-qt-mcp, nix-bundle-logos-module-install, nix-bundle-dir, nix-bundle-appimage, nix-bundle-macos-app }:
    let
      systems = [ "aarch64-darwin" "x86_64-darwin" "aarch64-linux" "x86_64-linux" ];
      # Build info (version + commit hashes) baked into the app binary so
      # the Dashboard can render it. Commits come from the flake inputs'
      # locked revs; self's rev is "dirty" when the checkout has uncommitted
      # changes or is overridden via a path input.
      revOf = input: input.rev or input.dirtyRev or "dirty";
      buildInfo = {
        # VERSION is only present on release branches. On master (pre-release
        # CI builds) there is no VERSION file, so fall back to a
        # "pre-release-{sha7}" string derived from self.rev — available on
        # every clean CI checkout. Dirty local builds lack self.rev and get
        # an empty string, which hides the badge (intentional for dev).
        version = if builtins.pathExists ./VERSION
          then nixpkgs.lib.removeSuffix "\n" (builtins.readFile ./VERSION)
          else if (self ? rev) then "pre-release-${builtins.substring 0 7 self.rev}" else "";
        commits = [
          { name = "logos-basecamp"; commit = revOf self; }
          { name = "logos-nix"; commit = revOf logos-nix; }
          { name = "logos-cpp-sdk"; commit = revOf logos-cpp-sdk; }
          { name = "logos-module"; commit = revOf logos-module; }
          { name = "logos-liblogos"; commit = revOf logos-liblogos; }
          { name = "logos-package-manager"; commit = revOf logos-package-manager; }
          { name = "logos-package-manager-module"; commit = revOf logos-package-manager-module; }
          { name = "logos-package-downloader-module"; commit = revOf logos-package-downloader-module; }
          { name = "logos-storage-module"; commit = revOf logos-storage-module; }
          { name = "logos-capability-module"; commit = revOf logos-capability-module; }
          { name = "logos-modules-state-module"; commit = revOf logos-modules-state-module; }
          { name = "logos-package"; commit = revOf logos-package; }
          { name = "logos-package-manager-ui"; commit = revOf logos-package-manager-ui; }
          { name = "logos-app-manager-ui"; commit = revOf logos-app-manager-ui; }
          { name = "logos-design-system"; commit = revOf logos-design-system; }
          { name = "basecamp-installer-common"; commit = revOf basecamp-installer-common; }
          { name = "logos-view-module-runtime"; commit = revOf logos-view-module-runtime; }
          { name = "logos-qt-mcp"; commit = revOf logos-qt-mcp; }
          { name = "nix-bundle-logos-module-install"; commit = revOf nix-bundle-logos-module-install; }
          { name = "nix-bundle-dir"; commit = revOf nix-bundle-dir; }
          { name = "nix-bundle-appimage"; commit = revOf nix-bundle-appimage; }
          { name = "nix-bundle-macos-app"; commit = revOf nix-bundle-macos-app; }
        ];
      };
      # The BUILD platform for a given target. Bundlers and code generators RUN
      # during the build, so on the x86_64-windows cross target they must come
      # from the build system -- taking them from packages.x86_64-windows would
      # hand the builder a PE it cannot execute.
      buildSystemFor = target:
        if target == "x86_64-windows" then "x86_64-linux" else target;

      # forAllSystems, plus the "x86_64-windows" pseudo-system. A cross
      # derivation's `system` attr is its BUILD platform, so the Windows
      # attributes evaluate anywhere and realise on x86_64-linux. Keying it as a
      # system rather than a package-name suffix is what lets the 34
      # `dep.packages.${system}.x` interpolations below stay untouched.
      forAllSystems = f: logos-nix.lib.forAllTargets ({ system, pkgs }:
        let buildSystem = buildSystemFor system; in f {
        inherit system pkgs;
        logosSdk = logos-cpp-sdk.packages.${system}.default;
        # The SAME output carries BOTH the target headers/CMake package AND the
        # logos-cpp-generator binary, so this is a SPLIT, not a swap: keep
        # logosSdk for -DLOGOS_CPP_SDK_ROOT and use logosSdkBuild wherever the
        # generator must RUN. Getting it backwards succeeds on native and, under
        # cross, puts a PE on the builder's PATH -- the symptom is
        # "logos-cpp-generator: command not found".
        logosSdkBuild = logos-cpp-sdk.packages.${buildSystem}.default;
        logosProtocolPkg = logos-protocol.packages.${system}.default;
        logosQtHost = logos-plugin-qt.packages.${system}.logos-qt-host;
        # HEADERS ONLY -- the Qt<->lp seam headers the generated dependency
        # wrapper in app/generated/ includes. Nothing links this.
        logosQtSdk = logos-qt-sdk.packages.${system}.default;
        logosModule = logos-module.packages.${system}.default;
        logosLiblogos = logos-liblogos.packages.${system}.default;
        logosPackageManagerLibrary = logos-package-manager.packages.${system}.lib;
        # Headers only: app.nix copies their generated API headers and nothing
        # else, and `.default` would compile the module just to provide them.
        logosPackageManagerModule = logos-package-manager-module.packages.${system}.headers-qt;
        logosPackageManagerModuleLib = logos-package-manager-module.packages.${system}.lib;
        logosPackageDownloaderModule = logos-package-downloader-module.packages.${system}.headers-qt;
        logosPackageDownloaderModuleLib = logos-package-downloader-module.packages.${system}.lib;
        logosStorageModuleLib = logos-storage-module.packages.${system}.lib;
        logosLiblogosPortable = logos-liblogos.packages.${system}.portable;
        logosPackageManagerModuleLibPortable = logos-package-manager-module.packages.${system}.lib-portable;
        logosCapabilityModule = logos-capability-module.packages.${system}.default;
        logosIntentsModule = logos-intents-module.packages.${system}.default;
        logosModulesStateModule = logos-modules-state-module.packages.${system}.default;
        logosPackageLib = logos-package.packages.${system}.lib;
        # Headers-only output (include/ with logos/semver.hpp + semver/, no
        # library). The app's AppsModel includes the shared semver comparator;
        # it links nothing from lgx, so the headers output keeps liblgx out of
        # the app entirely.
        logosPackageHeaders = logos-package.packages.${system}.headers;
        logosPackageManagerUI = logos-package-manager-ui.packages.${system}.default;
        logosAppManagerUI = logos-app-manager-ui.packages.${system}.default;
        logosDesignSystem = logos-design-system.packages.${system}.default;
        # Its source: the shared JavaScript, and the trust judge the app compiles in.
        basecampInstallerCommon = basecamp-installer-common.packages.${buildSystem}.default;
        logosViewModuleRuntime = logos-view-module-runtime.packages.${system}.default;
        # logos-qt-mcp is the QML inspector used by the UI test harness: source
        # plus a JS test framework, so Windows takes the build system's copy and
        # compiles the inspector like any other target. Shipping builds still
        # set enableInspector = false.
        logosQtMcp = logos-qt-mcp.packages.${buildSystem}.default;
        logosCppSdkSrc = logos-cpp-sdk.outPath;
        logosLiblogosSrc = logos-liblogos.outPath;
        logosPackageManagerModuleSrc = logos-package-manager-module.outPath;
        logosCapabilityModuleSrc = logos-capability-module.outPath;
        # Bundlers run ON the builder, so they are keyed by buildSystem, not by
        # the target. nix-bundle-dir in particular is ELF/Mach-O only (its
        # bundle.sh branches `file -b` -> Mach-O | ELF with no PE case), so on
        # Windows it must not be invoked at all -- see nix/app.nix.
        # Keyed by the TARGET, not buildSystem: the install bundler now does its
        # own host/target split internally -- it takes lgpm from the build
        # system (it runs there) and the .lgx bundler from the target (which
        # decides the variant name and library extension). Keying the whole
        # thing by buildSystem made it label a Windows package "linux-amd64"
        # and look for a .so payload that was really a .dll.
        installDev = nix-bundle-logos-module-install.bundlers.${system}.dev;
        installPortable = nix-bundle-logos-module-install.bundlers.${system}.portable;
        dirBundler = nix-bundle-dir.bundlers.${buildSystem}.qtApp;
        # Plain nixpkgs, not the logos-nix-overlaid `pkgs` above: the only
        # consumer is nix/windows-installer.nix, whose three tools (makensis,
        # imagemagick, binutils) the overlay does not touch.
        buildPkgs = nixpkgs.legacyPackages.${buildSystem};
      });
    in
    {
      packages = forAllSystems ({ pkgs, system, logosSdk, logosSdkBuild, logosProtocolPkg, logosQtHost, logosQtSdk, logosModule, logosLiblogos, logosLiblogosPortable, logosPackageManagerLibrary, logosPackageManagerModule, logosPackageManagerModuleLib, logosPackageManagerModuleLibPortable, logosPackageDownloaderModule, logosPackageDownloaderModuleLib, logosStorageModuleLib, logosPackageLib, logosPackageHeaders, logosPackageManagerUI, logosAppManagerUI, logosCapabilityModule, logosIntentsModule, logosModulesStateModule, logosDesignSystem, basecampInstallerCommon, logosViewModuleRuntime, logosQtMcp, installDev, installPortable, dirBundler, buildPkgs, ... }:
        let
          # Common configuration
          common = import ./nix/default.nix {
            inherit pkgs logosSdk logosProtocolPkg logosQtHost logosModule logosLiblogos;
          };
          src = ./.;

          # Basecamp's own UI shell: a privilege-free plugin that links Qt and
          # nothing else from this workspace, which nix/symbol-gate.nix enforces
          # across the in-process image set. It builds from the SAME `src` as
          # the app: Legacy (shells/legacy/) on shell-common/, which can only
          # see app/interfaces/, so it cannot include a host header even by
          # accident.
          mainUIPlugin = import ./nix/main-ui.nix {
            inherit pkgs common src logosDesignSystem;
          };

          packageManagerUIPlugin = logosPackageManagerUI;
          appManagerUIPlugin = logosAppManagerUI;

          # Pre-installed modules/plugins (bundle + lgpm install in one step).
          # Dev build: raw derivation (depends on /nix/store at runtime).
          # Distributed build: portable self-contained bundle. Off Windows that
          # portability comes from nix-bundle-dir; on Windows nix-bundle-lgx
          # takes its own `mkWindowsPayload` path instead and does not call
          # nix-bundle-dir at all. That is nix-bundle-lgx's business, not this
          # flake's -- a MODULE must not carry the Qt/OpenSSL/runtime DLLs the
          # host already ships in bin/, so the PE path needs a hostLibs strip
          # that nix-bundle-dir does not have yet. Unrelated to binBundleDir
          # below, which is the APP and therefore is the thing that ships them.
          installedDev = map installDev [
            logosPackageManagerModuleLib
            logosPackageDownloaderModuleLib
            logosCapabilityModule
            # The intent broker for app backends and core modules; Basecamp is
            # its presenter (app/intents/).
            logosIntentsModule
            # The module lifecycle registry. liblogos feeds it load/unload/crash
            # as sequenced facts, which is what lets a consumer stop polling --
            # PackageCoordinator's settle-timer inference is what this replaces.
            # Optional by construction: absent, the feed never arms.
            logosModulesStateModule
            packageManagerUIPlugin
            appManagerUIPlugin
            logosStorageModuleLib
          ];
          installedDistributed = map installPortable [
            logosPackageManagerModuleLibPortable
            logosPackageDownloaderModuleLib
            logosCapabilityModule
            logosIntentsModule
            logosModulesStateModule
            packageManagerUIPlugin
            appManagerUIPlugin
            logosStorageModuleLib
          ];

          # App package (development build)
          app = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosLiblogos logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit logosQtMcp mainUIPlugin;
            installedModules = installedDev;
          };

          # The same app bundling only what standalone mode (--module) loads,
          # so a module developer without the binary cache does not build the
          # downloader, storage or the package-manager UI.
          appStandalone = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosLiblogos logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit logosQtMcp mainUIPlugin;
            installedModules = map installDev [
              logosPackageManagerModuleLib
              logosCapabilityModule
              logosIntentsModule
              logosModulesStateModule
            ];
          };
          mkPluginTest = import ./nix/mkPluginTest.nix {
            standaloneApp = appStandalone;
            inherit logosQtMcp;
          };

          mockTests = import ./nix/mock-tests.nix { inherit pkgs src; };

          # The UI shell alone, against a fixture, with no Logos code linked.
          # Lowest-coupling way to run the UI -- and the first thing worth
          # standing up on a platform the runtime has not been ported to.
          shellPreview = import ./nix/shell-preview.nix {
            inherit pkgs common src mainUIPlugin;
          };
          appMock = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosLiblogos logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit mainUIPlugin;
            # The SAME plugins the real dev build stages. PMUI is real code
            # loaded from disk here — only the modules it talks to are faked —
            # so it has to actually be in the bundle.
            installedModules = installedDev;
            enableInspector = false;
            useMockBackend = true;
          };

          # App package (distributed build for DMG/AppImage)
          # Uses portable-compiled liblogos for portable variant selection
          appDistributed = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit mainUIPlugin;
            logosLiblogos = logosLiblogosPortable;
            installedModules = installedDistributed;
            portable = true;
            enableInspector = false;
          };

          # PORTABLE mock: the same fixture-backed backend, built the way the
          # shipped bundles are (portable liblogos, portable module variants,
          # no /nix/store references after bundling).
          appMockPortable = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit mainUIPlugin;
            logosLiblogos = logosLiblogosPortable;
            installedModules = installedDistributed;
            portable = true;
            enableInspector = false;
            useMockBackend = true;
          };

          # Distributed build with inspector enabled (for macOS integration tests)
          appDistributedWithInspector = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit logosQtMcp mainUIPlugin;
            logosLiblogos = logosLiblogosPortable;
            installedModules = installedDistributed;
            portable = true;
            enableInspector = true;
          };

          # A developer's own portable build (.#bin-bundle-dir-dev-portable,
          # what `nix run .#ui-dev-portable` runs): the inspector build, but it
          # installs packages under Logos's names whoever signed them, and keeps
          # its data in …/Logos/LogosBasecampDevPortable. Never published.
          appDevPortable = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit logosQtMcp mainUIPlugin;
            logosLiblogos = logosLiblogosPortable;
            installedModules = installedDistributed;
            portable = true;
            devPortable = true;
            enableInspector = true;
          };

          # What Logos publishes, and the bundles its tests run, hold Logos's
          # names to its signature (app/utils/CatalogNames.h): never a dev
          # portable build. `devPortable` sets the CMake option too (nix/app.nix).
          published = drv: assert !(drv.passthru.devPortable or false); drv;

          # appStandalone's portable twin: the three modules standalone mode
          # loads, portable variants, inspector on (developers and UI tests
          # drive it). Bundled below as app-standalone-portable.
          appStandalonePortable = import ./nix/app.nix {
            inherit pkgs common src basecampInstallerCommon logosModule logosSdk logosProtocolPkg logosQtHost logosQtSdk logosDesignSystem logosViewModuleRuntime logosPackageManagerModule logosPackageDownloaderModule logosPackageHeaders buildInfo logosSdkBuild;
            inherit logosQtMcp mainUIPlugin;
            logosLiblogos = logosLiblogosPortable;
            installedModules = map installPortable [
              logosPackageManagerModuleLibPortable
              logosCapabilityModule
              logosIntentsModule
              logosModulesStateModule
            ];
            portable = true;
            enableInspector = true;
          };

          # macOS app for testing (distributed build with inspector enabled)
          macosAppTest = if pkgs.stdenv.isDarwin then
            nix-bundle-macos-app.lib.${system}.mkMacOSApp {
              drv = published appDistributedWithInspector;
              name = "LogosBasecamp";
              bundle = dirBundler (published appDistributedWithInspector);
              icon = ./app/macos/logos.icns;
              infoPlist = ./app/macos/Info.plist.in;
              entitlements = ./app/macos/LogosBasecamp.entitlements;
            }
          else null;

          macosApp = if pkgs.stdenv.isDarwin then
            nix-bundle-macos-app.lib.${system}.mkMacOSApp {
              drv = published appDistributed;
              name = "LogosBasecamp";
              bundle = dirBundler (published appDistributed);
              icon = ./app/macos/logos.icns;
              infoPlist = ./app/macos/Info.plist.in;
              entitlements = ./app/macos/LogosBasecamp.entitlements;
            }
          else null;

          # (There is no ./nix/appimage.nix binding here. The shipped AppImage is
          # the `bin-appimage` output further down, built by nix-bundle-appimage.
          # A dead `appImage = import ./nix/appimage.nix ...` binding survived
          # here long after that file was removed, evaluating only because
          # nothing ever forced it.)

          # Self-contained directory bundle: appDistributed modules expect host Qt
          # via @rpath; qtApp copies Qt frameworks into lib/ and rewrites the binary.
          # (appDistributed alone is an intermediate used by AppImage / .app wrappers.)
          withMainProgram = drv: drv.overrideAttrs (old: {
            meta = (old.meta or {}) // {
              mainProgram = "LogosBasecamp";
            };
          });
          # dirBundler on EVERY platform, Windows included.
          #
          # The `winBundler = drv: drv` / `bundleFor` bypass that used to sit
          # here was placed on an explicit condition: "the real fix is a PE
          # branch in nix-bundle-dir's bundle.sh that skips relocation and keeps
          # Qt staging; when that lands, DELETE bundleFor". It has landed, and
          # this flake's root `nix-bundle-dir` input already resolves to it
          # (f843b8ec, which is `main`), so the condition is met and the bypass
          # is gone.
          #
          # Why it was never a working alternative: nix-bundle-dir does two
          # separable jobs. (a) RELOCATION -- rewriting rpaths / install names
          # so binaries stop pointing into /nix/store. (b) Qt STAGING -- the Qt
          # plugin scan, the QML module scan and qt.conf generation; that half
          # is FORMAT-AGNOSTIC and Windows needs it exactly as much as anywhere
          # else, because Qt plugins and QML module DLLs are LoadLibrary'd and
          # nothing in the import table reveals them.
          #
          # The bypass was argued for on the grounds that a PE needs none of
          # (a). Only the rpath REWRITING half of that is true, and the
          # measurement below is what corrects it: the un-bundled tree reaches
          # a third of its bin/ through 12 SYMLINKS into /nix/store, which no
          # amount of "PE imports are base names" makes portable. Phase 1's
          # `cp -aL` is what dereferences them, and skipping the bundler
          # skipped that as surely as it skipped (b).
          #
          # Measured, not assumed. Both trees were realised on x86_64-linux
          # from ONE tree -- same appDistributed derivation, the only variable
          # being whether dirBundler is applied -- and compared entry by entry:
          #
          #                              bypass(drv:drv)   dirBundler
          #     entries                              85         1740
          #     regular files                        59         1657
          #     symlinks                             12            0
          #     bytes                            259 MB       479 MB
          #     *.dll in bin/                        33           88
          #     bin/qt.conf                     MISSING      present
          #     lib/qt-6/…/platforms/qwindows.dll
          #                                     MISSING      present
          #     lib/qt-6 (plugins + qml)        MISSING   1533 files
          #     nix closure refs                     12            1
          #
          # Those 12 symlinks are the part that matters most, and they are why
          # "the bypass at least shipped the app" was never true. bin/Qt6Core
          # .dll, Qt6Gui.dll, Qt6Widgets.dll, Qt6Network.dll, Qt6RemoteObjects
          # .dll, libssl/libcrypto, libpng16, libzstd, libb2, pcre2 and
          # double-conversion were SYMLINKS into /nix/store. Copy that tree to
          # a Windows box -- the entire point of a portable bundle -- and every
          # one of them dangles: 0xC0000135, no output, before main(). The
          # bundled tree resolves all 12 into real files and has no symlink
          # left. Its single remaining nix reference is an inert /nix string
          # embedded in a PE's data, which imports nothing.
          #
          # 55 DLLs exist only in the bundled bin/: the Qt Quick / Controls /
          # Labs set the fixpoint sweep pulls in once the QML modules are
          # staged, plus libcurl and its TLS/HTTP2 chain mirrored beside the
          # package_downloader module that imports them.
          #
          # The one thing the bundler does NOT carry over: README.txt and
          # share/ (a .desktop file and a hicolor icon, 9 paths). That is not a
          # Windows regression -- bundle.sh Phase 1 copies bin/, lib/ and
          # extraDirs on EVERY platform, so the shipping Linux and macOS
          # bundles have never had them either; the bypass "kept" them only by
          # doing nothing at all. Both are dead weight off-store anyway:
          # README.txt is a build-info file whose every line is a /nix/store
          # path, and a .desktop file does nothing on Windows.
          #
          # Getting here also required three additions to the app's
          # passthru.extraClosurePaths (see nix/app.nix) -- qtdeclarative,
          # libjpeg.bin, sqlite.bin. Each was a build the bundler FAILED,
          # naming the missing DLL and the plugin that imported it, rather than
          # shipping a tree that dies before main(). That is the behaviour the
          # bypass was hiding.
          #
          # NOT demonstrated, stated plainly:
          #
          #  * None of this has been RUN on Windows, by this change or by CI,
          #    which has never executed a Windows binary. Every claim above is
          #    build-time and tree-shape only.
          #  * The two trees measured came from a harness that dropped ONE
          #    entry from installedDistributed -- packageManagerUIPlugin --
          #    because logos-package-manager-ui did not cross-compile at the rev
          #    this flake pinned then: its generated logos_sdk.h included
          #    package_manager_api.h, which was not produced for the Windows
          #    target. There was also a separate EVAL-time blocker, a
          #    logos-package-downloader-module with no x86_64-windows target.
          #
          #    BOTH have since been fixed upstream. `.#packages.x86_64-windows.*`
          #    now evaluates AND builds, and the resulting bundle DOES include
          #    package_manager_ui -- so the numbers above describe a tree that
          #    was missing a plugin which is no longer missing. Re-measure
          #    before quoting them.
          #
          #    (The cross build needs an x86_64-linux builder: logos_build_info.h
          #    is an x86_64-linux derivation, so it cannot run on an
          #    aarch64-darwin host without one.)
          binBundleDir = withMainProgram (dirBundler (published appDistributed));

          # The Windows installer wraps the SAME tree bin-bundle-dir ships --
          # it is a delivery format, not a second build. Its two modes (install
          # / extract-only) therefore carry identical bits, which is the only
          # thing that could be true here: portable is compile-time on Windows
          # (LOGOS_PORTABLE_BUILD) and appDistributed already chose it.
          windowsInstaller = import ./nix/windows-installer.nix {
            pkgs = buildPkgs;
            bundle = binBundleDir;
            version = common.version;
            icon = ./app/icons/logos.png;
          };
          binBundleDirMock = withMainProgram (dirBundler appMockPortable);
          binBundleDirInspector = withMainProgram (dirBundler (published appDistributedWithInspector));
          binBundleDirDevPortable = withMainProgram (dirBundler appDevPortable);
          appStandalonePortableBundle = withMainProgram (dirBundler appStandalonePortable);
          mkUiDev = name: basecamp: pkgs.writeShellApplication {
            inherit name;
            text = ''
              common="$PWD/shell-common" legacy="$PWD/shells/legacy" basecampium="$PWD/shells/basecampium"
              if [ ! -d "$common/Basecamp" ] || [ ! -d "$legacy/Basecamp" ] || [ ! -d "$basecampium/Basecamp" ]; then
                echo "${name}: no shell-common/Basecamp, shells/legacy/Basecamp or shells/basecampium/Basecamp under $PWD — run it from the logos-basecamp checkout" >&2
                exit 1
              fi
              echo "${name}: shell QML from $common, $legacy and $basecampium (saves are hot reloaded)"
              DEV_QML_PATH="$common:$legacy:$basecampium" exec ${basecamp} "$@"
            '';
          };

          # tests/fixtures/depsvc, the one compiled core-module fixture, built
          # ONCE. Two consumers draw on it: `depsvc-lgx` below (the .lgx the
          # dependency-gate doc-test installs) and the installed trees the UI
          # suite seeds into its user dir. PMU's builder: already locked, and
          # its mingw Qt is the bundle's.
          depsvcModule =
            let builder = logos-package-manager-ui.inputs.logos-module-builder; in
            (builder.lib.mkLogosModule {
              src = ./tests/fixtures/depsvc;
              configFile = ./tests/fixtures/depsvc/metadata.json;
              flakeInputs = { logos-module-builder = builder; };
            }).packages.${system};
          depsvcInstalledDev = installDev depsvcModule.default;
          depsvcInstalledPortable = installPortable depsvcModule.default;

          # Hoisted so shutdown-test can read the elapsed time for the combined PR-gate budget.
          integrationTest = import ./nix/integration-test.nix {
            inherit pkgs src logosQtMcp; appPkg = app;
            lgx = logos-package.packages.${buildPkgs.stdenv.hostPlatform.system}.lgx;
            seedModules = [ depsvcInstalledDev ];
          };
          integrationTestBundle = import ./nix/integration-test.nix {
            inherit pkgs src;
            lgx = logos-package.packages.${buildPkgs.stdenv.hostPlatform.system}.lgx;
            fixtureVariantSuffix = "";
            appPkg = macosAppTest;
            inherit logosQtMcp;
            appBin = "${macosAppTest}/LogosBasecamp.app/Contents/MacOS/LogosBasecamp";
            seedModules = [ depsvcInstalledPortable ];
          };
        in
        {
          # Individual outputs.
          main-ui-plugin = mainUIPlugin;
          package-manager-ui-plugin = packageManagerUIPlugin;
          app-manager-ui-plugin = appManagerUIPlugin;
          app = app;

          # Dev host for one app: nix run .#app-standalone -- --module <path>
          # (README, "Standalone Mode").
          app-standalone = appStandalone;

          # Standalone mode with dependencies resolved: what
          # logos-module-builder's `nix run .` / `.#ui-dev` launch.
          #   nix run .#dev -- --module <install root> --dep <name>=<flake ref> ...
          dev = import ./nix/dev.nix {
            inherit pkgs system logosQtMcp;
            standaloneApp = appStandalone;
            lgpm = logos-package-manager.packages.${system}.cli;
          };
          # The same around the portable build — what users run — with the
          # portable lgpm, which installs portable variants. What
          # logos-module-builder's `.#ui-dev-portable` launches.
          dev-portable = import ./nix/dev.nix {
            inherit pkgs system logosQtMcp;
            standaloneApp = appStandalonePortableBundle;
            lgpm = logos-package-manager.packages.${system}.cli-portable;
            portable = true;
          };

          # Basecamp against the fixture-backed mock — no Logos runtime at all.
          # Run: nix run .#app-mock        (see mock/README.md)
          app-mock = appMock;

          # The same, bundled portable: a self-contained directory with no
          # /nix/store references, no Logos runtime and no network. This is the
          # one to hand to someone who just wants to run the UI.
          #   nix build .#bin-bundle-dir-mock && ./result/bin/LogosBasecamp
          bin-bundle-dir-mock = binBundleDirMock;

          # Correctness gate for the mock itself. Cheap (no app build), and the
          # thing that stops mock/ from rotting: it compiles against Basecamp's
          # own sources and against MockStore from logos-protocol, so an SDK bump
          # can break it silently otherwise. Like symbol-gate, this needs an
          # explicit `nix build .#mock-tests -L` step in CI — the checks entry
          # below does not run on its own.
          mock-tests = mockTests;

          # nix run .#shell-preview   (see shell-preview/README.md)
          shell-preview = shellPreview;

          # Self-contained flat directory (bin/ + lib/ with Qt).
          # Run: nix run .#bin-bundle-dir
          bin-bundle-dir = binBundleDir;

          # Test-only twin of bin-bundle-dir WITH the QML inspector compiled in,
          # so logos-qt-mcp can connect and drive the UI headlessly. Identical to
          # the shipping bundle in every other respect.
          #
          # The inspector is a compile-time feature and is deliberately OFF in the
          # shipping bin-bundle-dir / appimage / macos outputs — we do NOT ship
          # the inspector in release builds. This output exists purely so the
          # package-manager doc-test can install and exercise modules through
          # the real bundled UI; it is not a release artifact.
          # Build: nix build .#bin-bundle-dir-inspector
          bin-bundle-dir-inspector = binBundleDirInspector;

          # A developer's own portable build: the inspector one, but it
          # installs packages under Logos's names whoever signed them, in its
          # own folder (…/Logos/LogosBasecampDevPortable). Never published.
          # Run: nix run .#bin-bundle-dir-dev-portable
          bin-bundle-dir-dev-portable = binBundleDirDevPortable;

          # Portable dev host for one app: loads `#install-portable` output.
          #   ./result/bin/LogosBasecamp --module <app>/result-install-portable
          app-standalone-portable = appStandalonePortableBundle;

          # QML Inspector MCP server: nix build .#mcp-server -o result-mcp
          mcp-server = logos-qt-mcp.packages.${system}.mcp-server;

          # Full logos-qt-mcp package (includes test-framework, mcp-server, qt-plugin)
          # Use: nix build .#logos-qt-mcp -o result-mcp
          # Then: LOGOS_QT_MCP=./result-mcp node tests/ui-tests.mjs --ci ./result/bin/LogosBasecamp
          logos-qt-mcp = logosQtMcp;

          # Doc-test fixtures, as outputs so a spec's Windows leg can stage them
          # like the bundle. basecamp-intents: its QML-only apps, as files.
          # The apps already installed (installed/plugins/<app>, content hashes
          # included), so stage.sh only copies -- on any platform. Installed for
          # the TARGET's portable variant, which is what the bundle accepts.
          intents-fixtures = buildPkgs.runCommandLocal "basecamp-intents-fixtures" {
            nativeBuildInputs = [ buildPkgs.nodejs ];
            LGX_VARIANT = {
              "x86_64-linux" = "linux-x86_64";
              "aarch64-linux" = "linux-arm64";
              "x86_64-darwin" = "darwin-x86_64";
              "aarch64-darwin" = "darwin-arm64";
              "x86_64-windows" = "windows-x86_64";
            }.${system};
            LGX_CLI = "${logos-package.packages.${buildPkgs.stdenv.hostPlatform.system}.lgx}/bin/lgx";
          } ''
            cp -r ${./tests/fixtures/intents} $out
            chmod -R u+w $out
            bash ${./tests/fixtures}/intents/build-installed.sh $out/installed
          '';
          # basecamp-dependency-gate: the module that spec writes out, as an .lgx
          # (same build as the UI suite's seeded depsvc, see depsvcModule).
          depsvc-lgx = depsvcModule.lgx-portable;

          # Standalone mode end to end (`--module`), through mkPluginTest: a
          # QML-only app that calls a core dependency through the bridge, and
          # the builder's ui-qml-backend template, whose backend runs in ui-host.
          standalone-fixture = buildPkgs.runCommandLocal "standalone-fixture" { } ''
            mkdir -p $out/plugins
            cp -r ${./tests/fixtures/standalone/standalone_fixture} $out/plugins/standalone_fixture
          '';
          standalone-backend-fixture =
            let builder = logos-package-manager-ui.inputs.logos-module-builder; in
            (builder.lib.mkLogosQmlModule {
              src = ./tests/fixtures/standalone-backend;
              configFile = ./tests/fixtures/standalone-backend/metadata.json;
              flakeInputs = { logos-module-builder = builder; };
            }).packages.${system}.install;
          standalone-test = mkPluginTest {
            inherit pkgs;
            name = "standalone-test";
            installPkg = self.packages.${system}.standalone-fixture;
            testFiles = [ ./tests/standalone-tests.mjs ];
          };
          standalone-hot-reload-test = mkPluginTest {
            inherit pkgs;
            name = "standalone-hot-reload-test";
            installPkg = self.packages.${system}.standalone-fixture;
            setup = ''
              export HOT_RELOAD_SRC="$TMPDIR/hot-reload-src"
              cp -r ${./tests/fixtures/standalone/standalone_fixture} "$HOT_RELOAD_SRC"
              chmod -R u+w "$HOT_RELOAD_SRC"
            '';
            extraArgs = "--qml-source standalone_fixture=$HOT_RELOAD_SRC";
            testFiles = [ ./tests/standalone-hot-reload-tests.mjs ];
          };
          standalone-backend-test = mkPluginTest {
            inherit pkgs;
            name = "standalone-backend-test";
            installPkg = self.packages.${system}.standalone-backend-fixture;
            testFiles = [ ./tests/standalone-backend-tests.mjs ];
          };
          # The same .rep backend run as a core module ("backend": "module"),
          # installed next to a QML-only app that tries to reach it.
          standalone-module-backend-fixture =
            let
              builder = logos-package-manager-ui.inputs.logos-module-builder;
              # An installed module that happens to be named like an app's
              # backend (shadow_backend): depsvc under another name.
              shadowConfig = builtins.toFile "metadata.json" (builtins.toJSON (
                builtins.fromJSON (builtins.readFile ./tests/fixtures/depsvc/metadata.json)
                // { name = "shadow_backend"; main = "shadow_backend_plugin"; }));
              shadowSrc = buildPkgs.runCommandLocal "shadow-backend-src" { } ''
                cp -r ${./tests/fixtures/depsvc} $out
                chmod -R u+w $out
                cp ${shadowConfig} $out/metadata.json
                mv $out/src/depsvc_impl.h $out/src/shadow_backend_impl.h
                mv $out/src/depsvc_impl.cpp $out/src/shadow_backend_impl.cpp
                sed -i -e 's/depsvc_impl/shadow_backend_impl/g' -e 's/DepsvcImpl/ShadowBackendImpl/g' \
                  -e 's/DepsvcModulePlugin/ShadowBackendModulePlugin/g' \
                  $out/CMakeLists.txt $out/src/*
              '';
              shadowModule = installDev (builder.lib.mkLogosModule {
                src = shadowSrc;
                configFile = shadowConfig;
                flakeInputs = { logos-module-builder = builder; };
              }).packages.${system}.default;
              app = (builder.lib.mkLogosQmlModule {
                src = ./tests/fixtures/standalone-module-backend;
                configFile = ./tests/fixtures/standalone-module-backend/metadata.json;
                flakeInputs = { logos-module-builder = builder; };
              }).packages.${system}.install;
            in buildPkgs.runCommandLocal "standalone-module-backend-fixture" { } ''
              mkdir -p $out
              cp -r ${app}/. $out/
              chmod -R u+w $out
              cp -r ${./tests/fixtures/standalone/backend_intruder} $out/plugins/backend_intruder

              # Two apps whose backend is really depsvc, an installed module
              # (the victim): one names it as its backend, one names its own
              # <app>_backend but ships a plugin that calls itself depsvc.
              cp -r ${depsvcInstalledDev}/modules/. $out/modules/
              chmod -R u+w $out/modules
              # The intruder's dependency, so the access rule, not a missing
              # module, is what refuses its package_downloader call.
              cp -r ${installDev logosPackageDownloaderModuleLib}/modules/. $out/modules/
              chmod -R u+w $out/modules
              so=$(find ${depsvcInstalledDev}/modules -name 'depsvc_plugin.*' | head -1)
              [ -n "$so" ] || { echo "no depsvc plugin"; exit 1; }
              ext="''${so##*.}"
              src=$out/plugins/module_backend_fixture
              hijack() {  # app name, backend it claims, plugin file name
                d=$out/plugins/$1
                mkdir -p $d
                cp "$so" "$d/$3.$ext"
                printf 'import QtQuick\nItem { objectName: "%s.root" }\n' "$1" > $d/Main.qml
                ${buildPkgs.jq}/bin/jq --arg n "$1" --arg b "$2" --arg m "$3" \
                  '.name = $n | .display_name = $n | .backend = $b | .main = $m | .view = "Main.qml"' \
                  $src/metadata.json > $d/metadata.json
                ${buildPkgs.jq}/bin/jq --arg n "$1" --arg b "$2" --arg f "$3.$ext" \
                  '.name = $n | .display_name = $n | .backend = $b | .view = "Main.qml" | .main |= map_values($f)' \
                  $src/manifest.json > $d/manifest.json
              }
              hijack hijack_by_name depsvc depsvc_plugin
              hijack hijack_by_plugin hijack_by_plugin_backend hijack_by_plugin_backend_plugin

              # An app "shadow" whose backend name is that installed module's.
              cp -r ${shadowModule}/modules/. $out/modules/
              chmod -R u+w $out/modules
              hijack shadow shadow_backend shadow_backend_plugin
            '';
          standalone-module-backend-test = mkPluginTest {
            inherit pkgs;
            name = "standalone-module-backend-test";
            installPkg = self.packages.${system}.standalone-module-backend-fixture;
            testFiles = [ ./tests/standalone-module-backend-tests.mjs ];
          };
          # intents_module end to end. The requester is opened (--module); the
          # providers, a core module and an app, are only available
          # (--modules-dir), so picking one is what starts it. All built with
          # the builder intents_module itself uses, and bind it by its contract.
          intents-module-fixture =
            let builder = logos-intents-module.inputs.logos-module-builder;
            in (builder.lib.mkLogosQmlModule {
              src = ./tests/fixtures/intents-module/intent_module_requester;
              configFile = ./tests/fixtures/intents-module/intent_module_requester/metadata.json;
              flakeInputs = { logos-module-builder = builder; inherit logos-intents-module; };
            }).packages.${system}.install;
          intents-module-providers =
            let
              builder = logos-intents-module.inputs.logos-module-builder;
              echo = installDev (builder.lib.mkLogosModule {
                src = ./tests/fixtures/intents-module/intent_echo_provider;
                configFile = ./tests/fixtures/intents-module/intent_echo_provider/metadata.json;
                flakeInputs = { logos-module-builder = builder; inherit logos-intents-module; };
              }).packages.${system}.default;
              app = (builder.lib.mkLogosQmlModule {
                src = ./tests/fixtures/intents-module/intent_app_provider;
                configFile = ./tests/fixtures/intents-module/intent_app_provider/metadata.json;
                flakeInputs = { logos-module-builder = builder; inherit logos-intents-module; };
              }).packages.${system}.install;
            in buildPkgs.runCommandLocal "intents-module-providers" { } ''
              mkdir -p $out
              cp -r ${app}/. $out/
              chmod -R u+w $out
              cp -r ${echo}/modules/. $out/modules/
            '';
          intents-module-test = mkPluginTest {
            inherit pkgs;
            name = "intents-module-test";
            installPkg = self.packages.${system}.intents-module-fixture;
            modulesDir = self.packages.${system}.intents-module-providers;
            testFiles = [ ./tests/intents-module-tests.mjs ];
            extraArgs = "--intents-attention interactive";
          };
          # A single module dir is refused, so its siblings never reach the
          # scanners or dependency resolution.
          standalone-rejects-module-dir = pkgs.runCommand "standalone-rejects-module-dir" { } ''
            export QT_QPA_PLATFORM=offscreen HOME="$TMPDIR"
            if ${appStandalone}/bin/LogosBasecamp \
                 --module ${self.packages.${system}.standalone-fixture}/plugins/standalone_fixture \
                 --user-dir "$TMPDIR/u" > log 2>&1; then
              cat log; echo "a single module dir was accepted"; exit 1
            fi
            grep -q "is a single module" log || { cat log; exit 1; }
            touch $out
          '';

          # Smoke test (also exposed as a package so it can be built standalone)
          smoke-test = import ./nix/smoke-test.nix { inherit pkgs; appPkg = app; };

          # One-runtime symbol gate. Asserts the logos C++ runtime (TokenManager,
          # StoreRegistry, LogosAPI, LogosAPIClient) is DEFINED exactly once across
          # the images that share one process. The assertion is exactly-one and
          # deliberately does NOT name an owner: liblogos_core stopped being the
          # provider when the runtime became real shared libraries, and it is
          # liblogos_protocol and liblogos_qt_host that define these types today.
          # A second definition is a second TokenManager and every cross-module
          # call is refused at runtime with no build diagnostic.
          # Build: nix build .#symbol-gate  (CI: the "One-runtime symbol gate"
          # step in test-linux, test-macos AND build-windows runs this and its
          # negative control -- Windows being the one where a duplicate is fatal,
          # since PE has no symbol interposition to collapse it)
          symbol-gate = import ./nix/symbol-gate.nix { inherit pkgs; appPkg = app; };

          # Negative control for the above. Plants a REAL duplicate runtime where
          # an in-process consumer goes and asserts the gate REJECTS it. Ship both
          # or neither: an absence assertion that has never been seen to fail is
          # indistinguishable from a broken one.
          # Build: nix build .#symbol-gate-negative
          symbol-gate-negative = import ./nix/symbol-gate.nix {
            inherit pkgs; appPkg = app; negativeControl = true;
          };

          # One library name staged twice -- lib/ and beside a module -- must
          # mean the same build: macOS binds to lib/, Linux to the sibling.
          # Over the BUNDLE, since the duplication is the bundler's doing.
          # Build: nix build .#link-gate  (CI: build-appimage, build-macos-app)
          link-gate = import ./nix/link-gate.nix {
            inherit pkgs; bundlePkg = binBundleDir;
          };

          # Negative control for the above. Ship both or neither.
          # Build: nix build .#link-gate-negative
          link-gate-negative = import ./nix/link-gate.nix {
            inherit pkgs; bundlePkg = binBundleDir; negativeControl = true;
          };

          # ui_qml sandbox-escape regression test (F-008). Focused C++ unit test:
          # builds a real malicious QML plugin and asserts the production sandbox
          # refuses to load it; and a sandboxed view shows a theme's icon pack.
          # Build: nix build .#sandbox-test
          sandbox-test = import ./nix/sandbox-test.nix { inherit pkgs src logosDesignSystem; };

          # Pure-model unit tests (AppsModel install-status logic, etc.). Same
          # shape as sandbox-test — standalone QtTest project, no app launch,
          # no IPC. Build: nix build .#unit-tests
          unit-tests = import ./nix/unit-tests.nix {
            inherit pkgs src basecampInstallerCommon logosPackageHeaders logosPackageLib logosPackageManagerLibrary logosDesignSystem;
            logosViewModuleRuntimeSrc = logos-view-module-runtime;
          };

          # QML component tests (Qt Quick Test)
          qml-tests = import ./nix/qml-tests.nix {
            inherit pkgs src basecampInstallerCommon logosPackageHeaders logosDesignSystem;
          };

          # A shell built from the shell API alone (tests/test-shell/), loaded
          # as Basecamp loads a shell: Settings, Repositories, the theme.
          test-shell = import ./nix/test-shell.nix { inherit pkgs src logosDesignSystem; };
          # Basecampium (shells/basecampium/) on the fixture host and its frame
          # over Basecamp's frame service (tests/basecampium/).
          basecampium-test = import ./nix/basecampium-test.nix { inherit pkgs src logosDesignSystem; };

          # Coverage report for the unit-test suite: same targets as
          # .#unit-tests, compiled with --coverage and reported via gcovr.
          # Report-only for now (failUnderLine = 0) — raise the threshold as
          # the test plan phases land to make it a gate.
          # Build: nix build .#coverage -L && open result/coverage.html
          coverage = import ./nix/coverage.nix {
            inherit pkgs src basecampInstallerCommon logosPackageHeaders logosPackageLib logosPackageManagerLibrary logosDesignSystem;
            logosViewModuleRuntimeSrc = logos-view-module-runtime;
            failUnderLine = 0;
          };

          # Integration test (UI tests via Qt Inspector)
          integration-test = integrationTest;

          # Host-services grant guard. Asserts that a NON-"core" identity
          # (ui-host running package_manager_ui) actually completes a
          # capability-gated call chain — i.e. that capability_module really
          # received its token_registry/token_delivery grant from the loader
          # basecamp pins, rather than failing closed. See
          # nix/host-services-test.nix and tests/host-services-assert.mjs.
          # Build: nix build .#host-services-test
          host-services-test = import ./nix/host-services-test.nix {
            inherit pkgs src logosQtMcp; appPkg = app;
          };

          # Copies of Package Manager in the user's dirs are moved aside or
          # refused, against the real core and package manager.
          # Build: nix build .#builtin-apps-test
          builtin-apps-test = import ./nix/builtin-apps-test.nix {
            inherit pkgs src logosQtMcp; appPkg = app;
          };

          # Shutdown tests (SIGTERM, SIGINT, Ctrl+Q / ⌘Q). Spawns a fresh
          # app per case and asserts orderly exit (code 0).
          shutdown-test = import ./nix/shutdown-test.nix {
            inherit pkgs src logosQtMcp;
            appPkg = app;
            uiTestRun = if pkgs.stdenv.isDarwin then integrationTestBundle else integrationTest;
          };

          # Lifecycle tests (install gates, failure paths, uninstall cascades,
          # module IPC, restart): a fresh app and user dir per test. Nightly
          # (.github/workflows/nightly.yml), deliberately not in `checks`: it
          # has no place inside the PR gate's budget.
          lifecycle-test = import ./nix/lifecycle-test.nix {
            inherit pkgs src logosQtMcp; appPkg = app;
            lgx = logos-package.packages.${buildPkgs.stdenv.hostPlatform.system}.lgx;
          };

          # Where apps download from, end to end: onboarding's choice, then
          # the App Manager and the Package Manager in each state.
          download-source-test = import ./nix/download-source-test.nix {
            inherit pkgs src logosQtMcp; appPkg = app;
          };

          # Default package
          default = app;
        } // pkgs.lib.optionalAttrs (!pkgs.stdenv.hostPlatform.isWindows) {
          # Basecamp with the shell's QML hot reloaded from the checkout
          # (DEV_QML_PATH, README "Hot reloading Basecamp's own QML"). Run from
          # the repo root: `nix run .#ui-dev`; arguments pass through. Never a
          # default of the app itself: shell QML runs unsandboxed.
          #   ui-dev           the dev build (.#app): -dev module variants
          #   ui-dev-portable  the dev portable build (bin-bundle-dir-dev-portable): the
          #                    variants the published catalogue ships
          ui-dev = mkUiDev "logos-basecamp-ui-dev" "${app}/bin/LogosBasecamp";
          ui-dev-portable = mkUiDev "logos-basecamp-ui-dev-portable"
            "${binBundleDirDevPortable}/bin/LogosBasecamp";
        } // pkgs.lib.optionalAttrs pkgs.stdenv.hostPlatform.isWindows {
          # nix build .#packages.x86_64-windows.bin-installer
          bin-installer = windowsInstaller;
        } // pkgs.lib.optionalAttrs pkgs.stdenv.isLinux {
          bin-appimage = nix-bundle-appimage.lib.${system}.mkAppImage {
            drv = published appDistributed;
            name = "logos-basecamp";
            bundle = dirBundler (published appDistributed);
            desktopFile = ./assets/logos-basecamp.desktop;
            icon = ./app/icons/logos.png;
          };
        } // pkgs.lib.optionalAttrs pkgs.stdenv.isDarwin {
          bin-macos-app = macosApp;
          smoke-test-bundle = import ./nix/smoke-test.nix {
            inherit pkgs;
            appPkg = macosApp;
            appBin = "${macosApp}/LogosBasecamp.app/Contents/MacOS/LogosBasecamp";
          };
          integration-test-bundle = import ./nix/integration-test.nix {
            inherit pkgs src;
            lgx = logos-package.packages.${buildPkgs.stdenv.hostPlatform.system}.lgx;
            fixtureVariantSuffix = "";
            appPkg = macosAppTest;
            inherit logosQtMcp;
            appBin = "${macosAppTest}/LogosBasecamp.app/Contents/MacOS/LogosBasecamp";
            seedModules = [ depsvcInstalledPortable ];
          };
          host-services-test-bundle = import ./nix/host-services-test.nix {
            inherit pkgs src;
            appPkg = macosAppTest;
            inherit logosQtMcp;
            appBin = "${macosAppTest}/LogosBasecamp.app/Contents/MacOS/LogosBasecamp";
          };
        }
      );

      # nix run .                   → dev build  (depends on /nix/store at runtime)
      # nix run .#bin-bundle-dir    → self-contained bundle (Qt frameworks in lib/)
      apps = forAllSystems ({ system, ... }: {
        default = {
          type = "app";
          program = "${self.packages.${system}.app}/bin/LogosBasecamp";
        };
        dev = {
          type = "app";
          program = "${self.packages.${system}.dev}/bin/logos-basecamp-dev";
        };
        dev-portable = {
          type = "app";
          program = "${self.packages.${system}.dev-portable}/bin/logos-basecamp-dev-portable";
        };
        bin-bundle-dir = {
          type = "app";
          program = "${self.packages.${system}.bin-bundle-dir}/bin/LogosBasecamp";
        };
      } // nixpkgs.lib.optionalAttrs (self.packages.${system} ? ui-dev) {
        ui-dev = {
          type = "app";
          program = "${self.packages.${system}.ui-dev}/bin/logos-basecamp-ui-dev";
        };
        ui-dev-portable = {
          type = "app";
          program = "${self.packages.${system}.ui-dev-portable}/bin/logos-basecamp-ui-dev-portable";
        };
      });

      # For other flakes. mkPluginTest runs a UI app's integration tests
      # against app-standalone; logos-module-builder wires it up for ui_qml
      # modules that pass `logosBasecamp` (nix/mkPluginTest.nix).
      lib = forAllSystems ({ system, ... }: {
        mkPluginTest = import ./nix/mkPluginTest.nix {
          standaloneApp = self.packages.${system}.app-standalone;
          logosQtMcp = self.packages.${system}.logos-qt-mcp;
        };
      });

      checks = forAllSystems ({ pkgs, system, ... }: {
        # The copy of the shared installer JavaScript is the pinned revision's,
        # and no shell QML writes one of its phrases again.
        shared-installer-words = let
          common = basecamp-installer-common.packages.${buildSystemFor system}.default;
        in pkgs.runCommand "logos-basecamp-shared-installer-words" {
          nativeBuildInputs = [ pkgs.python3 ];
        } ''
          cd ${./.}
          diff -r ${common}/qml/Installer shell-common/Basecamp/Installer \
            || { echo "shell-common/Basecamp/Installer is not the pinned basecamp-installer-common: run scripts/sync-installer-common.sh"; exit 1; }
          python3 ${common}/tools/shared-words-check ${common}/qml/Installer shell-common shells \
            --skip shell-common/Basecamp/Installer --allow tests/shared-words-allow.txt
          touch $out
        '';
        # The shell's QML takes colours and sizes from the design system's
        # Theme; the few with no token are in tests/theme-literals-allow.txt.
        theme-literals = pkgs.runCommand "logos-basecamp-theme-literals" {
          nativeBuildInputs = [ pkgs.python3 ];
        } ''
          cd ${./.}
          python3 tests/theme-literals-check shell-common/Basecamp shells --allow tests/theme-literals-allow.txt
          touch $out
        '';
        smoke-test = self.packages.${system}.smoke-test;
        sandbox-test = self.packages.${system}.sandbox-test;
        unit-tests = self.packages.${system}.unit-tests;
        qml-tests = self.packages.${system}.qml-tests;
        test-shell = self.packages.${system}.test-shell;
        basecampium-test = self.packages.${system}.basecampium-test;
        integration-test = self.packages.${system}.integration-test;
        shutdown-test = self.packages.${system}.shutdown-test;
        download-source-test = self.packages.${system}.download-source-test;
        host-services-test = self.packages.${system}.host-services-test;
        builtin-apps-test = self.packages.${system}.builtin-apps-test;
        symbol-gate = self.packages.${system}.symbol-gate;
        symbol-gate-negative = self.packages.${system}.symbol-gate-negative;
        mock-tests = self.packages.${system}.mock-tests;
      } // pkgs.lib.optionalAttrs (!pkgs.stdenv.hostPlatform.isWindows) {
        standalone-test = self.packages.${system}.standalone-test;
        standalone-backend-test = self.packages.${system}.standalone-backend-test;
        standalone-module-backend-test = self.packages.${system}.standalone-module-backend-test;
        standalone-hot-reload-test = self.packages.${system}.standalone-hot-reload-test;
        standalone-rejects-module-dir = self.packages.${system}.standalone-rejects-module-dir;
        link-gate = self.packages.${system}.link-gate;
        link-gate-negative = self.packages.${system}.link-gate-negative;
      });

      devShells = forAllSystems ({ pkgs, logosSdk, logosProtocolPkg, logosQtHost, logosModule, logosLiblogos, logosPackageManagerLibrary, logosPackageManagerModule, logosCapabilityModule, logosPackageLib, logosDesignSystem, logosCppSdkSrc, logosLiblogosSrc, logosPackageManagerModuleSrc, logosCapabilityModuleSrc, ... }: {
        default = pkgs.mkShell {
          nativeBuildInputs = [
            pkgs.cmake
            pkgs.ninja
            pkgs.pkg-config
          ];
          buildInputs = [
            pkgs.qt6.qtbase
            pkgs.qt6.qtremoteobjects
            pkgs.zstd
            pkgs.krb5
            pkgs.abseil-cpp
          ];

          shellHook = ''
            # Nix package paths (pre-built for host system)
            export LOGOS_CPP_SDK_ROOT="${logosSdk}"
            export LOGOS_PROTOCOL_ROOT="${logosProtocolPkg}"
            export LOGOS_QT_HOST_ROOT="${logosQtHost}"
            export LOGOS_MODULE_ROOT="${logosModule}"
            export LOGOS_LIBLOGOS_ROOT="${logosLiblogos}"
            export LOGOS_PACKAGE_MANAGER_ROOT="${logosPackageManagerLibrary}"
            export LOGOS_CAPABILITY_MODULE_ROOT="${logosCapabilityModule}"
            export LGX_ROOT="${logosPackageLib}"
            export LOGOS_DESIGN_SYSTEM_ROOT="${logosDesignSystem}"

            # Source paths for iOS builds (from flake inputs)
            export LOGOS_CPP_SDK_SRC="${logosCppSdkSrc}"
            export LOGOS_LIBLOGOS_SRC="${logosLiblogosSrc}"
            export LOGOS_PACKAGE_MANAGER_MODULE_SRC="${logosPackageManagerModuleSrc}"
            export LOGOS_CAPABILITY_MODULE_SRC="${logosCapabilityModuleSrc}"

            echo "Logos Basecamp development environment"
            echo ""
            echo "Nix packages (host builds):"
            echo "  LOGOS_CPP_SDK_ROOT: $LOGOS_CPP_SDK_ROOT"
            echo "  LOGOS_MODULE_ROOT: $LOGOS_MODULE_ROOT"
            echo "  LOGOS_LIBLOGOS_ROOT: $LOGOS_LIBLOGOS_ROOT"
            echo "  LOGOS_PACKAGE_MANAGER_ROOT: $LOGOS_PACKAGE_MANAGER_ROOT"
            echo "  LOGOS_CAPABILITY_MODULE_ROOT: $LOGOS_CAPABILITY_MODULE_ROOT"
            echo "  LGX_ROOT: $LGX_ROOT"
            echo "  LOGOS_DESIGN_SYSTEM_ROOT: $LOGOS_DESIGN_SYSTEM_ROOT"
            echo ""
            echo "Source paths (for iOS builds):"
            echo "  LOGOS_CPP_SDK_SRC: $LOGOS_CPP_SDK_SRC"
            echo "  LOGOS_LIBLOGOS_SRC: $LOGOS_LIBLOGOS_SRC"
            echo "  LOGOS_PACKAGE_MANAGER_MODULE_SRC: $LOGOS_PACKAGE_MANAGER_MODULE_SRC"
            echo "  LOGOS_CAPABILITY_MODULE_SRC: $LOGOS_CAPABILITY_MODULE_SRC"
          '';
        };
      });
    };
}

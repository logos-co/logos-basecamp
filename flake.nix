{
  description = "Logos Basecamp — Qt6 desktop host shell on logos-core-nim";

  inputs = {
    logos-sdk-common.url = "github:logos-co/logos-sdk-common/515dd92de549d66792483e4f335bb1c69dcc402e";
    nixpkgs.follows = "logos-sdk-common/nixpkgs";

    logos-sdk-cpp = {
      url = "github:logos-co/logos-sdk-cpp/master";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
    };

    # Core and logosd keep their own nimble.lock-pinned logos-sdk-common (e701e580)
    # until core relocks to >= 515dd92.
    logos-core-nim = {
      url = "github:logos-co/logos-core-nim/v0.6.1";
    };

    logosd-nim = {
      url = "github:logos-co/logosd-nim/v0.6.1";
      inputs.logos-core-nim.follows = "logos-core-nim";
    };

    logos-view-module = {
      url = "github:logos-co/logos-view-module/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    logos-view-module-runtime = {
      url = "github:logos-co/logos-view-module-runtime/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    basecamp-installer-common = {
      url = "github:logos-co/basecamp-installer-common/logos-core-nim";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-view-module.follows = "logos-view-module";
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
      url = "github:logos-co/logos-module-builder/logos-core-nim";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module-v2.follows = "logos-view-module";
      inputs.logos-view-module-runtime-v2.follows = "logos-view-module-runtime";
    };

    logos-package-manager-ui = {
      url = "github:dlipicar/logos-package-manager-ui/logos-core-nim";
      inputs.nixpkgs.follows = "nixpkgs";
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
      inputs.nixpkgs.follows = "nixpkgs";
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
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-delivery-demo = {
      url = "github:dlipicar/logos-delivery-demo/logos-core-nim";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-blockchain-ui = {
      url = "github:dlipicar/logos-blockchain-ui/logos-core-nim";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    openmetrics-ui = {
      url = "github:dlipicar/openmetrics-ui/logos-core-nim";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-nix = {
      url = "github:logos-co/logos-nix/6e0f4a7120fced10829b0b3a698ff619a11d4605";
      inputs.nixpkgs.follows = "nixpkgs";
    };

    logos-design-system = {
      url = "github:logos-co/logos-design-system/3f21d345bf717a2cd6dd8fc13b2a606e599dbb7a";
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
    , basecamp-installer-common
    , https-fetch-module
    , logos-intents-module
    , logos-module-builder
    , logos-package-manager-ui
    , logos-app-manager-ui
    , logos-storage-ui
    , logos-delivery-demo
    , logos-blockchain-ui
    , openmetrics-ui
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

      buildInfo = {
        version = if builtins.pathExists ./VERSION
          then lib.removeSuffix "\n" (builtins.readFile ./VERSION)
          else if (self ? rev) then "pre-release-${builtins.substring 0 7 self.rev}" else "";
        commits = [
          { name = "logos-basecamp"; commit = revOf self; }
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

      forAllSystems = f: lib.genAttrs systems (system:
        let
          pkgs = nixpkgs.legacyPackages.${system};
        in
        f {
          inherit system pkgs;
          logosSdkCpp = logos-sdk-cpp.packages.${system}.logos-sdk-cpp;
          logosViewModule = logos-view-module.packages.${system}.logos-view-module;
          logosViewModuleRuntime = logos-view-module-runtime.packages.${system}.logos-view-module-runtime;
          basecampInstallerCommon = basecamp-installer-common.packages.${system}.qt;
          logosdPkg = logosd-nim.packages.${system}.logosd;
          logosctlPkg = logosd-nim.packages.${system}.logosctl;
          lcnPkg = logos-core-nim.packages.${system}.lcn-pkg;
          # [G1060] Core's view-host confinement entry: Linux only (null elsewhere).
          viewHostSandbox = logos-core-nim.packages.${system}.view-host-sandbox or null;
          httpsFetchModule = https-fetch-module.packages.${system}.default;
          intentsModule = logos-intents-module.packages.${system}.default;
          appPackageManagerUi = logos-package-manager-ui.packages.${system}.default;
          appAppManagerUi = logos-app-manager-ui.packages.${system}.default;
          appStorageUi = logos-storage-ui.packages.${system}.default;
          appDeliveryDemo = logos-delivery-demo.packages.${system}.default;
          appBlockchainUi = logos-blockchain-ui.packages.${system}.default;
          appOpenmetricsUi = openmetrics-ui.packages.${system}.default;
          logosDesignSystem = logos-design-system.packages.${system}.default;
          logosQtMcp = logos-qt-mcp.packages.${system}.default;
          dirBundler = nix-bundle-dir.bundlers.${system}.qtApp;
        }
      );
    in
    {
      packages = forAllSystems (
        { pkgs
        , system
        , logosSdkCpp
        , logosViewModule
        , logosViewModuleRuntime
        , basecampInstallerCommon
        , logosdPkg
        , logosctlPkg
        , lcnPkg
        , viewHostSandbox
        , httpsFetchModule
        , intentsModule
        , appPackageManagerUi
        , appAppManagerUi
        , appStorageUi
        , appDeliveryDemo
        , appBlockchainUi
        , appOpenmetricsUi
        , logosDesignSystem
        , logosQtMcp
        , dirBundler
        }:
        let
          common = import ./nix/default.nix { inherit pkgs; };
          src = ./.;

          mainUIPlugin = import ./nix/main-ui.nix {
            inherit pkgs common src logosDesignSystem logosViewModuleRuntime;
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

          app = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem logosdPkg logosctlPkg
                    httpsFetchModule intentsModule buildInfo logosQtMcp mainUIPlugin viewHostSandbox;
            preinstalledApps = embeddedBuiltInApps;
            enableInspector = false;
            useMockBackend = false;
          };

          appInspector = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem logosdPkg logosctlPkg
                    httpsFetchModule intentsModule buildInfo logosQtMcp mainUIPlugin viewHostSandbox;
            preinstalledApps = embeddedBuiltInApps;
            enableInspector = true;
            useMockBackend = false;
          };

          appMock = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem buildInfo mainUIPlugin viewHostSandbox;
            enableInspector = false;
            useMockBackend = true;
          };

          appDistributed = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem logosdPkg logosctlPkg
                    httpsFetchModule intentsModule buildInfo mainUIPlugin viewHostSandbox;
            preinstalledApps = embeddedBuiltInApps;
            portable = true;
            enableInspector = false;
            useMockBackend = false;
          };

          appMockPortable = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem buildInfo mainUIPlugin viewHostSandbox;
            portable = true;
            enableInspector = false;
            useMockBackend = true;
          };

          withMainProgram = drv: drv.overrideAttrs (old: {
            meta = (old.meta or { }) // { mainProgram = "LogosBasecamp"; };
          });

          binBundleDir = withMainProgram (dirBundler appDistributed);
          binBundleDirMock = withMainProgram (dirBundler appMockPortable);

          symbolGate = import ./nix/symbol-gate.nix { inherit pkgs; appPkg = app; };
          symbolGateNegative = import ./nix/symbol-gate.nix {
            inherit pkgs; appPkg = app; negativeControl = true;
          };

          linkGate = import ./nix/link-gate.nix { inherit pkgs; bundlePkg = app; };
          linkGateNegative = import ./nix/link-gate.nix {
            inherit pkgs; bundlePkg = app; negativeControl = true;
          };

          unitTests = import ./nix/unit-tests.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem;
            lcnCommon = logos-sdk-common.packages.${system}.lcn-common;
          };

          qmlTests = import ./nix/qml-tests.nix {
            inherit pkgs common src logosSdkCpp logosViewModule
                    basecampInstallerCommon logosDesignSystem;
          };

          mockTests = import ./nix/mock-tests.nix { inherit pkgs src; };
          sandboxTest = import ./nix/sandbox-test.nix { inherit pkgs src logosViewModuleRuntime logosDesignSystem; };

          liveDaemonTest = import ./nix/live-daemon-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosdPkg logosctlPkg lcnPkg httpsFetchModule intentsModule
                    appOpenmetricsUi appDeliveryDemo viewHostSandbox;
            builtInApps = embeddedBuiltInApps;
          };

          phase5E2ETest = import ./nix/phase5-e2e-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosdPkg logosctlPkg lcnPkg
                    httpsFetchModule intentsModule
                    appPackageManagerUi appAppManagerUi appStorageUi
                    appDeliveryDemo appBlockchainUi appOpenmetricsUi viewHostSandbox;
          };
        in
        {
          default = app;
          app = app;
          app-inspector = appInspector;
          logos-qt-mcp = logosQtMcp;
          app-mock = appMock;
          main-ui-plugin = mainUIPlugin;
          bin-bundle-dir = binBundleDir;
          bin-bundle-dir-mock = binBundleDirMock;

          symbol-gate = symbolGate;
          symbol-gate-negative = symbolGateNegative;
          link-gate = linkGate;
          link-gate-negative = linkGateNegative;
          unit-tests = unitTests;
          qml-tests = qmlTests;
          mock-tests = mockTests;
          sandbox-test = sandboxTest;
          live-daemon-test = liveDaemonTest;
          phase5-e2e-test = phase5E2ETest;
        }
        // lib.optionalAttrs pkgs.stdenv.isLinux {
          wayland-isolation-test = import ./nix/wayland-isolation-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime logosDesignSystem
                    viewHostSandbox;
          };
          bin-appimage = nix-bundle-appimage.lib.${system}.mkAppImage {
            drv = appDistributed;
            name = "logos-basecamp";
            bundle = dirBundler appDistributed;
            desktopFile = ./assets/logos-basecamp.desktop;
            icon = ./app/icons/logos.png;
          };
        }
        // lib.optionalAttrs pkgs.stdenv.isDarwin {
          bin-macos-app = (nix-bundle-macos-app.lib.${system}.mkMacOSApp {
            drv = appDistributed;
            name = "LogosBasecamp";
            bundle = dirBundler appDistributed;
            icon = ./app/macos/logos.icns;
            infoPlist = ./app/macos/Info.plist.in;
            entitlements = ./app/macos/LogosBasecamp.entitlements;
          }).overrideAttrs (old: {
            # Newer nixpkgs splits `xmllint` into `libxml2.bin`.
            nativeBuildInputs = (old.nativeBuildInputs or [ ]) ++ [ pkgs.libxml2.bin ];
            # Keep `Frameworks/logos-core` Mach-O companion dylibs out of Resources/qt/qml
            # (so `Contents/lib/logos-core` stays directly reachable for `LcnCoreRuntime`),
            # and guard `grep '@loader_path'` against `set -o pipefail` when a dylib has
            # no `@loader_path` dependencies.
            buildPhase = builtins.replaceStrings
              [
                "case \"$qmldirname\" in *.framework) continue;; esac"
                "otool -L \"$dylib\" 2>/dev/null | grep '@loader_path' | awk '{print $1}'"
              ]
              [
                "case \"$qmldirname\" in *.framework|logos-core) continue;; esac"
                "(otool -L \"$dylib\" 2>/dev/null | grep '@loader_path' || true) | awk '{print $1}'"
              ]
              old.buildPhase;
            installPhase = ''
              appDir="$out/LogosBasecamp.app/Contents"
              # Packaging conformance audit ([R2], strict Logos Basecamp naming):
              test -f "$appDir/Info.plist"
              grep -q "<string>Logos Basecamp</string>" "$appDir/Info.plist"
              grep -q "<string>co.logos.LogosBasecamp</string>" "$appDir/Info.plist"
              grep -q "<string>LogosBasecamp</string>" "$appDir/Info.plist"
              ! grep -q "com.apple.security.app-sandbox" ${./app/macos/LogosBasecamp.entitlements}
              test -x "$appDir/MacOS/LogosBasecamp"
              test -x "$appDir/MacOS/logosd"
              test -x "$appDir/MacOS/logosctl"
              test -x "$appDir/libexec/logos-core/logos-module-host"
              test -x "$appDir/libexec/logos-core/logos_keyholder"
              test -x "$appDir/libexec/logos-core/logos_remote"
              test -f "$appDir/lib/logos-core/libbasecamp_view.dylib"
              ! test -e "$appDir/lib/logos-core/libbasecamp_bridge.dylib"
              test -f "$appDir/plugins/main_ui/main_ui.dylib"
            '';
          });
        }
      );

      apps = forAllSystems ({ system, ... }: {
        default = {
          type = "app";
          program = "${self.packages.${system}.app}/bin/LogosBasecamp";
        };
        app-mock = {
          type = "app";
          program = "${self.packages.${system}.app-mock}/bin/LogosBasecamp";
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
        link-gate = self.packages.${system}.link-gate;
        link-gate-negative = self.packages.${system}.link-gate-negative;
        unit-tests = self.packages.${system}.unit-tests;
        qml-tests = self.packages.${system}.qml-tests;
        mock-tests = self.packages.${system}.mock-tests;
        sandbox-test = self.packages.${system}.sandbox-test;
        live-daemon-test = self.packages.${system}.live-daemon-test;
        phase5-e2e-test = self.packages.${system}.phase5-e2e-test;
      } // lib.optionalAttrs pkgs.stdenv.isLinux {
        wayland-isolation-test = self.packages.${system}.wayland-isolation-test;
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
        , viewHostSandbox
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
            ] ++ pkgs.lib.optional (viewHostSandbox != null) viewHostSandbox;
          };
        }
      );
    };
}

{
  description = "Logos Basecamp — Qt6 desktop host shell on logos-core-nim";

  inputs = {
    logos-sdk-common.url = "github:logos-co/logos-sdk-common/e701e580de3b497ed4d1d22a11bc7292c000124c";
    nixpkgs.follows = "logos-sdk-common/nixpkgs";

    logos-sdk-cpp = {
      url = "github:logos-co/logos-sdk-cpp/25e33c3eb0cb4cb97b3d798373dee7a791fa68ff";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
    };

    logos-core-nim = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/logos-core-nim?rev=d8f754ccd553f42e6cd0d87668da932daf3e7cbb";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
    };

    logosd-nim = {
      url = "git+file:///Volumes/lcn-apfs/bc-p0-daemon?rev=9382d47bfbc96a2022e2cd668ba66a8cbc8230fc";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-core-nim.follows = "logos-core-nim";
    };

    logos-view-module = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-view-module?rev=662de0df5c6371290cfde4a24784bcf00921c7ce";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    logos-view-module-runtime = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-view-module-runtime?rev=e6fcfcfa38274916ff177db86df2d9cf567c83d1";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    basecamp-installer-common = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/basecamp-installer-common?rev=c94603eb051c66ecff1020d46549476542e26c26";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-view-module.follows = "logos-view-module";
    };

    https-fetch-module = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/https-fetch-module?rev=9b6bc7e17b5736b0c49c8f22199096a23c3f6bf4";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    logos-intents-module = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-intents-module?rev=52a28ba847537e90221652f90d2f76064866cac4";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
    };

    logos-module-builder = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-module-builder?rev=b42fe9d108cf544c76c217860628946ba704103a";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module-v2.follows = "logos-view-module";
      inputs.logos-view-module-runtime-v2.follows = "logos-view-module-runtime";
    };

    logos-package-manager-ui = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-package-manager-ui?rev=b2a95fd2bd18fb828ff55b36ab3bd9da33bf6cf2";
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
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-app-manager-ui?rev=1f080b304f7c16df4b696a6d34cc89325b88e65e";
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
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-storage-ui?rev=e7058c31994704c18cf5fbaf71995855b94d0250";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-delivery-demo = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-delivery-demo?rev=bac775709544a09e345d69eebf43cb2f6259ff0a";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    logos-blockchain-ui = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/logos-blockchain-ui?rev=243d641c5e3e3000e75543f8e018c94592bbbfc0";
      inputs.nixpkgs.follows = "nixpkgs";
      inputs.logos-sdk-common.follows = "logos-sdk-common";
      inputs.logos-sdk-cpp.follows = "logos-sdk-cpp";
      inputs.logos-core-nim.follows = "logos-core-nim";
      inputs.logos-view-module.follows = "logos-view-module";
      inputs.logos-view-module-runtime.follows = "logos-view-module-runtime";
      inputs.logos-module-builder.follows = "logos-module-builder";
    };

    openmetrics-ui = {
      url = "git+file:///Users/dlipicar/repos/logos-new-workspace/basecamp-migration/openmetrics-ui?rev=e9619b6ed874846ef8cccd38bda7439b7855f13d";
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
            inherit pkgs common src logosDesignSystem;
          };

          # Stages an LGX v1 built-in UI app (resources + ui/basecamp-app.cbor +
          # ui/<backend>.lcnbd + verified BLAKE3-256 artifacts.cbor) into plugins/<appId>/
          # so Basecamp's BuiltInApps anti-hijack check loads it directly from the app bundle.
          mkEmbeddedUiApp = appId: backendName: uiPkg:
            pkgs.runCommand "embedded-ui-${appId}" { nativeBuildInputs = [ pkgs.python3 ]; } ''
              python3 - "${uiPkg}" "${appId}" "${backendName}" "$out/plugins/${appId}" <<'PY'
import os, shutil, sys
drv, app_id, backend, dst = sys.argv[1:5]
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
for art in v0["artifacts"]:
    kind = art["kind"]
    rel = art["path"]
    src_f = os.path.join(vdir, rel)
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
                    httpsFetchModule intentsModule buildInfo logosQtMcp mainUIPlugin;
            preinstalledApps = embeddedBuiltInApps;
            enableInspector = false;
            useMockBackend = false;
          };

          appInspector = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem logosdPkg logosctlPkg
                    httpsFetchModule intentsModule buildInfo logosQtMcp mainUIPlugin;
            preinstalledApps = embeddedBuiltInApps;
            enableInspector = true;
            useMockBackend = false;
          };

          appMock = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem buildInfo mainUIPlugin;
            enableInspector = false;
            useMockBackend = true;
          };

          appDistributed = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem logosdPkg logosctlPkg
                    httpsFetchModule intentsModule buildInfo mainUIPlugin;
            preinstalledApps = embeddedBuiltInApps;
            portable = true;
            enableInspector = false;
            useMockBackend = false;
          };

          appMockPortable = import ./nix/app.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosDesignSystem buildInfo mainUIPlugin;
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
          };

          qmlTests = import ./nix/qml-tests.nix {
            inherit pkgs common src logosSdkCpp logosViewModule
                    basecampInstallerCommon logosDesignSystem;
          };

          mockTests = import ./nix/mock-tests.nix { inherit pkgs src; };
          sandboxTest = import ./nix/sandbox-test.nix { inherit pkgs src; };

          liveDaemonTest = import ./nix/live-daemon-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosdPkg logosctlPkg httpsFetchModule intentsModule;
          };

          phase5E2ETest = import ./nix/phase5-e2e-test.nix {
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime
                    basecampInstallerCommon logosdPkg logosctlPkg lcnPkg
                    httpsFetchModule intentsModule
                    appPackageManagerUi appAppManagerUi appStorageUi
                    appDeliveryDemo appBlockchainUi appOpenmetricsUi;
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
            inherit pkgs common src logosSdkCpp logosViewModule logosViewModuleRuntime;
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
              test -f "$appDir/lib/logos-core/libbasecamp_bridge.dylib"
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

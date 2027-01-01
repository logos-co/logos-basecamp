# Phase 6 WS6-4: Windows UCRT (x86_64-w64-mingw32 / Qt 6.12.1) Form B `"ui"` group build,
# portable dereferenced bundle, PE / UCRT / single-image / symbol gates, and NSIS installer
# [G1315-G1319, P6-C2, P6-C3, P6-C6, P6-C7, P6-C8, O11].
#
# Built on x86_64-linux using `logos-qt-host.lib.hostPkgsWindowsFor "x86_64-linux"`
# (crossOverlays pattern — NEVER `.extend` on `pkgsCross`!).
{ hostPkgs
, hostPkgsWin
, src   # the tests'
, sources
, buildInfo
, logos-sdk-common
, logos-sdk-cpp
, logos-view-module
, logos-view-module-runtime
, basecamp-installer-common-qt
, installerClientHeaders
, logos-design-system
, logos-qt-host
, logos-core-nim
, logosd-nim
  # The two modules and the two managers for Windows, from repositories of their own, built with `hostPkgsWin`.
, httpsFetchModule
, intentsModule
, appPackageManagerUiQ5
, appAppManagerUiQ5
  # The `.lgx` files that the package brings along. A list of its own, not Linux's: an app comes in once its modules exist here.
, preinstalledQ5Apps ? [ ]
}:

let
  inherit (hostPkgs) lib;
  qt6Win = hostPkgsWin.qt6;
  qtCrossFlags = hostPkgsWin.logosQtCrossCmakeFlags or [ ];
  common = import ./default.nix { pkgs = hostPkgsWin; };
  buildInfoHeader = import ./build-info.nix { pkgs = hostPkgs; inherit buildInfo; };

  # The name and the icon of Basecamp's own programs, as Windows shows them [G1483].
  programRc = hostPkgs.runCommand "basecamp-program-rc" { nativeBuildInputs = [ hostPkgs.imagemagick ]; } ''
    mkdir "$out"
    magick ${../app/icons/logos.png} -define icon:auto-resize=256,128,64,48,32,16 "$out/basecamp.ico"
    # Windows takes four numbers, and the version can be 0.0.0-dev.
    numbers=$(printf '%s' "${common.version}" | sed 's/[^0-9.].*$//' | awk -F. '{printf "%d,%d,%d,%d", $1+0, $2+0, $3+0, $4+0}')
    substitute ${../launcher/BasecampProgram.rc.in} "$out/BasecampProgram.rc" \
      --subst-var-by icon "$out/basecamp.ico" --subst-var-by numbers "$numbers" --subst-var-by version "${common.version}"
  '';

  # Native Linux host tools needed during cross-build (code generators, config-decl emitter).
  lcnViewKitHost = logos-qt-host.packages.x86_64-linux.lcn-view-kit;
  # Header-only C++20 packages (pure headers + CMake INTERFACE targets).
  logosSdkCpp = logos-sdk-cpp.packages.x86_64-linux.logos-sdk-cpp;
  logosViewModule = logos-view-module.packages.x86_64-linux.logos-view-module;

  # Prebuilt Windows UCRT targets exported directly by `logos-qt-host` [WS6-3].
  guardWin = logos-qt-host.packages.x86_64-linux.lcn-qt-guard-windows;
  routeKeeper = logos-qt-host.packages.x86_64-linux.lcn-route-keeper;  # a header
  qtEmbedWin = logos-qt-host.packages.x86_64-linux.lcn-qt-embed-windows;
  viewKitQmlWin = logos-qt-host.packages.x86_64-linux.lcn-view-kit-qml-windows;
  # Export `Logos::DesignSystem` (`ThemeStore`/`ThemeManager`) alongside `lcn_form_b_host_v1` and
  # `lcn_trusted_qt_host_v1` in `lcn-qt-host.exe`'s PE export table + install `liblcn-qt-host.dll.a`
  # so `main_ui.dll` (`BASECAMP_LINK_DESIGN_SYSTEM=OFF`) resolves the single in-process `ThemeStore`
  # directly from `lcn-qt-host.exe` on Windows PE (matching Linux/macOS `ENABLE_EXPORTS ON`) [B2-C2].
  # And its code page is UTF-8, as the launcher's [G1464], and it has Basecamp's name and icon.
  qtHostWin = logos-qt-host.packages.x86_64-linux.qt-host-windows.overrideAttrs (old: {
    postPatch = (old.postPatch or "") + ''
      cp ${../launcher/Utf8Program.rc} Utf8Program.rc
      substituteInPlace CMakeLists.txt \
        --replace-fail \
          'install(TARGETS lcn-qt-host RUNTIME DESTINATION ''${CMAKE_INSTALL_BINDIR})' \
          'target_link_options(lcn-qt-host PRIVATE -Wl,--export-all-symbols)
    enable_language(RC)
    target_sources(lcn-qt-host PRIVATE Utf8Program.rc ${programRc}/BasecampProgram.rc)
    install(TARGETS lcn-qt-host RUNTIME DESTINATION ''${CMAKE_INSTALL_BINDIR} ARCHIVE DESTINATION ''${CMAKE_INSTALL_LIBDIR})'
    '';
  });

  # Windows UCRT `liblcn_member.dll` + `logosd.exe`/`logosctl.exe`/`logos-module-host.exe` + companions.
  lcnMemberWin = logos-core-nim.lib.mkLcnMember {
    pkgs = hostPkgsWin;
    buildPkgs = hostPkgs;
  };
  daemonWin = logosd-nim.lib.mkDaemonWindows {
    pkgs = hostPkgsWin;
    buildPkgs = hostPkgs;
  };

  blake3Dir = "${logos-sdk-common}/logos_sdk_common/crypto/blake3";
  typesDir = "${logos-sdk-common}/logos_sdk_common/testing/generated";

  # 1. Windows UCRT `liblcn_stubcheck.a`, `liblcn_viewstub.a`, `liblcn_blake3.a`.
  stubcheckWin = hostPkgsWin.stdenv.mkDerivation {
    pname = "lcn-qt-host-stubcheck-windows";
    version = common.version;
    src = logos-qt-host;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja ];
    cmakeFlags = [
      "-DBLAKE3_DIR=${blake3Dir}"
      "-DLCN_TYPES_DIR=${typesDir}"
      "-DLCN_BUILD_TESTS=OFF"
    ];
    doCheck = false;
  };

  # 2. Windows UCRT `liblcn_view_kit_core.a` (Qt-free QML checker & view.cbor library).
  #    Compiles the portable runtime verifier sources (`ViewResources`, `CborMin`, `ViewFiles`,
  #    `CborWriter`, portable `QmlChecker` scanner + `_WIN32` `checkPaths`); omits POSIX-only `ViewPackager.cpp`.
  viewKitWin = hostPkgsWin.stdenv.mkDerivation {
    pname = "lcn-view-kit-windows";
    version = common.version;
    src = logos-qt-host;
    nativeBuildInputs = [ hostPkgs.python3 ];
    dontConfigure = true;
    buildPhase = ''
      runHook preBuild
      CXX="${hostPkgsWin.stdenv.cc.targetPrefix}g++"
      AR="${hostPkgsWin.stdenv.cc.bintools.targetPrefix}ar"
      CXXFLAGS="-std=c++17 -O2 -Iview-kit/include -Iinclude -Iguard/include -Ihost/src -I${stubcheckWin}/include"
      mkdir -p build
      # Strip the POSIX-only `ScopedFd`/`walkTreeNoFollow`/`checkPaths` blocks from QmlChecker.cpp
      # and compile the Win32 `checkPaths` implementation in `view-kit-win32-checkpaths.cpp` instead.
      python3 - view-kit/src/QmlChecker.cpp build/QmlChecker_portable.cpp <<'PY'
import sys
src_path, dst_path = sys.argv[1], sys.argv[2]
text = open(src_path, encoding="utf-8").read()
for hdr in ("#include <dirent.h>\n", "#include <fcntl.h>\n", "#include <sys/stat.h>\n", "#include <unistd.h>\n"):
    text = text.replace(hdr, "")
s1 = text.index("class ScopedFd {")
e1 = text.index("}  // namespace\n", s1)
text = text[:s1] + text[e1:]
s2 = text.index("QmlCheckReport checkPaths(")
e2 = text.index("void printImportList(", s2)
text = text[:s2] + text[e2:]
open(dst_path, "w", encoding="utf-8").write(text)
PY
      for f in guard/src/ViewResources.cpp host/src/CborMin.cpp host/src/ViewFiles.cpp \
               view-kit/src/CborWriter.cpp build/QmlChecker_portable.cpp; do
        obj="build/$(basename "$f" .cpp).o"
        $CXX $CXXFLAGS -c "$f" -o "$obj"
      done
      $CXX $CXXFLAGS -c ${./view-kit-win32-checkpaths.cpp} -o build/view-kit-win32-checkpaths.o
      $AR rcs build/liblcn_view_kit_core.a build/*.o
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      mkdir -p "$out/lib" "$out/include/lcn/qt" "$out/include/logos/qt/view" "$out/share/lcn-view-kit"
      cp build/liblcn_view_kit_core.a "$out/lib/"
      cp -r view-kit/include/lcn "$out/include/"
      cp include/lcn/qt/qml_imports.hpp "$out/include/lcn/qt/"
      cp include/logos/qt/view/qml_imports.hpp "$out/include/logos/qt/view/"
      cp schema/qt_view_config.cddl "$out/share/lcn-view-kit/"
      runHook postInstall
    '';
    doCheck = false;
  };

  # 3. Windows UCRT `Logos::DesignSystem` (for `main_ui` include dirs; NOT linked into `main_ui`!).
  designSystemWin = hostPkgsWin.stdenv.mkDerivation {
    pname = "logos-design-system-windows";
    version = "1.0.0";
    src = logos-design-system;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja ];
    buildInputs = [ qt6Win.qtbase qt6Win.qtdeclarative ];
    dontWrapQtApps = true;
    cmakeFlags = qtCrossFlags ++ [ "-DCMAKE_BUILD_TYPE=Release" ];
    doCheck = false;
  };

  # 4. Windows UCRT `LogosViewModuleRuntime::runtime` + `LogosSdkQt::qt`.
  logosViewModuleRuntimeWin = hostPkgsWin.stdenv.mkDerivation {
    pname = "logos-view-module-runtime-windows";
    version = "2.0.0";
    src = logos-view-module-runtime;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja hostPkgs.pkg-config ];
    buildInputs = [ qt6Win.qtbase qt6Win.qtdeclarative logosSdkCpp ];
    dontWrapQtApps = true;
    # MinGW `<windef.h>` defines `#define pascal __stdcall`, colliding with local `pascal` identifiers.
    postPatch = ''
      for f in qt-sdk/include/logos/qt/contract_desc.hpp tools/logos-qt-gen/main.cpp; do
        if [ -f "$f" ]; then
          sed -i 's/\bpascal\b/pascalName/g' "$f"
        fi
      done
    '';
    cmakeFlags = qtCrossFlags ++ [
      "-DCMAKE_BUILD_TYPE=Release"
      "-DCMAKE_PREFIX_PATH=${logosSdkCpp}"
      "-DLOGOS_VIEW_RUNTIME_BUILD_TESTS=OFF"
    ];
    doCheck = false;
  };

  # 5. Windows UCRT `BasecampInstaller::core` + `BasecampInstaller::qt`.
  basecampInstallerCommonWin = hostPkgsWin.stdenv.mkDerivation {
    pname = "basecamp-installer-qt-windows";
    version = "2.0.0";
    src = basecamp-installer-common-qt;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja hostPkgs.pkg-config ];
    buildInputs = [ hostPkgsWin.icu qt6Win.qtbase qt6Win.qtdeclarative logosSdkCpp logosViewModule ];
    dontWrapQtApps = true;
    cmakeFlags = qtCrossFlags ++ [
      "-DCMAKE_BUILD_TYPE=Release"
      "-DCMAKE_PREFIX_PATH=${logosSdkCpp};${logosViewModule}"
      "-DBASECAMP_INSTALLER_BUILD_QT=ON"
      "-DBASECAMP_INSTALLER_BUILD_TESTS=OFF"
      "-DBASECAMP_INSTALLER_CLIENTS_DIR=${installerClientHeaders}"
    ];
    doCheck = false;
  };

  # The core's C file for Windows, which launcher and setup program ask who may change a folder [G1480]. Of the revision that
  # `logosd` is built from: its core follows this one in `flake.nix`.
  coreIoDir = "${logos-core-nim}/src/logos_core/transport/io";

  # 6. Windows UCRT zero-Qt `LogosBasecamp.exe` GUI launcher (PE subsystem `00000002`).
  launcherWin = hostPkgsWin.stdenv.mkDerivation {
    pname = "logos-basecamp-launcher-windows";
    version = common.version;
    src = sources.launcher;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja ];
    buildInputs = [ logosSdkCpp stubcheckWin ];
    dontStrip = true;
    dontWrapQtApps = true;
    configurePhase = ''
      runHook preConfigure
      cmake -S launcher -B build \
        $cmakeFlags \
        -GNinja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="${logosSdkCpp}" \
        -DBASECAMP_VERSION="${buildInfo.version}" \
        -DBASECAMP_PROGRAM_RC="${programRc}/BasecampProgram.rc" \
        -DLCN_CORE_IO_DIR="${coreIoDir}" \
        -DLCN_BLAKE3_DIR="${stubcheckWin}"
      runHook postConfigure
    '';
    buildPhase = ''
      runHook preBuild
      cmake --build build
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      cmake --install build --prefix "$out"
      runHook postInstall
    '';
  };

  # 7. Windows UCRT `libbasecamp_shell.dll` (links `LcnQt::guard_headers` ONLY, ZERO `Logos::DesignSystem`).
  mkShellModuleWin = { portable }: hostPkgsWin.stdenv.mkDerivation {
    pname = "logos-basecamp-shell-module-windows${lib.optionalString portable "-portable"}";
    version = common.version;
    src = sources.shell;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja hostPkgs.pkg-config lcnViewKitHost ];
    buildInputs = [
      qt6Win.qtbase
      qt6Win.qtdeclarative
      hostPkgsWin.icu
      logosSdkCpp
      logosViewModule
      logosViewModuleRuntimeWin
      basecampInstallerCommonWin
      guardWin
      stubcheckWin
      viewKitWin
      qtEmbedWin
      qtHostWin
    ];
    dontStrip = true;
    dontWrapQtApps = true;
    preConfigure = ''
      mkdir -p ./app/generated
      cp ${buildInfoHeader} ./app/generated/logos_build_info.h
      chmod +w ./app/generated/logos_build_info.h
    '';
    configurePhase = ''
      runHook preConfigure
      cmake -S shell -B build \
        $cmakeFlags \
        ${lib.escapeShellArgs qtCrossFlags} \
        -GNinja \
        -DCMAKE_BUILD_TYPE=Release \
        -DQT_QML_NO_QML_PREVIEW=ON \
        -DLOGOS_PORTABLE_BUILD=${if portable then "ON" else "OFF"} \
        -DBASECAMP_SHELL_BUILD_STATIC=OFF \
        -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntimeWin};${basecampInstallerCommonWin};${guardWin};${routeKeeper};${qtHostWin};${qtEmbedWin}" \
        -DLCN_STUBCHECK_DIR="${stubcheckWin}" \
        -DLCN_VIEW_KIT_DIR="${viewKitWin}"
      runHook postConfigure
    '';
    buildPhase = ''
      runHook preBuild
      cmake --build build
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      cmake --install build --prefix "$out"
      lcn-view-kit config-decl \
        --schema "${lcnViewKitHost}/share/lcn-view-kit/qt_view_config.cddl" \
        --out "$out/share/logos-basecamp/contracts/qt_view_config.configuration-declaration.cbor"
      runHook postInstall
    '';
  };

  shellModuleWin = mkShellModuleWin { portable = true; };

  # 8. Windows UCRT privilege-free `plugins/main_ui/main_ui.dll` (`BASECAMP_LINK_DESIGN_SYSTEM=OFF`).
  mainUIPluginShellWin = hostPkgsWin.stdenv.mkDerivation {
    pname = "logos-basecamp-main-ui-plugin-windows";
    version = common.version;
    src = sources.mainUI;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja hostPkgs.pkg-config ];
    buildInputs = [ qt6Win.qtbase qt6Win.qtdeclarative designSystemWin guardWin ];
    dontStrip = true;
    dontWrapQtApps = true;
    configurePhase = ''
      runHook preConfigure
      cmake -S src -B build \
        $cmakeFlags \
        ${lib.escapeShellArgs qtCrossFlags} \
        -GNinja \
        -DCMAKE_BUILD_TYPE=Release \
        -DQT_QML_NO_QML_PREVIEW=ON \
        -DLOGOS_DISTRIBUTED_BUILD=ON \
        -DLOGOS_PORTABLE_BUILD=ON \
        -DBASECAMP_LINK_DESIGN_SYSTEM=OFF \
        -DBASECAMP_QT_HOST_IMPORT_LIB=${qtHostWin}/lib/liblcn-qt-host.dll.a \
        -DLogosDesignSystem_DIR=${designSystemWin}/lib/cmake/LogosDesignSystem \
        -DLcnQtGuard_DIR=${guardWin}/lib/cmake/LcnQtGuard \
        -DLOGOS_VIEW_SDK_INCLUDE=${logosViewModuleRuntimeWin}/include
      runHook postConfigure
    '';
    buildPhase = ''
      runHook preBuild
      cmake --build build
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      mkdir -p "$out/plugins/main_ui"
      cp build/main_ui.dll "$out/plugins/main_ui/main_ui.dll"
      runHook postInstall
    '';
  };

  # 9. Cross-compiled Windows B1 unit tests (`tst_link_activation.exe`, `tst_session_renewal.exe`, `tst_own_rules.exe`,
  #    `tst_own_rules_reader.exe`, `tst_known_apps.exe`, `tst_late_logosd.exe`, `tst_launcher_parts.exe`, `tst_still_starting.exe`, `tst_trusted_dialogs.exe`, `tst_form_b_trusted_dialog.exe`,
  #    `tst_late_stop.exe`, `tst_runtime_lane.exe`, `tst_store_order.exe`, `tst_view_verifier.exe`, `tst_consent_prompt.exe`, `tst_sheet_gate.exe`, `tst_workspace_area.exe`, `tst_window_parts.exe`, `tst_plan_guards.exe`) for native execution on Windows 11,
  #    and `tst_thread_end.exe`. tests/windows/run-basecamp-win-units.ps1 runs them all.
  viewPackage = import ./view-package-fixture.nix {
    pkgs = hostPkgs;
    lcnViewKit = lcnViewKitHost;
    lcnPkg = logos-core-nim.packages.x86_64-linux.lcn-pkg;
    platform = "windows-x86_64";
  };
  winTests = hostPkgsWin.stdenv.mkDerivation {
    pname = "logos-basecamp-b1-tests-windows";
    version = common.version;
    inherit src;
    nativeBuildInputs = [ hostPkgs.cmake hostPkgs.ninja hostPkgs.pkg-config ];
    buildInputs = [
      qt6Win.qtbase
      qt6Win.qtdeclarative
      hostPkgsWin.icu
      logosSdkCpp
      logosViewModule
      logosViewModuleRuntimeWin
      basecampInstallerCommonWin
      guardWin
      stubcheckWin
      viewKitWin
      qtEmbedWin
      qtHostWin
      designSystemWin
    ];
    dontStrip = true;
    dontWrapQtApps = true;
    configurePhase = ''
      runHook preConfigure
      cmake -S tests/b1 -B build \
        $cmakeFlags \
        ${lib.escapeShellArgs qtCrossFlags} \
        -GNinja \
        -DCMAKE_BUILD_TYPE=Release \
        -DCMAKE_PREFIX_PATH="${logosSdkCpp};${logosViewModule};${logosViewModuleRuntimeWin};${basecampInstallerCommonWin};${guardWin};${routeKeeper};${qtEmbedWin};${qtHostWin}" \
        -DLCN_STUBCHECK_DIR="${stubcheckWin}" \
        -DLCN_VIEW_KIT_DIR="${viewKitWin}" \
        -DLCN_CORE_IO_DIR="${coreIoDir}" \
        -DLCN_QT_HOST_INCLUDE_DIR="${qtHostWin}/include" \
        -DLogosDesignSystem_DIR=${designSystemWin}/lib/cmake/LogosDesignSystem
      runHook postConfigure
    '';
    buildPhase = ''
      runHook preBuild
      cmake --build build --target tst_link_activation tst_session_renewal tst_own_rules tst_own_rules_reader tst_known_apps tst_late_logosd tst_launcher_parts tst_still_starting tst_trusted_dialogs tst_form_b_trusted_dialog tst_late_stop tst_runtime_lane tst_store_order tst_view_verifier tst_consent_prompt tst_sheet_gate tst_workspace_area tst_window_parts tst_plan_guards
      # With the compiler and the thread runtime of this package.
      $CC -O2 -c ${logos-sdk-common}/logos_sdk_common/base/thread_exit.c -o build/thread_exit.o
      $CXX -std=c++20 -O2 -Wall -Wextra -Werror tests/windows/tst_thread_end.cpp build/thread_exit.o -o build/tst_thread_end.exe
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      mkdir -p "$out/bin"
      cp build/tst_link_activation.exe \
         build/tst_session_renewal.exe \
         build/tst_own_rules.exe \
         build/tst_own_rules_reader.exe \
         build/tst_known_apps.exe \
         build/tst_late_logosd.exe \
         build/tst_launcher_parts.exe \
         build/tst_still_starting.exe \
         build/tst_trusted_dialogs.exe \
         build/tst_form_b_trusted_dialog.exe \
         build/tst_late_stop.exe \
         build/tst_runtime_lane.exe \
         build/tst_store_order.exe \
         build/tst_view_verifier.exe \
         build/tst_consent_prompt.exe \
         build/tst_sheet_gate.exe \
         build/tst_workspace_area.exe \
         build/tst_window_parts.exe \
         build/tst_plan_guards.exe \
         build/tst_thread_end.exe \
         "$out/bin/"
      cp -rL ${viewPackage} "$out/bin/view-package"   # for tst_view_verifier
      runHook postInstall
    '';
  };

  # Search roots for closed-set transitive PE runtime DLL collection.
  dllSearchClosure = hostPkgs.closureInfo {
    rootPaths = [
      qt6Win.qtbase
      qt6Win.qtdeclarative
      qt6Win.qtsvg
      hostPkgsWin.icu
      (lib.getDev hostPkgsWin.icu)
      (lib.getLib hostPkgsWin.icu)
      (lib.getBin hostPkgsWin.libjpeg)
      hostPkgsWin.stdenv.cc.cc.lib
      hostPkgsWin.windows.mcfgthreads
      lcnMemberWin
      daemonWin
    ];
  };

  mkQ5BuiltInApp = import ./built-in-q5-app.nix {
    pkgs = hostPkgs;
    lcnQtHost = logos-qt-host.packages.x86_64-linux.default;
    lcnViewKit = lcnViewKitHost;
    variant = "windows-x86_64";
    stubPlatform = "windows-x86_64";
  };

  # 10. Dereferenced portable Windows Form B bundle (`packages.x86_64-windows.bin-bundle-dir`).
  binBundleDir = hostPkgs.runCommand "logos-basecamp-windows-bundle-${common.version}"
    {
      nativeBuildInputs = [
        hostPkgs.b3sum
        hostPkgs.python3
        hostPkgs.llvm
      ];
      meta.description = "Portable Windows x86_64 UCRT Form B bundle for Logos Basecamp ${common.version}";
    }
    ''
      set -euo pipefail
      mkdir -p \
        "$out/bin" \
        "$out/libexec/lcn-qt-host" \
        "$out/libexec/logos-core" \
        "$out/lib/logos-core" \
        "$out/lib/qt-6/plugins" \
        "$out/lib/qt-6/qml" \
        "$out/plugins/main_ui" \
        "$out/share/logos-basecamp/contracts" \
        "$out/share/logos-core"

      # 1. Zero-Qt GUI launcher (`LogosBasecamp.exe`), Qt Form B host (`lcn-qt-host.exe`),
      #    `lcn_member.dll`, and private zero-Qt `lcn_qml_adapter.dll` (STRICTLY in libexec/lcn-qt-host/).
      cp -L "${launcherWin}/bin/LogosBasecamp.exe" "$out/bin/LogosBasecamp.exe"
      cp -L "${qtHostWin}/bin/lcn-qt-host.exe" "$out/bin/lcn-qt-host.exe"
      cp -L "${lcnMemberWin}/bin/lcn_member.dll" "$out/bin/lcn_member.dll"
      cp -L "${qtHostWin}/libexec/lcn-qt-host/lcn_qml_adapter.dll" "$out/libexec/lcn-qt-host/lcn_qml_adapter.dll"

      # 2. `logosd.exe`, `logosctl.exe`, `own-rules-reader.exe` (reads the person's `own-changes` for the launcher), `libexec/logos-core/*`, `lib/logos-core/*`, `share/logos-core/*`.
      cp -L "${daemonWin}/bin/logosd.exe" "$out/bin/logosd.exe"
      cp -L "${daemonWin}/bin/logosctl.exe" "$out/bin/logosctl.exe"
      cp -L "${daemonWin}/bin/own-rules-reader.exe" "$out/bin/own-rules-reader.exe"
      cp -rL "${daemonWin}/libexec/logos-core/." "$out/libexec/logos-core/"
      cp -rL "${daemonWin}/lib/logos-core/." "$out/lib/logos-core/"
      if [ -d "${daemonWin}/share/logos-core" ]; then
        cp -rL "${daemonWin}/share/logos-core/." "$out/share/logos-core/"
      fi

      # 3. `libbasecamp_shell.dll`, contracts, and privilege-free `plugins/main_ui/main_ui.dll`.
      cp -L "${shellModuleWin}/lib/logos-core/libbasecamp_shell.dll" "$out/lib/logos-core/libbasecamp_shell.dll"
      cp -L "${shellModuleWin}/share/logos-basecamp/contracts/"* "$out/share/logos-basecamp/contracts/"
      cp -L "${installerClientHeaders}/logos_package_manager.lcnbd" "$out/share/logos-basecamp/contracts/"
      cp -L "${installerClientHeaders}/lcn_NS_storage_fetch.lcnbd" "$out/share/logos-basecamp/contracts/"
      cp -L "${mainUIPluginShellWin}/plugins/main_ui/main_ui.dll" "$out/plugins/main_ui/main_ui.dll"

      # `https_fetch_module`, `intents_module`, both managers built in, and their `.lgx` files, as on the other systems.
      ${import ./stage-modules.nix {
        inherit lib httpsFetchModule intentsModule;
        ext = "dll";
        builtInQ5Apps = [
          (mkQ5BuiltInApp "package_manager_ui" "logos-package-manager-ui" "package_manager_ui_backend" "package_manager_ui_view" appPackageManagerUiQ5)
          (mkQ5BuiltInApp "app_manager_ui" "logos-app-manager-ui" "app_manager_ui_backend" "app_manager_ui_view" appAppManagerUiQ5)
        ];
        inherit preinstalledQ5Apps;
      }}

      # 4. Qt 6.12.1 UCRT plugins, QML modules, and `bin/qt.conf`.
      for pdir in "${qt6Win.qtbase}/lib/qt-6/plugins" "${qt6Win.qtdeclarative}/lib/qt-6/plugins" "${qt6Win.qtsvg}/lib/qt-6/plugins"; do
        if [ -d "$pdir" ]; then
          for sub in platforms styles imageformats iconengines tls networkinformation; do
            if [ -d "$pdir/$sub" ]; then
              mkdir -p "$out/lib/qt-6/plugins/$sub"
              cp -rL "$pdir/$sub/." "$out/lib/qt-6/plugins/$sub/"
            fi
          done
        fi
      done
      if [ -d "${qt6Win.qtdeclarative}/lib/qt-6/qml" ]; then
        cp -rL "${qt6Win.qtdeclarative}/lib/qt-6/qml/." "$out/lib/qt-6/qml/"
      fi
      chmod -R u+w "$out"

      cat > "$out/bin/qt.conf" <<'EOF'
      [Paths]
      Prefix = ..
      Plugins = lib/qt-6/plugins
      QmlImports = lib/qt-6/qml
      EOF

      # 5. Closed-set transitive PE runtime DLL collector (`P6-C3`):
      #    - `bin/` gets all non-OS DLLs required by `bin/*.exe`, `lib/logos-core/libbasecamp_shell.dll`,
      #      `plugins/main_ui/main_ui.dll`, and `lib/qt-6/{plugins,qml}/**/*.dll` (NEVER `lcn_qml_adapter.dll`!).
      #    - `libexec/logos-core/` gets ONLY the minimal non-Qt runtime DLLs needed by
      #      `libexec/logos-core/*.exe` and backend DLLs in `lib/logos-core/` (ZERO Qt6 / adapter / guard DLLs!).
      python3 - "${dllSearchClosure}/store-paths" "$out" <<'PY'
      import os, shutil, subprocess, sys
      from pathlib import Path

      store_paths_file, out_dir = Path(sys.argv[1]), Path(sys.argv[2])
      bin_dir = out_dir / "bin"
      core_dir = out_dir / "libexec/logos-core"

      dll_index = {}
      for line in store_paths_file.read_text().splitlines():
          p = Path(line.strip())
          if not p.is_dir():
              continue
          for sub in ("bin", "lib"):
              d = p / sub
              if not d.is_dir():
                  continue
              for entry in d.iterdir():
                  if entry.is_file() and entry.name.lower().endswith(".dll"):
                      key = entry.name.lower()
                      if key not in dll_index:
                          dll_index[key] = entry

      def pe_imports(pe_path: Path):
          out = subprocess.check_output(["llvm-readobj", "--coff-imports", str(pe_path)], text=True)
          return [ln.strip()[6:].strip() for ln in out.splitlines() if ln.strip().startswith("Name: ")]

      def collect_into(target_dir: Path, seeds, forbid_qt=False):
          visited = set()
          queue = list(seeds)
          copied = []
          while queue:
              cur = queue.pop(0)
              if cur in visited or not cur.is_file():
                  continue
              visited.add(cur)
              for dll in pe_imports(cur):
                  low = dll.lower()
                  if low == "lcn_qml_adapter.dll":
                      continue
                  if forbid_qt and (low.startswith("qt6") or low in ("lcn_qt_guard.dll", "lcn_qml_adapter.dll")):
                      raise SystemExit(f"FATAL: {cur} in core closure imports forbidden Qt/adapter DLL {dll}")
                  if any(p.name.lower() == low for p in target_dir.glob("*.dll")):
                      continue
                  if low in dll_index:
                      src_dll = dll_index[low]
                      dst = target_dir / src_dll.name
                      shutil.copy2(src_dll, dst)
                      os.chmod(dst, 0o644)
                      copied.append(src_dll.name)
                      queue.append(dst)
          return copied

      # 5a. GUI / Qt host process closure -> `bin/`
      bin_seeds = [
          p for p in out_dir.rglob("*")
          if p.is_file() and p.suffix.lower() in (".exe", ".dll")
          and not str(p.relative_to(out_dir)).startswith("libexec/logos-core/")
      ]
      bin_copied = collect_into(bin_dir, bin_seeds, forbid_qt=False)

      # 5b. Plain backend host process closure -> `libexec/logos-core/` (ZERO Qt/adapter DLLs!)
      core_seeds = [
          p for p in core_dir.glob("*") if p.is_file() and p.suffix.lower() in (".exe", ".dll")
      ] + [
          p for p in (out_dir / "lib/logos-core").glob("*.dll")
          if p.is_file() and p.name.lower() != "libbasecamp_shell.dll"
      ]
      core_copied = collect_into(core_dir, core_seeds, forbid_qt=True)

      print(f"bin-bundle-dir(win): bin/ +{len(bin_copied)} DLL(s); libexec/logos-core/ +{len(core_copied)} DLL(s): {sorted(core_copied)}")
      PY

      # 6. [P6-C2, G1270] Single-source BLAKE3-256 shell digest written POST-staging beside `bin/lcn-qt-host.exe`!
      printf 'Logos Basecamp\n' > "$out/bin/embedder-name.txt"
      python3 ${../scripts/write-shell-digest.py} \
        --shell-lib "$out/lib/logos-core/libbasecamp_shell.dll" \
        --trusted-native-out "$out/bin/trusted-native.list" \
        --embedder-module-out "$out/bin/embedder-module" \
        --digest-json-out "$out/share/logos-basecamp/shell-digest.json" \
        --link-root "$out/share/logos-basecamp/contracts/basecamp_shell_link.root" \
        --consent-root "$out/share/logos-basecamp/contracts/consent_prompt.root" \
        --shell-root "$out/share/logos-basecamp/contracts/basecamp_shell.root"

      chmod -R u+w "$out"
    '';

  # 11. Build-time UCRT, closed-set PE import, `libexec/logos-core/` Qt-free isolation, GUI
  #     subsystem, PE export table, and `bin/trusted-native.list` digest gate [P6-C2, P6-C3, NC-WS64-1, NC-WS64-2].
  # `withoutUtf8`: the programs that have no manifest of the UTF-8 code page yet [G1464].
  mkUcrtGate = { bundle, label ? "", withoutUtf8 ? [ ] }:
    hostPkgs.runCommand "logos-basecamp-windows-ucrt-gate${label}"
      {
        nativeBuildInputs = [
          hostPkgs.b3sum
          hostPkgs.python3
          hostPkgs.llvm
          logos-qt-host.packages.x86_64-linux.default   # lcn-viewstub
        ];
      }
      ''
        set -euo pipefail
        python3 - "${bundle}" <<'PY'
        import json, re, subprocess, sys
        from pathlib import Path

        bundle = Path(sys.argv[1])
        bin_dir = bundle / "bin"
        core_dir = bundle / "libexec/logos-core"
        adapter = bundle / "libexec/lcn-qt-host/lcn_qml_adapter.dll"
        shell_dll = bundle / "lib/logos-core/libbasecamp_shell.dll"

        errors = []
        def fail(msg):
            errors.append(msg)

        # 1. Zero symlinks in portable bundle.
        for p in bundle.rglob("*"):
            if p.is_symlink():
                fail(f"symlink found in portable bundle: {p.relative_to(bundle)}")

        # 2. Adapter isolation (`STUB-FORMAT.md` §1): MUST live in libexec/lcn-qt-host/,
        #    MUST NOT exist in bin/ or libexec/logos-core/.
        if not adapter.is_file():
            fail("missing libexec/lcn-qt-host/lcn_qml_adapter.dll")
        if (bin_dir / "lcn_qml_adapter.dll").exists():
            fail("lcn_qml_adapter.dll MUST NOT be placed in bin/")
        if (core_dir / "lcn_qml_adapter.dll").exists():
            fail("lcn_qml_adapter.dll MUST NOT be placed in libexec/logos-core/ (P6-C3)")

        # 3. [P6-C3, NC-WS64-2] `libexec/logos-core/` MUST contain ZERO Qt6 / adapter / guard DLLs!
        for p in core_dir.iterdir():
            low = p.name.lower()
            if low.startswith("qt6") or low in ("lcn_qml_adapter.dll", "lcn_qt_guard.dll"):
                fail(f"forbidden Qt/adapter/guard DLL in libexec/logos-core/: {p.name} (P6-C3)")

        win_sys_dlls = {
            "advapi32.dll", "authz.dll", "bcrypt.dll", "bcryptprimitives.dll",
            "cfgmgr32.dll", "combase.dll", "comctl32.dll", "comdlg32.dll",
            "crypt32.dll", "d2d1.dll", "d3d11.dll", "d3d12.dll", "d3d9.dll",
            "dcomp.dll", "dnsapi.dll", "dwmapi.dll", "dwrite.dll", "dxgi.dll",
            "gdi32.dll", "imm32.dll", "iphlpapi.dll", "kernel32.dll", "mpr.dll",
            "mscms.dll", "ncrypt.dll", "netapi32.dll", "normaliz.dll", "ntdll.dll",
            "ole32.dll", "oleaut32.dll", "opengl32.dll", "powrprof.dll", "propsys.dll",
            "psapi.dll", "rpcrt4.dll", "runtimeobject.dll", "secur32.dll",
            "setupapi.dll", "shcore.dll", "shell32.dll", "shlwapi.dll",
            "synchronization.dll", "ucrtbase.dll", "uiautomationcore.dll",
            "user32.dll", "userenv.dll", "uxtheme.dll", "version.dll",
            "winhttp.dll", "winmm.dll", "winspool.drv", "wldap32.dll",
            "ws2_32.dll", "wtsapi32.dll",
        }
        bin_dlls = {p.name.lower() for p in bin_dir.glob("*.dll")}
        bin_dlls.add("lcn-qt-host.exe")  # [B2-C2] main_ui.dll imports single-image Logos::DesignSystem from host exe
        core_dlls = {p.name.lower() for p in core_dir.glob("*.dll")}

        def read_imports(pe: Path):
            out = subprocess.check_output(["llvm-readobj", "--coff-imports", str(pe)], text=True)
            return [ln.strip()[6:].strip() for ln in out.splitlines() if ln.strip().startswith("Name: ")]

        def read_exports(pe: Path):
            out = subprocess.check_output(["llvm-readobj", "--coff-exports", str(pe)], text=True)
            return set(re.findall(r"^\s*Name:\s*(\S+)\s*$", out, re.MULTILINE))

        def read_subsystem(pe: Path):
            out = subprocess.check_output(["llvm-readobj", "--file-headers", str(pe)], text=True)
            m = re.search(r"Subsystem:\s*([A-Z0-9_]+)\s*\((0x[0-9a-fA-F]+)\)", out)
            return (m.group(1), m.group(2)) if m else ("UNKNOWN", "0x0")

        pe_files = sorted(
            p for p in bundle.rglob("*")
            if p.is_file() and p.suffix.lower() in (".exe", ".dll")
        )
        if not pe_files:
            fail("no PE files found in bundle")

        # 4. Single-CRT UCRT check (ZERO msvcrt.dll!) + per-host-directory closed-set PE import check!
        for pe in pe_files:
            rel = pe.relative_to(bundle).as_posix()
            imps = read_imports(pe)
            low_imps = [d.lower() for d in imps]
            if "msvcrt.dll" in low_imps:
                fail(f"{rel} imports forbidden msvcrt.dll (must be UCRT-only)")
            # Determine which executable directory resolves this PE's imports at runtime:
            is_core_host_pe = (
                rel.startswith("libexec/logos-core/")
                or (rel.startswith("lib/logos-core/") and pe.name.lower() != "libbasecamp_shell.dll")
            )
            allowed_local = core_dlls if is_core_host_pe else bin_dlls
            # A built-in app's view stub imports the adapter alone, which the host has loaded before (`STUB-FORMAT.md` §1).
            if rel.startswith("share/logos-basecamp/builtins/"):
                if low_imps != ["lcn_qml_adapter.dll"]:
                    fail(f"{rel} is a view stub and imports {low_imps}, not lcn_qml_adapter.dll alone")
                continue
            for d in low_imps:
                if d.startswith("api-ms-win-") or d.startswith("ext-ms-win-"):
                    continue
                if d in win_sys_dlls or d in allowed_local:
                    continue
                where = "libexec/logos-core/" if is_core_host_pe else "bin/"
                fail(f"{rel} imports unresolved non-OS DLL '{d}' missing from {where} (P6-C3)")

        # 5. Required primary executables must import UCRT (`api-ms-win-crt-*`) and use GUI subsystem `0x2`.
        for gui_name in ("LogosBasecamp.exe", "lcn-qt-host.exe"):
            exe = bin_dir / gui_name
            if not exe.is_file():
                fail(f"missing bin/{gui_name}")
                continue
            imps = [d.lower() for d in read_imports(exe)]
            if not any(d.startswith("api-ms-win-crt-") for d in imps):
                fail(f"bin/{gui_name} does not import UCRT (api-ms-win-crt-*.dll)")
            sub_name, sub_hex = read_subsystem(exe)
            if sub_hex.lower() != "0x2":
                fail(f"bin/{gui_name} subsystem is {sub_name} ({sub_hex}), expected 0x2 (GUI)")

        # 5a. [G1464] The code page of every program is UTF-8: without that, a person whose folder has an accent or
        #     another script cannot start Basecamp.
        def utf8_program(pe: Path):
            kinds = subprocess.check_output(["llvm-readobj", "--coff-resources", str(pe)], text=True)
            return "MANIFEST (ID 24)" in kinds and re.search(
                rb"<activeCodePage[^>]*>UTF-8</activeCodePage>", pe.read_bytes()) is not None

        without = set(json.loads("""${builtins.toJSON withoutUtf8}"""))
        for name in sorted(without - {p.relative_to(bundle).as_posix() for p in pe_files}):
            fail(f"{name} is listed as a program without a UTF-8 manifest, and is not in the package")
        for pe in (p for p in pe_files if p.suffix.lower() == ".exe"):
            rel = pe.relative_to(bundle).as_posix()
            if utf8_program(pe) == (rel in without):
                fail(f"{rel} has a UTF-8 manifest now: take it off the list here" if rel in without
                     else f"{rel} has no manifest that makes its code page UTF-8 (launcher/Utf8Program.rc)")
        other = Path("another-code-page.exe")   # the same program, asking for another one
        other.write_bytes((bin_dir / "LogosBasecamp.exe").read_bytes().replace(b">UTF-8<", b">UTF-7<"))
        if utf8_program(other):
            fail("the check of the code page takes a program that asks for another one")

        # 5b. [G1483] Windows names a program to a person by its description, and by its file without one. The programs of the core
        #     and of logosd have none: they have no window, but the firewall's question can be about one of them.
        def utf16(text: str):
            return text.encode("utf-16-le") + b"\0\0"

        def has_the_name(pe: Path):
            kinds = subprocess.check_output(["llvm-readobj", "--coff-resources", str(pe)], text=True)
            return "GROUP_ICON (ID 14)" in kinds and re.search(
                re.escape(utf16("FileDescription")) + rb"(\0\0)?" + re.escape(utf16("Logos Basecamp")), pe.read_bytes()) is not None

        theirs = {f"bin/{n}.exe" for n in ("logosd", "logosctl", "own-rules-reader")} | {
            f"libexec/logos-core/{n}.exe" for n in ("logos_keyholder", "logos-module-host", "logos_remote")}
        for pe in (p for p in pe_files if p.suffix.lower() == ".exe"):
            rel = pe.relative_to(bundle).as_posix()
            if has_the_name(pe) == (rel in theirs):
                fail(f"{rel} has Basecamp's name now: take it off the list here" if rel in theirs
                     else f"{rel} has not the description \"Logos Basecamp\" and an icon (launcher/BasecampProgram.rc.in)")
        other = Path("another-name.exe")   # the same program with another description
        other.write_bytes((bin_dir / "lcn-qt-host.exe").read_bytes().replace(utf16("Logos Basecamp"), utf16("Logos Basecamq")))
        if has_the_name(other):
            fail("the check of the name takes a program with another one")

        # 6. `lcn-qt-host.exe` PE Export Table retention (`P6-C3`).
        qt_host_exps = read_exports(bin_dir / "lcn-qt-host.exe")
        for sym in ("lcn_form_b_host_v1", "lcn_trusted_qt_host_v1"):
            if sym not in qt_host_exps:
                fail(f"bin/lcn-qt-host.exe missing PE export '{sym}' (P6-C3)")

        # 7. `lcn_qml_adapter.dll` is Qt-free and exports its 4 C symbols.
        adapter_imps = [d.lower() for d in read_imports(adapter)]
        for d in adapter_imps:
            if d.startswith("qt6"):
                fail(f"lcn_qml_adapter.dll imports Qt DLL '{d}'")
        adapter_exps = read_exports(adapter)
        for sym in ("lcn_qml_adapter_bind_host", "lcn_qml_adapter_unbind_host",
                    "lcn_qml_adapter_init", "lcn_qml_adapter_destroy"):
            if sym not in adapter_exps:
                fail(f"lcn_qml_adapter.dll missing PE export '{sym}'")

        # 8. `libbasecamp_shell.dll` exports every symbol of the generated export list, from which its `.def` is made.
        shell_exps = read_exports(shell_dll)
        shell_map = Path("${../contracts/generated/basecamp_shell.map}").read_text()
        shell_syms = [ln.strip()[:-1] for ln in shell_map.splitlines() if ln.strip().startswith("logos_basecamp_shell_")]
        if len(shell_syms) < 8:
            fail(f"basecamp_shell.map names {len(shell_syms)} symbols")
        for sym in shell_syms:
            if sym not in shell_exps:
                fail(f"libbasecamp_shell.dll missing PE export '{sym}'")

        # 9. [P6-C2, NC-WS64-1] `bin/trusted-native.list`, `bin/embedder-module`, and
        #    `share/logos-basecamp/shell-digest.json` match the exact live `b3sum` of `libbasecamp_shell.dll`.
        actual_b3 = subprocess.check_output(["b3sum", "--no-names", str(shell_dll)], text=True).strip().lower()
        tn_file = bin_dir / "trusted-native.list"
        em_file = bin_dir / "embedder-module"
        dj_file = bundle / "share/logos-basecamp/shell-digest.json"
        if not tn_file.is_file():
            fail("missing bin/trusted-native.list (P6-C2)")
        else:
            tn_lines = [ln.strip() for ln in tn_file.read_text().splitlines() if ln.strip() and not ln.strip().startswith("#")]
            if f"basecamp_shell {actual_b3}" not in tn_lines:
                fail(f"bin/trusted-native.list does not match live b3sum basecamp_shell {actual_b3} (P6-C2)")
        if not em_file.is_file() or em_file.read_text().strip() != "basecamp_shell":
            fail("bin/embedder-module missing or != basecamp_shell (P6-C2)")
        if not dj_file.is_file():
            fail("missing share/logos-basecamp/shell-digest.json")
        else:
            doc = json.loads(dj_file.read_text())
            if doc.get("digest") != actual_b3:
                fail(f"share/logos-basecamp/shell-digest.json digest {doc.get('digest')} != {actual_b3}")

        # 10. What installing and managing apps takes. The launcher leaves out what is not there, without a word. Without the
        #     reader the person's own rules on apps would not hold.
        if not (bin_dir / "own-rules-reader.exe").is_file():
            fail("missing bin/own-rules-reader.exe: the rules of own-changes would not hold")
        lib_core = bundle / "lib/logos-core"
        for name in ("liblogos_https_fetch_module.dll", "logos_https_fetch_module.configuration-declaration.cbor",
                     "logos_https_fetch_module.lcnbd",
                     "liblogos_intents_module.dll",
                     "logos_intents_module.configuration-declaration.cbor", "logos_intents_module.lcnbd", "logos_intents_module.root"):
            if not (lib_core / name).is_file():
                fail(f"missing lib/logos-core/{name}: no app can be installed or opened")
        for app in ("package_manager_ui", "app_manager_ui"):
            place = bundle / "share/logos-basecamp/builtins" / app
            if not (place / "builtin.json").is_file():
                fail(f"missing share/logos-basecamp/builtins/{app}/builtin.json")
                continue
            doc = json.loads((place / "builtin.json").read_text())
            stub = place / doc["stub"]
            got = subprocess.check_output(["b3sum", "--no-names", str(stub)], text=True).strip() if stub.is_file() else "no file"
            want = subprocess.check_output(["lcn-viewstub", "digest", "--format", "1", "--platform", "windows-x86_64", doc["view"]], text=True).strip()
            if got != want or doc["stub_digest"] != want:
                fail(f"{app}: the view stub {doc['stub']} is {got}, builtin.json says {doc['stub_digest']}, lcn-viewstub {want}")
            for name in (f"lib{doc['backend']}.dll", f"{doc['backend']}.configuration-declaration.cbor"):
                if not (lib_core / name).is_file():
                    fail(f"missing lib/logos-core/{name}")
            if not (place / doc["view"] / "Main.qml").is_file():
                fail(f"missing share/logos-basecamp/builtins/{app}/{doc['view']}/Main.qml")
        archives = sorted(p.name for p in (bundle / "share/logos-basecamp/preinstalled").glob("*.lgx"))
        if len(archives) != ${toString (builtins.length preinstalledQ5Apps)}:
            fail(f"${toString (builtins.length preinstalledQ5Apps)} .lgx files belong in preinstalled, found {archives}")

        if errors:
            for e in errors:
                print(f"FAIL: {e}", file=sys.stderr)
            if any("no manifest that makes its code page UTF-8" in e for e in errors):
                print("Without that manifest Basecamp does not come up for a person whose folder has an accent or "
                      "letters of another script [G1464, docs/decisions.md].", file=sys.stderr)
            sys.exit(1)

        summary = (
            f"windows-ucrt-gate: PASS ({len(pe_files)} PE binaries, zero msvcrt.dll, "
            f"bin/ + libexec/logos-core/ closed-set imports OK, zero Qt in libexec/logos-core/, "
            f"GUI 0x2 on LogosBasecamp.exe & lcn-qt-host.exe, trusted-native.list == {actual_b3[:12]}...)"
        )
        print(summary)
        Path("${builtins.placeholder "out"}").write_text(summary + "\n")
        PY
      '';

  ucrtGate = mkUcrtGate {
    bundle = binBundleDir;
  };

  # For a release: no program may lack the manifest. The installer of a release version is not built without it [G1464].
  ucrtGateRelease = mkUcrtGate { bundle = binBundleDir; label = "-release"; };

  # 12. Windows PE symbol & single-image gate (`symbol-gate` + `symbol-gate-negative`).
  mkWinSymbolGate = { negativeControl ? false }:
    let
      tp = hostPkgsWin.stdenv.cc.bintools.targetPrefix;
    in
    hostPkgs.runCommand "logos-basecamp-windows-symbol-gate${lib.optionalString negativeControl "-negative"}"
      {
        nativeBuildInputs = [
          hostPkgs.coreutils
          hostPkgs.findutils
          hostPkgs.gnugrep
          hostPkgs.gnused
          hostPkgsWin.stdenv.cc.bintools.bintools
        ];
      }
      ''
        set -uo pipefail
        export LC_ALL=C

        LEGACY_RE='^(TokenManager|StoreRegistry|LogosAPI|LogosAPIClient|ViewModuleHost)::|logos_core_|QRemoteObject'
        LOGOS_HOST_RE='logos::(lcn|sdk|qt)::|LogosQmlBridge::|logos_runtime_|logos_route_|basecamp_bridge_|basecamp_view_|lcn::qt::'
        GUARD_HEADERS_RE='lcn::qt::sandbox::(detail::)?(RefusedModulesInterceptor|RefusedModulesHolder|refuseHandingModules|RefusedQtModule|refusedQtModules|refusedQtModuleAt|kRefusedQtModules|kAllowedQtModules|kViewImportableQtModules)([^A-Za-z0-9_]|$)'
        DUP_GUARD_DS_RE='lcn::qt::(trustDialog|installWindowGuard|installSandbox|setEmbedderNames|refuseDrops)|qml_register_types_Logos_'

        FAIL=0
        note() { printf '  %-56s %s\n' "$1" "$2"; }
        bad()  { FAIL=1; printf '  %-56s %s\n' "$1" "$2"; }

        all_defined() { ${tp}nm --defined-only "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null | sed -E 's/^[0-9a-fA-F]+ [A-Za-z] //'; }
        all_syms() { ${tp}nm "$1" 2>/dev/null | ${tp}c++filt 2>/dev/null | sed -E 's/^[[:space:]0-9a-fA-F]*[A-Za-z][[:space:]]+_?//'; }
        valid() {
          local t; t=$(${tp}nm "$1" 2>/dev/null | wc -l | tr -d ' ')
          [ "''${t:-0}" -gt 0 ] || { bad "$(basename "$1")" "ERROR: ${tp}nm read 0 symbols — vacuous"; return 1; }
        }

        ROOT="$TMPDIR/bundle"
        mkdir -p "$ROOT"
        cp -rL "${binBundleDir}/." "$ROOT/"
        chmod -R u+w "$ROOT"

        LAUNCHER_BIN="$ROOT/bin/LogosBasecamp.exe"
        QT_HOST_BIN="$ROOT/bin/lcn-qt-host.exe"
        SHELL_MOD="$ROOT/lib/logos-core/libbasecamp_shell.dll"

        ${lib.optionalString negativeControl ''
          mkdir -p "$ROOT/plugins/negative_control"
          cp "$SHELL_MOD" "$ROOT/plugins/negative_control/main_ui.dll"
          echo "NEGATIVE CONTROL: planted libbasecamp_shell.dll into plugins/negative_control/main_ui.dll; gate MUST reject."
        ''}

        SHELL_PLUGINS=()
        while IFS= read -r p; do [ -n "$p" ] && SHELL_PLUGINS+=("$p"); done < <(
          find "$ROOT/plugins" -type f -name 'main_ui.dll' | sort)
        [ "''${#SHELL_PLUGINS[@]}" -gt 0 ] || { echo "FATAL: no main_ui.dll found"; exit 1; }

        echo "== Anchor check (non-vacuous PE symbols) =="
        valid "$SHELL_MOD"
        lcn_n=$(all_defined "$SHELL_MOD" | grep -Ec 'logos::lcn::' || true)
        if [ "$lcn_n" -gt 0 ]; then note "libbasecamp_shell.dll logos::lcn::" "$lcn_n  OK"
        else bad "libbasecamp_shell.dll logos::lcn::" "0  EXPECTED > 0"; fi

        valid "$QT_HOST_BIN"
        qt_n=$(all_defined "$QT_HOST_BIN" | grep -Ec 'lcn::qt::(sandbox::)?(configure|installViewLog|trustDialog|refuseViewFolders)' || true)
        if [ "$qt_n" -gt 0 ]; then note "lcn-qt-host.exe lcn::qt:: (guard)" "$qt_n  OK"
        else bad "lcn-qt-host.exe lcn::qt:: (guard)" "0  EXPECTED > 0"; fi

        echo "== Check 1: ZERO legacy symbols in any PE image =="
        for img in "$LAUNCHER_BIN" "$QT_HOST_BIN" "$SHELL_MOD" "''${SHELL_PLUGINS[@]}"; do
          valid "$img" || continue
          n=$(all_defined "$img" | grep -Ec "$LEGACY_RE" || true)
          if [ "$n" -eq 0 ]; then note "$(basename "$img") legacy" "0  OK"
          else bad "$(basename "$img") legacy" "$n  LEGACY SYMBOL LEAK"; fi
        done

        echo "== Check 2: ZERO Logos runtime/SDK/guard/DesignSystem symbols in main_ui.dll =="
        for img in "''${SHELL_PLUGINS[@]}"; do
          valid "$img" || continue
          n=$(all_syms "$img" | sed -E "s/$GUARD_HEADERS_RE/\3/g" | grep -Ec "$LOGOS_HOST_RE" || true)
          ds=$(all_defined "$img" | grep -Ec 'qml_register_types_Logos_' || true)
          if [ "$n" -eq 0 ] && [ "$ds" -eq 0 ]; then note "''${img#$ROOT/} logos+ds-free" "0  OK"
          else bad "''${img#$ROOT/} logos+ds-free" "logos=$n ds=$ds LEAK"; fi
        done

        echo "== Check 3: ZERO second copy of LcnQt::guard / Logos::DesignSystem in libbasecamp_shell.dll =="
        dup=$(all_defined "$SHELL_MOD" | grep -Ec "$DUP_GUARD_DS_RE" || true)
        if [ "$dup" -eq 0 ]; then note "libbasecamp_shell.dll single-image" "0  OK"
        else bad "libbasecamp_shell.dll single-image" "$dup  DUPLICATE GUARD/DS"; fi

        ${if negativeControl then ''
          if [ "$FAIL" -ne 0 ]; then
            echo "WINDOWS NEGATIVE CONTROL: PASS — rejected forbidden symbols in main_ui.dll."
            mkdir -p "$out"; echo ok > "$out/result"; exit 0
          else
            echo "WINDOWS NEGATIVE CONTROL: FAIL — accepted forbidden symbols!"
            exit 1
          fi
        '' else ''
          if [ "$FAIL" -eq 0 ]; then
            echo "WINDOWS SYMBOL GATE: PASS"; mkdir -p "$out"; echo ok > "$out/result"; exit 0
          else
            echo "WINDOWS SYMBOL GATE: FAIL"; exit 1
          fi
        ''}
      '';

  symbolGate = mkWinSymbolGate { negativeControl = false; };
  symbolGateNegative = mkWinSymbolGate { negativeControl = true; };

  # 13. Windows NSIS installer (`packages.x86_64-windows.bin-installer`).
  mkInstaller = more: import ./windows-installer.nix ({
    pkgs = hostPkgs;
    bundle = binBundleDir;
    version = common.version;
    gate = lib.optional common.isRelease ucrtGateRelease;
    icon = ../app/icons/logos.png;
    folderHelper = "${launcherWin}/setup/install-folder.exe";
  } // more);
  binInstaller = mkInstaller { };
  # The same under a name of its own, for tests/windows/run-setup-win.ps1: a Basecamp that is installed on the computer has another
  # folder, other shortcuts and another entry in the list of programs. Never released.
  testInstaller = mkInstaller { name = "Logos Basecamp Setup Test"; };
in
{
  app = binBundleDir;
  bin-bundle-dir = binBundleDir;
  ucrt-gate = ucrtGate;
  ucrt-gate-release = ucrtGateRelease;
  symbol-gate = symbolGate;
  symbol-gate-negative = symbolGateNegative;
  bin-installer = binInstaller;
  test-installer = testInstaller;
  win-tests = winTests;
  inherit
    stubcheckWin
    viewKitWin
    launcherWin
    shellModuleWin
    mainUIPluginShellWin
    daemonWin
    lcnMemberWin
    ;
}

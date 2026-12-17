# [G1060, G1064; q1 item 5 plan §3, §9.7] Core's view-host confinement entry, built here with hostPkgs'
# compiler, so nothing from another nixpkgs goes into Basecamp's Qt process (G1124). Core's four files
# are read from the pinned `logos-core-nim` input, never copied, so a core change reaches the port; the
# recipe is core's (nix/core.nix l.141-189 at v0.6.1): the static archive, its one public header
# (include/lcn/view_host_sandbox.h) and a pkg-config file. Linux only (null elsewhere). `link` is core's
# link check (l.193-218): the header's version, the probe, and a refusal without an app root;
# wayland-isolation-test proves the confinement itself. When `logos-core-nim` is bumped, compare this
# recipe with core's at the new tag: a change of its flags or a fifth file does not reach it by itself.
{ pkgs, logosCoreNim }:
let
  inherit (pkgs) lib;
  hostDir = "${logosCoreNim}/src/logos_core/host";
  version = "core-${logosCoreNim.shortRev or "dirty"}";
  archive = pkgs.stdenv.mkDerivation {
    pname = "lcn-view-host-sandbox";
    inherit version;
    dontUnpack = true;
    buildPhase = ''
      runHook preBuild
      for f in view_host_sandbox.c view_host_sandbox.h sandbox_linux.c sandbox_linux.h; do
        cp ${hostDir}/$f .
      done
      $CC -O2 -fPIC -Wall -c view_host_sandbox.c -o view_host_sandbox.o
      $CC -O2 -fPIC -Wall -c sandbox_linux.c -o sandbox_linux.o
      $AR rcs liblcn_view_host_sandbox.a view_host_sandbox.o sandbox_linux.o
      runHook postBuild
    '';
    installPhase = ''
      runHook preInstall
      install -Dm644 liblcn_view_host_sandbox.a $out/lib/liblcn_view_host_sandbox.a
      install -Dm644 view_host_sandbox.h $out/include/lcn/view_host_sandbox.h
      mkdir -p $out/lib/pkgconfig
      cat > $out/lib/pkgconfig/lcn-view-host-sandbox.pc <<PC
    prefix=$out
    libdir=\''${prefix}/lib
    includedir=\''${prefix}/include

    Name: lcn-view-host-sandbox
    Description: Logos Core's view-host confinement entry (DECISIONS G1060-G1069), built by Basecamp
    Version: ${version}
    Libs: -L\''${libdir} -llcn_view_host_sandbox
    Cflags: -I\''${includedir}
    PC
      sed -i 's/^ *//' $out/lib/pkgconfig/lcn-view-host-sandbox.pc
      runHook postInstall
    '';
    meta.platforms = lib.platforms.linux;
  };
  link =
    pkgs.runCommandCC "view-host-sandbox-link"
      {
        nativeBuildInputs = [ pkgs.pkg-config ];
        buildInputs = [ archive ];
      }
      ''
        cat > link.cpp <<'CPP'
        #include <lcn/view_host_sandbox.h>
        #include <cstdio>
        #include <cstring>
        int main() {
          static_assert(LCN_VIEW_HOST_SANDBOX_VERSION == 1, "the header's version");
          lcn_view_host_cfg_t cfg;
          std::memset(&cfg, 0, sizeof cfg);
          char err[256];
          int p = lcn_view_host_probe();
          int r = lcn_view_host_confine(&cfg, err, sizeof err);
          std::printf("probe=%d confine=%d err=%s\n", p, r, err);
          return (p >= 0 && r == -1 && std::strstr(err, "no app root")) ? 0 : 1;
        }
      CPP
        $CXX -Wall -o link link.cpp $(pkg-config --cflags --libs lcn-view-host-sandbox)
        ./link
        touch $out
      '';
in
if pkgs.stdenv.isLinux then { inherit archive link; } else null

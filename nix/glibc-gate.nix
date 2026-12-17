# [G1202] The glibc gate (nix/glibc-gate.sh) with Ubuntu 26.04's numbers, and its negative controls.
#
# The numbers are those the floor's own libraries define: libc6 2.43-2ubuntu2, libstdc++6 and libgcc-s1
# 16-20260322-1ubuntu1, as released. The updated libc (2.43-2ubuntu2.8) defines the same, so they hold for
# "Ubuntu 26.04" with or without its updates. x86-64 was measured in a clean 26.04 and on a 26.04.1 host;
# aarch64 from the arm64 packages themselves.
#
#   import ./glibc-gate.nix { inherit pkgs; bundle = …; }               the gate over one bundle
#   import ./glibc-gate.nix { inherit pkgs; controls = [ … ]; }         each control must fail, for its reason
#
# A control is { name; dir; expect; markers ? <the floor's> }. `expect` lists the findings as
# "<version> <file name>" ("- <file name>" for version needs objdump does not show), and the control passes
# only if the gate prints exactly those.
{ pkgs, bundle ? null, controls ? null }:
let
  inherit (pkgs) lib;
  floor = {
    x86_64 = {
      FLOOR_GLIBC = "2.43";
      FLOOR_GLIBCXX = "3.4.35";
      FLOOR_CXXABI = "1.3.17";
      FLOOR_GCC = "14.0.0";
      FLOOR_ABI = "GLIBC_ABI_DT_RELR GLIBC_ABI_DT_X86_64_PLT GLIBC_ABI_GNU2_TLS";
    };
    aarch64 = {
      FLOOR_GLIBC = "2.43";
      FLOOR_GLIBCXX = "3.4.35";
      FLOOR_CXXABI = "1.3.17";
      FLOOR_GCC = "16.0";
      FLOOR_ABI = "GLIBC_ABI_DT_RELR";
    };
  }.${pkgs.stdenv.hostPlatform.parsed.cpu.name};
  tools = { nativeBuildInputs = [ pkgs.binutils ]; };

  gate = pkgs.runCommand "logos-basecamp-glibc-gate" (tools // floor) ''
    bash ${./glibc-gate.sh} ${bundle} | tee report
    cp report $out
  '';

  control = c: ''
    name=${lib.escapeShellArg c.name}
    echo "== control $name: ${c.dir}"
    set +e
    FLOOR_ABI=${lib.escapeShellArg (c.markers or floor.FLOOR_ABI)} bash ${./glibc-gate.sh} ${c.dir} > report 2>&1
    rc=$?
    set -e
    cat report
    [ "$rc" = 1 ] || { echo "control $name: the gate exited $rc, not 1"; exit 1; }
    got=$(awk '/^  / { n = split($NF, p, "/"); print $1 " " p[n] }' report | sort)
    want=$(printf '%s\n' ${lib.escapeShellArgs c.expect} | sort)
    if [ "$got" != "$want" ]; then
      printf 'control %s: the gate reported\n%s\nnot\n%s\n' "$name" "$got" "$want"
      exit 1
    fi
    echo "control $name: refused, for the expected reason" | tee -a $out
  '';

  negative = pkgs.runCommand "logos-basecamp-glibc-gate-negative" (tools // floor) ''
    set -euo pipefail
    : > $out
    ${lib.concatMapStrings control controls}
  '';
in
if controls == null then gate else negative

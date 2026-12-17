# [G1202] host-sonames-gate: the libraries the Linux bundle takes from the host, held to nix/host-libraries.txt
# both ways (nix/host-sonames.sh). With `controls`, each control runs the same script over its own folder and
# list, must be refused, and must print exactly its findings, as "<kind> <name>" pairs.
{ pkgs, bundle ? null, controls ? null }:
let
  inherit (pkgs) lib;
  arch = pkgs.stdenv.hostPlatform.parsed.cpu.name;
  list = ./host-libraries.txt;
  tools = [ pkgs.binutils-unwrapped pkgs.gawk pkgs.coreutils pkgs.findutils pkgs.gnused ];
in
if controls == null then
  pkgs.runCommand "${bundle.name}-host-sonames-gate" { nativeBuildInputs = tools; } ''
    HOST_LIBS=${list} HOST_ARCH=${arch} bash ${./host-sonames.sh} ${bundle} | tee report
    cp report $out
  ''
else
  pkgs.runCommand "host-sonames-gate-negative" { nativeBuildInputs = tools; } (''
    : > $out
  '' + lib.concatMapStrings (c: ''
    name=${lib.escapeShellArg c.name}
    rc=0
    HOST_LIBS=${c.list} HOST_ARCH=${arch} bash ${./host-sonames.sh} ${c.dir} > report || rc=$?
    cat report
    if [ "$rc" != 1 ]; then printf 'control %s: exit %s, not refused\n' "$name" "$rc"; exit 1; fi
    awk '/^  / {print $1, $2}' report | sort > got
    printf '%s\n' ${lib.escapeShellArgs c.expect} | sort > want
    if ! cmp -s got want; then
      printf 'control %s: refused, but not for the expected reason\n' "$name"
      diff want got || true
      exit 1
    fi
    printf 'control %s: refused, for the expected reason\n' "$name" | tee -a $out
  '') controls)

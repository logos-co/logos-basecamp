# [G1202] The Linux floor, Ubuntu 26.04 (glibc 2.43). The bundle with one version record changed in each file
# that asks libm for cosh and sinh at GLIBC_2.44, the only version 26.11's glibc has and 26.04's lacks
# (nix/glibc-repoint.py). `dirBundler` (flake.nix) puts every Linux bundle through this: bin-bundle-dir, the
# mock bundle and the AppImage.
#
# It stays a runCommand: a normal derivation's fixup phase would strip the files and shrink their rpaths.
#
# It fails:
#   - on any file the script refuses;
#   - unless the files changed are exactly `expect`, by name, each once. A nixpkgs update that puts a third
#     file on GLIBC_2.44, or takes one off, is seen here;
#   - unless hostPkgs' own libm defines cosh and sinh at the older version that the changed files then ask
#     for. Ubuntu 26.04's libm has both at that version only.
{ pkgs
, bundle
, expect ? [ "libQt6Qml.so.6.12.1" "libsqlite3.so.3.54.1" ]
}:
let
  inherit (pkgs) lib;
  older = {
    x86_64 = "GLIBC_2.2.5";
    aarch64 = "GLIBC_2.17";
  }.${pkgs.stdenv.hostPlatform.parsed.cpu.name};
  libm = "${lib.getLib pkgs.glibc}/lib/libm.so.6";
  want = lib.concatStringsSep " " (lib.sort lib.lessThan expect);
in
pkgs.runCommand "${bundle.name}-glibc-repointed" {
  nativeBuildInputs = [ pkgs.python3 pkgs.binutils ];
  passthru.unrepointed = bundle;
} ''
  set -euo pipefail
  for fn in cosh sinh; do
    objdump -T ${libm} | awk -v fn=$fn -v v=${older} '
      $NF == fn && ($(NF-1) == v || $(NF-1) == "(" v ")") { found = 1 } END { exit !found }' \
      || { echo "glibc-repoint: hostPkgs' libm has no $fn at ${older}"; exit 1; }
  done
  cp -a ${bundle} $out
  chmod -R u+w $out
  changed=()
  n=0
  while IFS= read -r -d "" f; do
    [ "$(head -c 4 "$f" | od -An -tx1 | tr -d ' \n')" = 7f454c46 ] || continue
    n=$((n + 1))
    said=$(python3 ${./glibc-repoint.py} "$f" "$f.repointed")
    if [ -e "$f.repointed" ]; then
      chmod --reference="$f" "$f.repointed"
      mv "$f.repointed" "$f"
      changed+=("$(basename "$f")")
      echo "glibc-repoint: ''${said#$out/}"
    fi
  done < <(find $out -type f -print0)
  [ "$n" -gt 0 ] || { echo "glibc-repoint: no ELF file in ${bundle}"; exit 1; }
  got=$(printf '%s\n' "''${changed[@]}" | sed '/^$/d' | sort | paste -sd' ')
  echo "glibc-repoint: $n ELF files; changed: ''${got:-none}"
  if [ "$got" != ${lib.escapeShellArg want} ]; then
    echo "glibc-repoint: expected to change exactly: ${want}"
    exit 1
  fi
''

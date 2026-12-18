# Verifies `contracts/basecamp_shell.cddl` and `contracts/generated/*` match freshly regenerated
# outputs from `scripts/regen-contracts.sh` (`G1260`, zero hand-typed roots).
{ pkgs
, src
, lcnCommon
, logosCppGen
, logosUiContracts
}:

pkgs.runCommand "logos-basecamp-generated-current" {
  nativeBuildInputs = [
    pkgs.bash
    pkgs.coreutils
    pkgs.diffutils
    pkgs.python3
    lcnCommon
    logosCppGen
  ];
} ''
  set -euo pipefail
  WORK="$TMPDIR/work"
  mkdir -p "$WORK"
  cp -R ${src}/contracts "$WORK/contracts"
  cp -R ${src}/scripts "$WORK/scripts"
  chmod -R u+w "$WORK"

  bash "$WORK/scripts/regen-contracts.sh" \
    "$WORK" \
    "${logosUiContracts}/share/logos-ui-contracts/contracts/consent_prompt.cddl" \
    "${logosUiContracts}/share/logos-ui-contracts/contracts/generated/consent_prompt.root" \
    "${logosUiContracts}/share/logos-ui-contracts/contracts/generated/consent_prompt.lcnbd"

  diff -u "${src}/contracts/basecamp_shell.cddl" "$WORK/contracts/basecamp_shell.cddl"
  diff -ru "${src}/contracts/generated" "$WORK/contracts/generated"

  echo "GENERATED-CURRENT: PASS (contracts/basecamp_shell.cddl and contracts/generated/* are up to date)"
  mkdir -p "$out"
  echo ok > "$out/result"
''

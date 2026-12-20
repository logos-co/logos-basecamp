<!--
Thanks for the PR. A short template so triage and review don't stall.
Delete sections that don't apply — don't leave placeholder text.
-->

## Summary

<!-- One or two sentences: what changes and why. -->

## Linked issues

<!-- e.g. Closes #123, Refs #456. Leave blank if none. -->

## Screenshots / recordings

<!-- Required for any user-visible UI change. -->

## Test plan

<!-- How you validated the change. Tick what applies. -->

- [ ] `nix build .#app` succeeds
- [ ] `nix build .#app-form-b` succeeds (Linux Form B, if applicable)
- [ ] `nix build .#unit-tests -L` and `nix build .#b1-unit-tests -L` pass
- [ ] `nix build .#b2-e2e-test -L` passes (Linux Form A E2E)
- [ ] `nix build .#b2-form-b-e2e-test -L` passes (Linux Form B E2E)
- [ ] `nix flake check` passes on host platform
- [ ] Manual verification on:
  - [ ] Linux (Form A — AppImage / local Nix build)
  - [ ] Linux (Form B — non-Wayland AppImage / local Nix build)
  - [ ] macOS (Form B — `.app` / local Nix build)
  - [ ] Windows (Form B UCRT — bundle / installer)
- [ ] N/A — docs/CI/tooling only

## Release notes

<!-- One line for the changelog. Prefix with fix:/feat:/chore:/docs:/test:/ci: -->

## Checklist

- [ ] Branch prefixed `fix/`, `feat/`, `chore/`, `docs/`, `test/`, or `ci/`
- [ ] No unrelated changes bundled in
- [ ] `ARCHITECTURE.md` / `README.md` / `CLAUDE.md` / `docs/` updated if behavior or build targets changed
- [ ] Uncommitted binaries, screenshots, `result` symlinks, or `.DS_Store` files removed

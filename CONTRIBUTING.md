# Contributing to Logos Basecamp

Thanks for contributing. This guide covers branch naming, build and test expectations, and PR workflow.

## Before you start

- **Bug fixes**: open (or find) a GitHub issue first if the bug is non-obvious. Small typo or formatting fixes can
  skip this.
- **New features**: open an issue with the feature template first so we can align on design before implementation.
- **Security issues**: do **not** open a public issue. Use
  [GitHub Private Vulnerability Reporting](https://github.com/logos-co/logos-basecamp/security/advisories/new).

## Branch naming

Use descriptive prefixes so intent is clear at a glance:

- `fix/<short-slug>` — bug fix
- `feat/<short-slug>` — new capability
- `chore/<short-slug>` — dependency bumps, housekeeping
- `docs/<short-slug>` — docs-only
- `test/<short-slug>` — test-only
- `ci/<short-slug>` — workflow or build plumbing

## Commit messages

- One purpose per commit. Split unrelated changes.
- Subject line: `<type>: <imperative summary>` (`fix:`, `feat:`, `chore:`, `docs:`, `test:`, `ci:`).
- Wrap the body at ~72 columns; explain *why* rather than restating the diff.
- Reference issues in the body (`Refs #123`, `Closes #456`).

## Building and testing

All builds go through Nix — do not invoke `cmake` directly for production or CI builds.

```bash
# Default local build (Linux: Form A; macOS: Form B)
nix build .#app
./result/bin/LogosBasecamp

# Linux non-Wayland Form B build
nix build .#app-form-b

# Run the full verification suite for your host platform
nix flake check
```

Targeted checks:

```bash
nix build .#b1-unit-tests -L          # Launcher, shell, Form A/B, StoreOrder, ConsentPrompt, ViewPackageVerifier
nix build .#unit-tests -L             # MainUIBackend, IntentBroker, ConfirmationQueue, InstallTrust
nix build .#qml-tests -L              # Shell QML tests
nix build .#sandbox-test -L           # QML guard regression tests
nix build .#evil-app-same -L          # Adversarial view sync with logos-qt-host
nix build .#generated-current -L      # CDDL contract bindings up to date
nix build .#symbol-gate -L            # Shell / main_ui symbol boundary check
nix build .#shell-single-image-gate -L # Single static image of LcnQt::guard_widgets + Logos::DesignSystem
nix build .#b2-e2e-test -L            # Linux Form A 8-app Q5 E2E
nix build .#b2-form-b-e2e-test -L     # Linux Form B 8-app Q5 E2E (zero Wayland)
```

Portable release-shaped builds:

```bash
nix build .#bin-bundle-dir            # Directory bundle (Linux Form A / macOS Form B)
nix build .#bin-appimage              # Linux Form A AppImage
nix build .#bin-bundle-dir-form-b     # Linux Form B directory bundle (zero Wayland)
nix build .#bin-appimage-form-b       # Linux Form B AppImage (zero Wayland)
nix build .#bin-macos-app             # macOS .app bundle
nix build .#packages.x86_64-windows.bin-bundle-dir # Windows Form B UCRT directory bundle (from x86_64-linux)
nix build .#packages.x86_64-windows.bin-installer  # Windows NSIS installer (from x86_64-linux)
```

### Iterating on shell QML without rebuilding

Set `DEV_QML_PATH=$PWD/src` to live-reload `main_ui` QML files from disk. See [CLAUDE.md](./CLAUDE.md) for details
and limitations.

## Before you open a PR

- [ ] Rebase onto the target branch to keep history clean.
- [ ] `nix flake check` (or all relevant checks listed above) passes locally with zero failures.
- [ ] For UI changes, attach screenshots or recordings.
- [ ] No unrelated files (`.DS_Store`, editor temp files, `result` symlinks, leftover scratch files).
- [ ] Update [ARCHITECTURE.md](./ARCHITECTURE.md), [README.md](./README.md), [CLAUDE.md](./CLAUDE.md), or
      [docs/](./docs/index.md) if behavior, CLI flags, contracts, or build targets changed.

## PR review flow

1. Open a draft PR using the repository PR template.
2. GitHub auto-assigns reviewers via [CODEOWNERS](./.github/CODEOWNERS).
3. All required CI checks across Linux, macOS, and Windows cross-build gates must be green.
4. At least one CODEOWNERS approval is required before merging.

## Style and conventions

- **C++**: C++20. Match the style of neighboring files in `launcher/`, `shell/`, `app/`, and `src/`. Respect the
  single-image invariant (`lcn-qt-host` owns `LcnQt::guard_widgets` and `Logos::DesignSystem`; `basecamp_shell` and
  `main_ui` link `LcnQt::guard_headers` only) and `MainUIBackend`'s child ownership direction (see
  [CLAUDE.md](./CLAUDE.md)).
- **QML**: Feature-axis `qt_add_qml_module` modules under `src/Basecamp/<Feature>/`. Use design tokens from `Theme`
  (`theme-literals` gate) and keep installer assets synchronized with `basecamp-installer-common`
  (`scripts/sync-installer-common.sh`, verified by the `installer-revisions` check).
- **Contracts**: Edit `contracts/*.cddl` and regenerate `contracts/generated/` (verified by `generated-current`).
- **Nix**: Modular derivations under `nix/`. Keep flake inputs aligned via `follows` so Qt and `nixpkgs` stay on one
  pinned toolchain (`logos-qt-host.lib.hostPkgsFor`).

## Licensing

By contributing, you agree that your contribution is dual-licensed under [Apache 2.0](./LICENSE-APACHE-v2) and
[MIT](./LICENSE-MIT), matching the repository license.

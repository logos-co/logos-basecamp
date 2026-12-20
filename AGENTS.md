# Agent Instructions

See [CLAUDE.md](CLAUDE.md) for the repository developer guide (Nix build targets, `DEV_QML_PATH` hot reload, C++20 /
QML layout, testing gates, and conventions).

For authoritative system design and platform integration rules, see:

- [ARCHITECTURE.md](ARCHITECTURE.md) — Process topology, Form A vs. Form B, Q5 "UI as a module" materialization, and `Backend <-> View Module <-> QML` interfaces
- [docs/presentation-profile.md](docs/presentation-profile.md) — `qt-host.presentation.1` platform integration, trusted dialogs, and security boundaries
- [docs/running-logos-core-nim.md](docs/running-logos-core-nim.md) — Build, launch, and E2E runbook across Linux (Form A & Form B), macOS, and Windows

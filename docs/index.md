# Documentation

- [Architecture Guide](../ARCHITECTURE.md)
  - Authoritative architecture reference with diagrams covering process supervision (`LogosBasecamp` launcher, `logosd`, `lcn-qt-host`, `lcn-qt-view-host`, `logos-module-host`), Form A vs. Form B across all platforms (including Linux Form A and Linux Form B), how "UI as a module" is materialized (`qt-host.presentation.1`, Q5 `.lgx` bundles, format-1 stubs, `liblcn_stubcheck`, `ViewPackageVerifier`, single-image invariant), `Backend <-> View Module (QmlAdapter / Logos.View 1.0) <-> QML` interfaces, `consent_prompt`, `LcnQt::guard`, deep links, and verification gates.
- [Testing & Full-Stack Runbook](../TESTING.md)
  - One-command full-stack launcher (`scripts/run-full-stack.sh`), manual build/install instructions for all 8 Q5 apps + live protocol modules, and automated Nix/Windows test gates.
- [Running Logos Basecamp on `logos-core-nim`](running-logos-core-nim.md)
  - How to build, launch, and test Logos Basecamp on macOS, Linux (Form A and Form B), and Windows, including Managed / External / Remote modes, running the full 10-module node + 8-app Q5 stack (devnet and live Testnet), CLI flags, `DEV_QML_PATH` hot reload, verification suites, and troubleshooting.
- [Presentation profile](presentation-profile.md)
  - The presentation profile Basecamp selects (`qt-host.presentation.1`) and its platform integration: Form A vs. Form B per platform, trusted Widgets dialogs, what a view may show, the documented departure from the amended BCP §5.4 on Form B platforms, `basecamp://` activation, shared-failure recovery, and platform limits.
- [Specification](spec.md)
  - High-level product specification: domain model, module and app lifecycles, QML guard policy, package management and trust model, app-to-app intents, user journeys, and supported platforms.
- [Project Description](project.md)
  - Repository layout, C++20 / Qt 6.12.1 / Nix stack, flake inputs, launcher and shell components (`LogosBasecamp`, `basecamp_shell`, `main_ui`, `FormAViewManager` / `FormBViewManager`, `StoreOrder`, `ConsentPromptService`, `IntentsModuleHost`), and automated test suites.
- [App-to-app intents](app-to-app-intents.md)
  - How apps and backends request capabilities without naming a provider, how `basecamp_shell` acts as the `intents_module` presenter, confirmation intents (`basecamp.confirm_*`) and `StoreOrder`, `basecamp://` deep links, error codes, and security invariants.
- [Decisions ledger](decisions.md)
  - Historical engineering decision ledger (`G*` rows).

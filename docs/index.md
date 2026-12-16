# Documentation

- [Running Logos Basecamp on `logos-core-nim`](running-logos-core-nim.md)
  - How to build, launch, and test the `logos-core-nim` port of Logos Basecamp, including Managed mode, the full 8-module node (including `logos-chat-module`) + 7 ported UI apps stack (devnet and live Testnet v0.4), remote mode, repo/fork map, verification suites, and troubleshooting.
- [Logos Basecamp Architecture (`logos-core-nim`)](architecture-logos-core-nim.md)
  - Detailed architecture guide with diagrams covering process boundaries, runtime ownership and supervision, `logos-core-nim.ui-bridge.v1`, how sandboxed Qt-free C++20 module backends communicate with QML views (`DynamicReplica` + `CborListSource`/`CborListModel`), host-consent intents (`basecamp.sensitive.prompt`, Powerbox `basecamp.files.pick`), QML sandboxing, and Linux Wayland view isolation.
- [Spec](spec.md)
  - High level description that is not project or stack specific. Describes the business logic, domain model, workflows, features, use cases, and functional requirements of the system.
- [Presentation profile](presentation-profile.md)
  - The presentation profile Basecamp selects (`qt-host.presentation.1`, the target of the all-modules refactor) and its platform integration: the form per platform, the trusted dialogs, what a view may show, the documented departure from the amended BCP §5.4 on macOS and Windows, activation by `basecamp://` links, and the limits by platform.
- [App-to-app intents](app-to-app-intents.md)
  - How one app asks another to do something without knowing who will do it. Covers the scenarios this release handles, how a provider and a caller declare themselves, the six error codes, known limitations (chiefly: nothing is signed yet), and what should come next.
- [Project Description](project.md)
  - Project-specific documentation covering how the project is structured, its modules and components, APIs, technology stack, operational procedures for building and testing, examples, and known limitations.

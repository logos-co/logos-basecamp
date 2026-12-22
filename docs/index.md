# Documentation

- [Spec](spec.md)
  - High level description that is not project or stack specific. Describes the business logic, domain model, workflows, features, use cases, and functional requirements of the system.
- [App-to-app intents](app-to-app-intents.md)
  - How one app asks another to do something without knowing who will do it. Covers the scenarios this release handles, how a provider and a caller declare themselves, the six error codes, known limitations (chiefly: nothing is signed yet), and what should come next.
- [Basecamp's API and its contracts](roles-and-contracts.md)
  - How Basecamp's screens reach Basecamp's own state through written contracts (`SettingsService` first), the rules, how a contract is tested and changed, why serving them to apps waits for the new core, and the decisions behind it, with their reasons.
- [Making a shell](making-a-shell.md)
  - What a shell is, what it may use (shell-common, the contract headers, Basecamp's services), its folder and pieces, how to try one, and what shipping a second shell takes. The test shell in `tests/test-shell/` is the worked example.
- [Project Description](project.md)
  - Project-specific documentation covering how the project is structured, its modules and components, APIs, technology stack, operational procedures for building and testing, examples, and known limitations.

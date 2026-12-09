# Documentation

- [Spec](spec.md)
  - High level description that is not project or stack specific. Describes the business logic, domain model, workflows, features, use cases, and functional requirements of the system.
- [App-to-app intents](app-to-app-intents.md)
  - How one app asks another to do something without knowing who will do it. Covers the scenarios this release handles, how a provider and a caller declare themselves, the six error codes, known limitations (chiefly: nothing is signed yet), and what should come next.
- [Roles and contracts](roles-and-contracts.md)
  - How Basecamp's own screens become apps (Settings first, then Home, Search and Activity): the roles, the contracts Basecamp serves them through `basecamp_api`, the rules, how it works on today's core and the new one, and the decisions behind it, with their reasons.
- [Project Description](project.md)
  - Project-specific documentation covering how the project is structured, its modules and components, APIs, technology stack, operational procedures for building and testing, examples, and known limitations.

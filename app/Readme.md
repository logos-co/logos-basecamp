# Basecamp Shell Backend (`app/`)

This directory holds the C++20 shell backend, view surface managers (`app/views/`: `FormAViewManager`,
`FormBViewManager`, `FilePick`), `logosd` control-plane integration (`app/lcn/`), trusted Widgets dialogs
(`app/dialogs/`: `ConsentPromptDialog`, `SecretInputWidget`, `TrustedWindowShareDialog`, install/uninstall/intent
dialogs), `intents_module` presenter (`app/intents/`), and `basecamp://` link handling (`app/links/`) linked into the
`basecamp_shell` module (`shell/`).

## Building

All builds use the root Nix flake (`../flake.nix`) — do not run `cmake` directly inside `app/`:

```bash
# Default build (Linux: Form A; macOS: Form B)
nix build .#app
./result/bin/LogosBasecamp

# Linux non-Wayland Form B build
nix build .#app-form-b
./result/bin/LogosBasecamp

# Run unit tests covering app/ and shell/
nix build .#unit-tests -L
nix build .#b1-unit-tests -L
```

See [../ARCHITECTURE.md](../ARCHITECTURE.md) for the complete architecture and [../README.md](../README.md) for all
platform build targets and CLI options.

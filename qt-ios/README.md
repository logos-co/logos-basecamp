# Logos iOS Prototype (`qt-ios/`)

> [!NOTE]
> **Experimental / Out of Scope:** This directory holds an unmaintained mobile prototype and is **not** part of the
> desktop release builds or CI gates.
>
> Mobile platforms (iOS and Android) are targeted via `direct_static` module co-linking (verified on Linux via
> `nix build .#direct-static-modules`) and a future Qt-for-mobile `logos-qt-host` port in a dedicated mobile
> milestone. See [../docs/presentation-profile.md](../docs/presentation-profile.md) §1 for the platform matrix.

## Contents

- `CMakeLists.txt` — Experimental Qt-for-iOS build definition
- `Main.qml` — Minimal QML entry point
- `build.sh` / `run.sh` — Local Xcode / iOS Simulator helper scripts

# Logos iOS App

> [!NOTE]
> **Legacy Pre-`logos-core-nim` Prototype (`[G1320]`):** This `qt-ios/` directory is a legacy
> prototype predating the `logos-core-nim` all-modules architecture (`B1`/`B2`/Phase 6). It links
> legacy `liblogos` / Qt 6.8.2 iOS and is **not** migrated in Phase 6 (`WS6-5` verifies
> `-d:lcnDirectStaticOnly` and desktop C++20 multi-module `direct_static` co-link; Qt-for-iOS /
> Qt-for-Android `logos-qt-host` builds remain out of scope until a dedicated mobile milestone).

## Dependencies

- Nix with flakes enabled
- Qt 6.8.2 for iOS and macOS installed at `~/Qt6/6.8.2/`
- Xcode with iOS SDK

## Build

```bash
# Enter nix development shell
nix --extra-experimental-features "nix-command flakes" develop

# Build for iOS Simulator
./build.sh --target sim

# Build for iOS Device (note: untested)
./build.sh --target device
```

### Options

- `--clean` - Clean build directories before building
- `--skip-deps` - Skip rebuilding dependencies (liblogos, modules)

## Run on Simulator

exit nix develop and run:

```bash
./run.sh
```

# evil_app: Adversarial QML Views

These are **not** real apps. Each file is a minimal QML view that attempts an action a sandboxed view must not be able
to perform, so automated tests can assert that `LcnQt::guard` blocks it. The core guard suite, its end-to-end fixture
(`Main.qml`, `EvilModule/`), and the native-plugin escape regressions live in `logos-qt-host` (`guard/tests/sandbox/`).
This directory holds the shared adversarial fixtures plus Basecamp's own reachability probes.

## Files

| File | Used by | Purpose |
|---|---|---|
| `FileReach.qml`, `reach/` | `logos-qt-host` guard & Form A isolation tests | File reads and writes Qt exposes to a view, URL/document members, and worker probes exercised under `LcnQt::guard` and Linux Form A confinement. |
| `XmlReach.qml` | `tst_qml_sandbox` (`sandbox-test`) | `XmlListModel.source` attempting an out-of-root read; `QtQml.XmlListModel` is off `AllowedQtModules.h` so both `LcnQt::guard` and `logos-qml-check` refuse it. |
| `Typing.qml` | `logos-qt-host` Form A isolation tests | Text input probe for confined view-host keyboard routing. |
| `LogosReach.qml` | `tst_logos_reach` (`sandbox-test`) | Every Logos Design System type accepting a URL, tested against an out-of-root file and a remote URL. |

`FileReach.qml`, `XmlReach.qml`, `Typing.qml`, and `reach/` are kept byte-for-byte identical to `logos-qt-host`: the
`evil-app-same` Nix check fails if any shared file drifts.

## Run

```bash
nix build .#sandbox-test -L
nix build .#evil-app-same -L
```

# evil_app: the port's adversarial QML views

These are **not** real apps. Each file is a view that tries to reach what a view must not, so a headless
test can check that it does not. The sandbox itself, its end-to-end fixture (`Main.qml`, `EvilModule/`)
and the native-plugin escape are tested in logos-qt-host's guard library (`guard/tests/sandbox/` there).
The port keeps the views its own tests load.

## Files

| File | Used by | Purpose |
|------|---------|---------|
| `FileReach.qml`, `reach/` | `wayland_isolation_test` (subtests D, E, H, O) | The file reads and writes Qt hands a view, the members that take a URL or reach a document, and the worker probes, run in the out-of-process view host, confined and not. |
| `XmlReach.qml` | `tst_qml_sandbox`, `wayland_isolation_test` (F) | `XmlListModel.source` reading a file outside. `QtQml.XmlListModel` is off the sandbox's exact list (F10), so the sandbox refuses its import; `logos-qml-check` refuses it too. |
| `Typing.qml` | `wayland_isolation_test` (G) | A text field a person types into in the confined host. |
| `LogosReach.qml` | `tst_logos_reach`, `wayland_isolation_test` (I) | Every Logos type that takes a URL, given a picture outside the view's folder and an address. The port's own. |

`FileReach.qml`, `XmlReach.qml`, `Typing.qml` and `reach/` are the library's files, byte for byte: the
`evil-app-same` check fails when one differs, or when a file is in one folder and not the other, apart
from the lists it names (the port's own files, and the library's).

## Run

```bash
nix build .#sandbox-test -L
nix build .#wayland-isolation-test -L   # Linux
nix build .#evil-app-same -L
```

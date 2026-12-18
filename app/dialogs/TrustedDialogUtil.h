#pragma once
// TrustedDialogUtil.h: single factory and helpers for all Logos Basecamp trusted
// Qt Widgets dialogs (`app/dialogs/`, `G1263`, `O15`, `PRESENTATION-PROFILE.md` §7.6).
//
// Security invariants:
//   - Single-image guard (`Q2-C1`, `G1261`): NEVER links `LcnQt::guard_widgets` directly!
//     Routes `trust_dialog` through `lcn_trusted_qt_host_v1_t::trust_dialog` (in `lcn-qt-host`)
//     or an explicitly injected `TrustDialogFn` hook (in Stage-2 `LogosBasecamp` / unit tests).
//   - Modality & event-loop rule (`G1109`): every dialog is `Qt::WindowModal` (macOS sheet),
//     `WA_DeleteOnClose = false`, and shown via `open()` — NEVER `exec()`.
//   - Authenticated vs untrusted separation (`SPEC BCP l.386`): untrusted app/publisher
//     text is ALWAYS rendered with `Qt::PlainText` + `Qt::NoTextInteraction` inside a clearly
//     labelled container visually separate from authenticated identifiers.

#include <lcn/trusted_qt_host.h>

#include <QString>
#include <functional>

class QDialog;
class QFrame;
class QLabel;
class QPushButton;
class QWidget;

namespace logos::dialogs {

// Exact dynamic Qt property name checked by `logos-qt-host/guard/src/TrustedDialog.cpp`
// (`lcn::qt::kSecretFieldProperty`, `B1-C2`, `G1166`, `G1217`).
inline constexpr char kSecretFieldProperty[] = "lcnSecretField";

// Hook signature matching `lcn::qt::trustDialog(QDialog*)` / `hostTable->trust_dialog`.
using TrustDialogFn = std::function<void*(QDialog*)>;

// Sets/gets the process-local trusted-dialog hook used when callers pass `hostTable == nullptr`.
// - `libbasecamp_shell.so` binds this to `hostTable->trust_dialog(hostTable->host_ctx, dlg)`.
// - Stage-2 `LogosBasecamp` / unit tests bind it to `lcn::qt::trustDialog`.
void setDefaultTrustDialogHook(TrustDialogFn fn);
TrustDialogFn defaultTrustDialogHook();

// Configures `dlg` as a Basecamp trusted Widgets dialog:
//   1. Sets `Qt::WindowModal` and `WA_DeleteOnClose = false`.
//   2. Sets `defaultCancelButton` (if provided) as the default & autoDefault button.
//   3. Registers `dlg` with the process's single-image `LcnQt::guard_widgets` helper via
//      `hostTable->trust_dialog` (preferred) or `defaultTrustDialogHook()`.
//
// Returns true iff the trusted-dialog helper was installed (non-null return from `trust_dialog`).
// Fail-closed: callers in `libbasecamp_shell` MUST refuse to show a security dialog if this
// returns false!
bool configureTrustedDialog(QDialog* dlg,
                            const lcn_trusted_qt_host_v1_t* hostTable = nullptr,
                            QPushButton* defaultCancelButton = nullptr);

// Creates a read-only plain-text QLabel (`Qt::PlainText`, `Qt::NoTextInteraction`, word-wrapped).
QLabel* makePlainLabel(const QString& text, QWidget* parent, const char* objectName = nullptr);

// Creates a visibly framed container holding an authenticated heading (shell words) and an
// untrusted app/caller-supplied plain-text body (`[SPEC BCP l.386]`).
QFrame* makeUntrustedMessageBox(const QString& heading,
                                const QString& untrustedText,
                                QWidget* parent,
                                const char* bodyObjectName = nullptr);

}  // namespace logos::dialogs

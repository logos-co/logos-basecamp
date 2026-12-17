#pragma once
// The keys a shell prompt keeps from every shortcut (Fable's stack review §1, planning's option A): those
// that type text and those that work the dialog. A view's QML `Shortcut` is held off by the shell's
// matcher (restricted/ViewShortcuts.h), but a view's Controls `Action`, and so a `Button`'s or a
// `MenuItem`'s action, registers its shortcut with QtQuick.Templates' matcher itself (qquickaction.cpp),
// which matches while the focus is in a transient child of the view's window: the prompt. So without
// this, `Action { shortcut: "Return" }` in a view took Return from the prompt, and one for a letter took
// the letter while the focus was on the prompt's button.
//
// A key reaches the shortcut map only if the focused widget and its parents up to the window leave its
// ShortcutOverride ignored (QApplication::notify). The line edit claims plain letters and its editing
// keys itself. The prompt claims, as the last parent:
// - Return, Enter, Esc, Tab and Backtab: they confirm, cancel and move the focus; and on macOS Cmd+.,
//   which cancels there too (QDialog checks QKeySequence::Cancel, which the Cocoa theme gives it; kept
//   by key here, so the offscreen tests see the same rule);
// - any key whose text is printable, whatever its modifiers, since what counts is what the key types:
//   Option types characters on macOS, and on Windows AltGr reports Ctrl+Alt;
// except a chord of the shell's or the system's, which types nothing: Cmd or Ctrl on macOS (the menu
// bar's key equivalents, Cmd+Q, Cmd+M), Ctrl without Alt or the Windows/Super key elsewhere; and, off
// macOS, Alt without Ctrl, a button's mnemonic. Those keys a view's `Shortcut` still can't take (the
// matcher); a view's `Action` can. Such a key types nothing, and Return and Esc still end the prompt.

#include <QChar>
#include <QDialog>
#include <QEvent>
#include <QKeyEvent>
#include <QList>
#include <QObject>
#include <QString>

#include <algorithm>

namespace logos::views {

inline bool promptKeepsKey(const QKeyEvent* e)
{
    const Qt::KeyboardModifiers m = e->modifiers();
#ifdef Q_OS_MACOS
    if (e->key() == Qt::Key_Period && (m & ~Qt::KeypadModifier) == Qt::ControlModifier) return true;  // Cmd+.
    if (m & (Qt::ControlModifier | Qt::MetaModifier)) return false;  // Cmd (Qt's Control here), Ctrl
#else
    if (m & Qt::MetaModifier) return false;  // the Windows or Super key
    // Ctrl alone is a chord, Alt alone a mnemonic; both together is AltGr on Windows.
    if (bool(m & Qt::ControlModifier) != bool(m & Qt::AltModifier)) return false;
#endif
    switch (e->key()) {
    case Qt::Key_Return:
    case Qt::Key_Enter:
    case Qt::Key_Escape:
    case Qt::Key_Tab:
    case Qt::Key_Backtab:
        return true;
    default:
        break;
    }
    const QList<uint> text = e->text().toUcs4();
    return !text.isEmpty() && std::all_of(text.begin(), text.end(), [](uint c) { return QChar::isPrint(char32_t(c)); });
}

// Claims a ShortcutOverride the prompt keeps, as it reaches the dialog.
class PromptKeyKeeper : public QObject {
public:
    using QObject::QObject;

protected:
    bool eventFilter(QObject* watched, QEvent* e) override
    {
        if (e->type() == QEvent::ShortcutOverride && promptKeepsKey(static_cast<QKeyEvent*>(e))) {
            e->accept();
            return true;
        }
        return QObject::eventFilter(watched, e);
    }
};

// Every prompt of the shell's calls this once, on the dialog (ShellPromptDialog, SensitivePrompt). The
// keeper is the dialog's child named kPromptKeyKeeper (tests take it away for their controls).
inline constexpr char kPromptKeyKeeper[] = "promptKeyKeeper";

inline void keepPromptKeys(QDialog* dialog)
{
    auto* keeper = new PromptKeyKeeper(dialog);
    keeper->setObjectName(QLatin1String(kPromptKeyKeeper));
    dialog->installEventFilter(keeper);
}

}  // namespace logos::views

#pragma once
// The keys a shell prompt keeps from every shortcut (Fable's stack review §1, §7; planning's option A). A
// view's Controls `Action`, and so a `Button`'s or a `MenuItem`'s action, registers its shortcut with
// QtQuick.Templates' matcher itself, whatever matcher the shell installs (qquickaction.cpp). Templates'
// matcher says yes while the focus is in a transient child of the view's window: the prompt. So without
// this, `Action { shortcut: "Return" }` in a view took Return from the prompt, and one for a letter took
// the letter while the focus was on the prompt's button.
//
// A key reaches the shortcut map only if the focused widget and its parents up to the window leave its
// ShortcutOverride ignored (QApplication::notify). The prompt, as the last parent, claims every key, with
// one exception on each platform:
// - macOS: a ShortcutOverride with no text and Cmd or Ctrl held. That is how the menu bar asks before it
//   takes a key equivalent (qcocoansmenu.mm), so Cmd+Q and Cmd+M still work. A key typed with Cmd or Ctrl
//   carries text, so the prompt claims it.
// - Elsewhere: Alt with the letter of one of the prompt's own buttons (its mnemonic). A window-modal
//   prompt already keeps the main window's menu keys from firing, so nothing else needs to pass. The
//   prompt claims AltGr (which Windows reports as Ctrl+Alt) and Alt with any other letter.
// The claim also covers arrows, F-keys and macOS dead keys, which carry no text.
//
// While a shortcut of several keys is half typed (`Action { shortcut: "W, S" }`, up to four keys), Qt
// sends no ShortcutOverride at all: the next key goes straight to the shortcut map
// (qwindowsysteminterface.cpp, handleShortcutEvent). A view could press W just before it asks for the
// prompt and take the first letter typed into it. So the prompt ends any half-typed shortcut whenever it
// becomes the active window. Qt's own reset is private, so this offers the map a key that no shortcut can
// name: a sequence that doesn't go on with it ends there.
//
// What a view can still take: off macOS, Alt with a letter of the prompt's own buttons, when the view has
// a `Button` with the same `&` letter. Both match, so Qt runs the view's action and only moves the focus
// to the prompt's button. It types nothing, and no sequence can start there (Qt prefers the prompt
// button's exact match). docs/project.md lists it under Known Limitations.
//
// QShortcutMap is Qt's private API, tied to the Qt version (Qt6::GuiPrivate): checked on Qt 6.10.2 by
// view_windows_test, and on 6.12.1 by Fable. On macOS its headers bring in CoreFoundation, whose
// ConditionalMacros.h defines `pascal` as nothing, and the logos headers have a variable of that name
// (logos/qt/contract_desc.hpp): include this after them.

#include <QAbstractButton>
#include <QDialog>
#include <QEvent>
#include <QKeyEvent>
#include <QKeySequence>
#include <QList>
#include <QObject>
#include <QPointer>

#include <private/qguiapplication_p.h>
#include <private/qshortcutmap_p.h>

#include <algorithm>

namespace logos::views {

inline bool promptKeepsKey(const QDialog* dialog, const QKeyEvent* e)
{
#ifdef Q_OS_MACOS
    Q_UNUSED(dialog);
    // Cmd is Qt's Control here, Ctrl its Meta.
    return !(e->text().isEmpty() && (e->modifiers() & (Qt::ControlModifier | Qt::MetaModifier)));
#else
    if ((e->modifiers() & ~Qt::KeypadModifier) != Qt::AltModifier) return true;
    const QKeySequence pressed(e->keyCombination());
    const QList<QAbstractButton*> buttons = dialog->findChildren<QAbstractButton*>();
    return std::none_of(buttons.begin(), buttons.end(), [&pressed](const QAbstractButton* b) {
        return b->isVisible() && b->isEnabled() && !b->shortcut().isEmpty() && b->shortcut() == pressed;
    });
#endif
}

// Ends a shortcut of several keys that is half typed. A sequence has at most four keys, and no shortcut
// can name Key_Dead_Greek, so one key ends any of them; the loop only bounds it.
inline void endHalfTypedShortcut()
{
    QGuiApplicationPrivate* app = QGuiApplicationPrivate::instance();
    if (!app) return;
    QShortcutMap& map = app->shortcutMap;
    for (int i = 0; i < 4 && map.state() == QKeySequence::PartialMatch; ++i) {
        QKeyEvent key(QEvent::ShortcutOverride, Qt::Key_Dead_Greek, Qt::NoModifier);
        map.tryShortcut(&key);
    }
}

// Claims a ShortcutOverride the prompt keeps, as it reaches the dialog, and ends a half-typed shortcut
// when the dialog becomes the active window.
class PromptKeyKeeper : public QObject {
public:
    explicit PromptKeyKeeper(QDialog* dialog) : QObject(dialog), m_dialog(dialog) {}

protected:
    bool eventFilter(QObject* watched, QEvent* e) override
    {
        if (e->type() == QEvent::WindowActivate) {
            endHalfTypedShortcut();
        } else if (e->type() == QEvent::ShortcutOverride && m_dialog
                   && promptKeepsKey(m_dialog, static_cast<QKeyEvent*>(e))) {
            e->accept();
            return true;
        }
        return QObject::eventFilter(watched, e);
    }

private:
    QPointer<QDialog> m_dialog;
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

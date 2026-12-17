#pragma once
// The shell-drawn prompt for a method whose request is sensitive (QML surface design §3.9, S1, S3;
// step 1), the same sheet in both modes:
// - it names the app in the shell's own words (the pair record's app), apart from what the view says;
// - the view's title, text and each label show as plain text (Qt::PlainText: markup shows letter for
//   letter), at most 128, 1024 and 64 bytes, checked again here; the text at most kMaxTextLines lines,
//   and a field's name, shown when it has no label, held as a label is (Q4), with a label too. The
//   64 bytes for a name are [IMPL]: the interface sets no length for a field name and asks tooling
//   to state its limits (spec-module-interface l.268-271, l.853 at 6cac8335);
// - 1 to 4 fields, each a password line; `confirm` asks twice and the sheet refuses a mismatch itself;
//   each value is held to its field's declared size in UTF-8 bytes, least and largest (OK stays off
//   below the least, Q4), and to kMaxSecretBytes [IMPL];
// - the values leave as UTF-8 bytes in buffers the caller owns and wipes. Nothing else is wiped: Qt's
//   line edit keeps what was typed in its own string, in its undo history (an entry per character,
//   in password mode too) and in the buffers it freed, unzeroed, as the text grew or was cleared, and
//   Qt offers no way to erase them (QLineEdit has no setUndoRedoEnabled). So clearing the fields
//   erases nothing, and the sheet doesn't pretend to. A documented limit (docs/project.md, Known
//   Limitations, "A typed secret stays in the shell's memory"): reading a secret back needs the shell process's memory or a core dump of it. The
//   shell is trusted (A3), and the rule is that no secret reaches a view's engine or a log;
// - no shortcut of a view's takes a key typed into the sheet: not Return or Esc, which end it, nor a
//   character or a letter typed with the focus on a button (Fable's stack review §1, §6, §7). The sheet
//   claims every key before any shortcut, except on macOS the menu bar's question (so Cmd+Q and Cmd+M
//   still work) and elsewhere its own buttons' Alt mnemonics, and it ends a shortcut of several keys
//   that a view half typed just before it opened (lcn/qt/TrustedDialog.h says how). That holds a view's
//   Controls `Action` too (a `Button`'s or `MenuItem`'s), whose matcher is Templates' own whatever the
//   shell installs (qquickaction.cpp). The shell's main also installs a shortcut matcher that holds a
//   view's QML `Shortcut`, of either context, off the sheet (lcn/qt/ViewShortcuts.h); the sheet no
//   longer depends on it. ShortcutBridge's copies of a view's shortcuts are widget shortcuts on the
//   shell's window, and Qt passes over those while a modal window stands over it
//   (qshortcut_widgets.cpp, tryModalHelper). view_windows_test checks each kind of shortcut with the
//   sheet window-modal and app-modal, and a half-typed shortcut and a chord typed in the sheet, in a
//   QQuickWidget and in a QQuickView, each with a part of the guard taken away as the control. Known
//   Limitations in docs/project.md has what a view can still take. A process that shows views and
//   prompts must do the same.
#include "views/HostControlFrames.h"

#include <logos/qt/view/host.hpp>

#include <QDialog>
#include <QList>
#include <QString>
#include <QStringView>

class QDialogButtonBox;
class QLabel;
class QLineEdit;

namespace logos::views {

using frames::kMaxSecretBytes;

class ShellPromptDialog final : public QDialog {
    Q_OBJECT

public:
    ShellPromptDialog(QWidget* parent, const QString& appLabel, const logos::qt::view::PromptRequest& request);

    // The lines a prompt's text may have [IMPL] (Q4): 1024 bytes of newlines would be a sheet taller than
    // the screen.
    static constexpr int kMaxTextLines = 16;

    // The reason a request is INVALID_PARAMS, or empty.
    static QString checkRequest(const logos::qt::view::PromptRequest& request);
    // The bytes field `i` may hold.
    static int limitOf(const logos::qt::view::PromptField& field);
    // The UTF-8 bytes QString::toUtf8() makes of `text`, counted without making them: recheck() runs at
    // each key, and a copy would be one more the shell doesn't wipe. 1 to 3 per UTF-16 unit, 4 per
    // surrogate pair, none for a lone surrogate, which toUtf8() drops (Qt 6.10.2 and 6.12.1,
    // QUtf8::convertFromUnicode). shell_prompt_dialog_test holds it to toUtf8().
    static qsizetype utf8Size(QStringView text);

    // The values typed, one per field; the line edits are emptied, which erases nothing (above). Only
    // after the sheet was accepted.
    logos::qt::view::SecretValues takeValues();
    // Why OK is off, or empty (tests).
    QString problem() const;

private:
    void recheck();

    struct Row {
        QLineEdit* value = nullptr;
        QLineEdit* again = nullptr;
        int limit = 0;
        int least = 0;
    };
    QList<Row> m_rows;
    QLabel* m_problem = nullptr;
    QDialogButtonBox* m_buttons = nullptr;
};

}  // namespace logos::views

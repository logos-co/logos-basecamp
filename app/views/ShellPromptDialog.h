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
// - no shortcut of a view's takes a key the sheet needs: Return and Esc, which end it, a character
//   typed with a modifier (Option on macOS, AltGr elsewhere), and a letter typed with the focus on a
//   button. Two guards (Fable's stack review §1, §6; planning's option A):
//   - the shell's main installs a shortcut matcher that holds a view's QML `Shortcut`, of either
//     context, off the sheet (restricted/ViewShortcuts.h says why Qt Quick's and Templates' each alone
//     fail);
//   - the sheet claims, before any shortcut, every key that types text or works it, as a key event
//     (views/PromptKeys.h). That holds a view's Controls `Action` too (a `Button`'s or `MenuItem`'s),
//     whose matcher is Templates' own whatever the shell installs (qquickaction.cpp). It leaves the
//     shell's and the system's chords (Cmd+Q and Cmd+M on macOS) and, off macOS, the buttons' Alt
//     mnemonics: claiming every key turned those off (planning's call).
//   ShortcutBridge's copies of a view's shortcuts are widget shortcuts on the shell's window, and Qt
//   passes over those while a modal window stands over it (qshortcut_widgets.cpp, tryModalHelper).
//   view_windows_test checks each kind of shortcut with the sheet window-modal and app-modal, with each
//   guard taken away as the control. A process that shows views and prompts must do both.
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
    // surrogate pair, none for a lone surrogate, which toUtf8() drops (Qt 6.10.2,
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

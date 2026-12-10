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
// - the values leave as UTF-8 bytes in buffers the caller owns and wipes. Qt's line edit keeps the
//   typed text in its own string, which the shell cannot wipe; the shell is trusted (A3), and the
//   rule is that no secret reaches a view's engine or a log.
#include "views/HostControlFrames.h"

#include <logos/qt/view/host.hpp>

#include <QDialog>
#include <QList>
#include <QString>

class QDialogButtonBox;
class QLabel;
class QLineEdit;

namespace logos::views {

using frames::kMaxSecretBytes;

class ShellPromptDialog final : public QDialog {
    Q_OBJECT

public:
    ShellPromptDialog(QWidget* parent, const QString& appLabel, const logos::qt::view::PromptRequest& request);
    ~ShellPromptDialog() override;

    // The lines a prompt's text may have [IMPL] (Q4): 1024 bytes of newlines would be a sheet taller than
    // the screen.
    static constexpr int kMaxTextLines = 16;

    // The reason a request is INVALID_PARAMS, or empty.
    static QString checkRequest(const logos::qt::view::PromptRequest& request);
    // The bytes field `i` may hold.
    static int limitOf(const logos::qt::view::PromptField& field);

    // The values typed, one per field; the line edits are emptied. Only after the sheet was accepted.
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

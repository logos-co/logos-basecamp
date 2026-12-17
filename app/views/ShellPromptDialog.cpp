#include "views/ShellPromptDialog.h"

#include <lcn/qt/TrustedDialog.h>

#include <QDialogButtonBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QSet>
#include <QVBoxLayout>

namespace logos::views {

namespace qv = logos::qt::view;

namespace {

QString checkText(const QString& text, int maxBytes, const char* what, bool newlines)
{
    if (text.toUtf8().size() > maxBytes) return QStringLiteral("%1 is over %2 bytes").arg(QLatin1String(what)).arg(maxBytes);
    for (const QChar c : text) {
        if (newlines && c == QLatin1Char('\n')) continue;
        if (c.category() == QChar::Other_Control) return QStringLiteral("%1 holds a control character").arg(QLatin1String(what));
    }
    return {};
}

QLabel* plainLabel(const QString& text, QWidget* parent, const char* name)
{
    auto* label = new QLabel(parent);
    label->setObjectName(QLatin1String(name));
    label->setTextFormat(Qt::PlainText);
    label->setTextInteractionFlags(Qt::NoTextInteraction);
    label->setWordWrap(true);
    label->setText(text);
    return label;
}

}  // namespace

QString ShellPromptDialog::checkRequest(const qv::PromptRequest& request)
{
    if (QString why = checkText(request.title, 128, "the title", false); !why.isEmpty()) return why;
    if (QString why = checkText(request.text, 1024, "the text", true); !why.isEmpty()) return why;
    // Q4: newlines alone would make the sheet taller than the screen.
    if (request.text.count(QLatin1Char('\n')) >= kMaxTextLines)
        return QStringLiteral("the text is over %1 lines").arg(kMaxTextLines);
    if (request.fields.isEmpty() || request.fields.size() > 4) return QStringLiteral("a prompt asks for 1 to 4 fields");
    QSet<QString> seen;
    for (const qv::PromptField& f : request.fields) {
        if (f.field.isEmpty()) return QStringLiteral("a prompt field has no name");
        // Q4: with no label the sheet shows the name, so it is held to a label's rules, with a label
        // too. [IMPL] The 64 bytes are Basecamp's own limit: the interface sets no length for a field
        // name (spec-module-interface l.268-271 at 6cac8335) and asks tooling to document its limits
        // and fail explicitly past them (l.853-854). Here a longer name is refused as INVALID_PARAMS.
        if (QString why = checkText(f.field, 64, "a field's name", false); !why.isEmpty()) return why;
        if (seen.contains(f.field)) return QStringLiteral("a prompt field appears twice");
        seen.insert(f.field);
        if (QString why = checkText(f.label, 64, "a label", false); !why.isEmpty()) return why;
        if (f.minBytes > static_cast<std::uint32_t>(limitOf(f)))
            return QStringLiteral("a prompt field's least size is over what it may hold");
    }
    return {};
}

qsizetype ShellPromptDialog::utf8Size(QStringView text)
{
    qsizetype bytes = 0;
    for (qsizetype i = 0; i < text.size(); ++i) {
        const char16_t u = text[i].unicode();
        if (u < 0x80) {
            bytes += 1;
        } else if (u < 0x800) {
            bytes += 2;
        } else if (!QChar::isSurrogate(u)) {
            bytes += 3;
        } else if (QChar::isHighSurrogate(u) && i + 1 < text.size() && QChar::isLowSurrogate(text[i + 1].unicode())) {
            bytes += 4;
            ++i;
        }
        // A lone surrogate: none.
    }
    return bytes;
}

int ShellPromptDialog::limitOf(const qv::PromptField& field)
{
    return field.maxBytes > 0 && field.maxBytes < static_cast<std::uint32_t>(kMaxSecretBytes)
               ? static_cast<int>(field.maxBytes)
               : kMaxSecretBytes;
}

ShellPromptDialog::ShellPromptDialog(QWidget* parent, const QString& appLabel, const qv::PromptRequest& request)
    : QDialog(parent)
{
    setObjectName(QStringLiteral("shellPrompt"));
    setWindowTitle(tr("Logos Basecamp"));
    ::lcn::qt::trustDialog(this);  // no shortcut, a view's Action included, takes its keys (lcn/qt/TrustedDialog.h)
    auto* layout = new QVBoxLayout(this);
    // The shell's own words first: which app asks, from the pair record, not from the view.
    layout->addWidget(plainLabel(tr("%1 asks for this:").arg(appLabel), this, "app"));
    if (!request.title.isEmpty()) layout->addWidget(plainLabel(request.title, this, "title"));
    if (!request.text.isEmpty()) layout->addWidget(plainLabel(request.text, this, "text"));

    auto* form = new QFormLayout();
    for (int i = 0; i < request.fields.size(); ++i) {
        const qv::PromptField& f = request.fields.at(i);
        Row row;
        row.limit = limitOf(f);
        row.least = static_cast<int>(f.minBytes);  // at most limit: checkRequest
        row.value = new QLineEdit(this);
        row.value->setObjectName(QStringLiteral("value.%1").arg(i));
        row.value->setEchoMode(QLineEdit::Password);
        connect(row.value, &QLineEdit::textChanged, this, &ShellPromptDialog::recheck);
        auto* label = plainLabel(f.label.isEmpty() ? f.field : f.label, this, "label");
        label->setObjectName(QStringLiteral("label.%1").arg(i));
        form->addRow(label, row.value);
        if (f.confirm) {
            row.again = new QLineEdit(this);
            row.again->setObjectName(QStringLiteral("again.%1").arg(i));
            row.again->setEchoMode(QLineEdit::Password);
            connect(row.again, &QLineEdit::textChanged, this, &ShellPromptDialog::recheck);
            form->addRow(plainLabel(tr("Again"), this, "againLabel"), row.again);
        }
        m_rows.append(row);
    }
    layout->addLayout(form);
    m_problem = plainLabel(QString(), this, "problem");
    layout->addWidget(m_problem);
    m_buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, this);
    connect(m_buttons, &QDialogButtonBox::accepted, this, &QDialog::accept);
    connect(m_buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    layout->addWidget(m_buttons);
    recheck();
}

void ShellPromptDialog::recheck()
{
    QString why;
    bool tooShort = false;
    for (const Row& r : std::as_const(m_rows)) {
        const qsizetype bytes = utf8Size(r.value->text());
        if (bytes > r.limit) {
            why = tr("A value is over %1 bytes.").arg(r.limit);
            break;
        }
        // Q4: the field's least size, so a short value is not sent only to come back INVALID_PARAMS.
        // An empty field keeps OK off without a word.
        if (bytes < r.least) {
            tooShort = true;
            if (bytes > 0) {
                why = tr("A value needs at least %1 bytes.").arg(r.least);
                break;
            }
            continue;
        }
        if (r.again && r.again->text() != r.value->text()) {
            why = tr("The two entries do not match.");
            break;
        }
    }
    m_problem->setText(why);
    m_problem->setVisible(!why.isEmpty());
    m_buttons->button(QDialogButtonBox::Ok)->setEnabled(why.isEmpty() && !tooShort);
}

QString ShellPromptDialog::problem() const { return m_problem->text(); }

qv::SecretValues ShellPromptDialog::takeValues()
{
    qv::SecretValues out;
    out.reserve(static_cast<std::size_t>(m_rows.size()));
    for (Row& r : m_rows) {
        QByteArray bytes = r.value->text().toUtf8();
        out.emplace_back(reinterpret_cast<const std::uint8_t*>(bytes.constData()),
                         reinterpret_cast<const std::uint8_t*>(bytes.constData()) + bytes.size());
        bytes.fill('\0');
        // Empties the fields; erases nothing (ShellPromptDialog.h).
        r.value->clear();
        if (r.again) r.again->clear();
    }
    return out;
}

}  // namespace logos::views

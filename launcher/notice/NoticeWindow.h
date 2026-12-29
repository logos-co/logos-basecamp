#pragma once
// The window of `basecamp-notice`: a title, a text and one button, or two. Title and text are plain text, whatever they hold,
// since paths and other programs' messages are among them.

#include <QDialog>
#include <QHBoxLayout>
#include <QLabel>
#include <QPushButton>
#include <QVBoxLayout>

namespace logos::notice {

inline constexpr qsizetype kMaxText = 4000;   // characters

inline constexpr int kQuit = 2;   // what the window ends with, and the program too

inline void fill(QDialog& window, const QString& title, QString text, bool withQuit = false)
{
    if (text.size() > kMaxText) text = text.left(kMaxText) + QChar(0x2026);
    window.setWindowTitle(QStringLiteral("Logos Basecamp"));
    window.setMinimumWidth(420);
    auto* column = new QVBoxLayout(&window);
    column->setContentsMargins(24, 24, 24, 24);
    column->setSpacing(16);
    const auto add = [&](const QString& words) {
        auto* label = new QLabel(&window);
        label->setTextFormat(Qt::PlainText);
        label->setWordWrap(true);
        label->setMaximumWidth(640);
        label->setText(words);
        column->addWidget(label);
        return label;
    };
    auto* head = add(title.left(200));
    QFont bold = head->font();
    bold.setBold(true);
    head->setFont(bold);
    add(text)->setTextInteractionFlags(Qt::TextSelectableByMouse);   // it may name a file
    auto* close = new QPushButton(QStringLiteral("OK"), &window);
    close->setDefault(true);
    QObject::connect(close, &QPushButton::clicked, &window, &QDialog::accept);
    auto* row = new QHBoxLayout;
    row->addStretch();
    if (withQuit) {
        auto* quit = new QPushButton(QStringLiteral("Quit"), &window);
        quit->setAutoDefault(false);   // a Return that was meant for another window ends nothing
        QObject::connect(quit, &QPushButton::clicked, &window, [&window] { window.done(kQuit); });
        row->addWidget(quit);
    }
    row->addWidget(close);
    column->addLayout(row);
}

}  // namespace logos::notice

#pragma once

// A part of the shell that reaches Basecamp's state only through what its page
// is handed (Settings' SettingsPage, Home's WelcomePage). None of its files
// imports the shell, names a shell file, or reads the global `backend` or
// `themeManager`, so each shell can place the page, and a test can run it
// with no shell at all. Only the page holds what it is handed, and never
// hands it down; nothing binds a property to a function: a view takes data,
// emits what it wants and is answered, so each one is tested alone.
// tests/settings_boundary_test.cpp and tests/home_boundary_test.cpp.

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTest>

namespace boundary_check {

// The page that holds what the part is handed: its name (its file, without
// ".qml") and the properties it holds them in.
struct Page {
    QString name;
    QStringList held;
};


struct Literal {
    int line;
    QString text;
};

// A file read once, telling code, comments and strings apart. `code` has the
// comments blanked; `bare` the strings' insides too. Both keep every line
// break, so line numbers hold.
struct Scanned {
    QString code;
    QString bare;
    QList<Literal> strings;
};

inline Scanned scan(const QString& text)
{
    Scanned out;
    enum class State { Code, LineComment, BlockComment, String } state = State::Code;
    QChar quote;
    int line = 1;
    Literal literal;
    auto put = [&](QChar code, QChar bare) { out.code += code; out.bare += bare; };
    for (int i = 0; i < text.size(); ++i) {
        const QChar c = text.at(i);
        const QChar next = i + 1 < text.size() ? text.at(i + 1) : QChar();
        const QChar blank = c == QLatin1Char('\n') ? c : QLatin1Char(' ');
        switch (state) {
        case State::Code:
            if (c == QLatin1Char('/') && (next == QLatin1Char('/') || next == QLatin1Char('*'))) {
                state = next == QLatin1Char('/') ? State::LineComment : State::BlockComment;
                put(QLatin1Char(' '), QLatin1Char(' '));
                put(QLatin1Char(' '), QLatin1Char(' '));
                ++i;
            } else if (c == QLatin1Char('"') || c == QLatin1Char('\'') || c == QLatin1Char('`')) {
                state = State::String;
                quote = c;
                literal = {line, {}};
                put(c, c);
            } else {
                put(c, c);
            }
            break;
        case State::LineComment:
            if (c == QLatin1Char('\n')) state = State::Code;
            put(blank, blank);
            break;
        case State::BlockComment:
            if (c == QLatin1Char('*') && next == QLatin1Char('/')) {
                state = State::Code;
                put(QLatin1Char(' '), QLatin1Char(' '));
                put(QLatin1Char(' '), QLatin1Char(' '));
                ++i;
            } else {
                put(blank, blank);
            }
            break;
        case State::String:
            if (c == QLatin1Char('\\') && next != QLatin1Char('\n') && !next.isNull()) {
                literal.text += c;
                literal.text += next;
                put(c, QLatin1Char(' '));
                put(next, QLatin1Char(' '));
                ++i;
            } else if (c == quote || (c == QLatin1Char('\n') && quote != QLatin1Char('`'))) {
                // A quote other than a template's ends at the line, whatever it held.
                state = State::Code;
                out.strings << literal;
                put(c, c);
            } else {
                literal.text += c;
                put(c, blank);
            }
            break;
        }
        if (c == QLatin1Char('\n')) ++line;
    }
    return out;
}

// QML's `import` and a JavaScript file's `.import`; group 1 is what it imports
// (a module's name without a trailing `;`).
inline const QRegularExpression& importLine()
{
    static const QRegularExpression import(QStringLiteral("^[ \\t]*\\.?import[ \\t]+(\"[^\"\\n]*\"|[\\w.]+)"),
                                           QRegularExpression::MultilineOption);
    return import;
}

// A quoted import of a file or folder beside the importer: no path, no "..", no URL.
inline bool importsBeside(const QString& quoted)
{
    return !quoted.contains(QLatin1Char('/')) && !quoted.contains(QLatin1String(".."))
        && !quoted.contains(QLatin1Char(':'));
}

// Qt, the design system, and Basecamp's modules that are not a shell.
inline bool importAllowed(const QString& what)
{
    if (what.startsWith(QLatin1Char('"'))) return importsBeside(what);
    for (const char* prefix : {"Qt", "Logos.", "Basecamp.Common", "Basecamp.Icons",
                               "Basecamp.Backend", "Basecamp.Installer"})
        if (what.startsWith(QLatin1String(prefix))) return true;
    return false;
}

// A string that points at a shell file: a Loader's source, a component's URL.
inline bool namesShellFile(const QString& text)
{
    for (const char* part : {"Basecamp/Shell", "Basecamp/Legacy", "/Shell/", "/Legacy/", "shells/"})
        if (text.contains(QLatin1String(part))) return true;
    return text.startsWith(QLatin1String("../"));
}

inline int lineOf(const QString& text, qsizetype at)
{
    return int(text.left(at).count(QLatin1Char('\n'))) + 1;
}

// "<file>:<line>: <what>" for each way a file reaches past what it is handed.
inline QStringList crossings(const QString& name, const QString& text, const Page& page)
{
    QStringList found;
    const Scanned scanned = scan(text);
    for (auto it = importLine().globalMatch(scanned.code); it.hasNext();) {
        const auto m = it.next();
        if (!importAllowed(m.captured(1)))
            found << QStringLiteral("%1:%2: imports %3")
                         .arg(name).arg(lineOf(scanned.code, m.capturedStart())).arg(m.captured(1));
    }
    for (const Literal& literal : scanned.strings)
        if (namesShellFile(literal.text))
            found << QStringLiteral("%1:%2: names %3").arg(name).arg(literal.line).arg(literal.text);
    static const QRegularExpression global(QStringLiteral("(?<![.\\w$])(backend|themeManager)\\b"));
    for (auto it = global.globalMatch(scanned.bare); it.hasNext();) {
        const auto m = it.next();
        found << QStringLiteral("%1:%2: reads the global %3")
                     .arg(name).arg(lineOf(scanned.bare, m.capturedStart())).arg(m.captured(1));
    }
    // `f: function…`, `f: x => …`, `property var f: async (a, b) => …`; not a
    // handler (`onX: x => …`). An object literal's member counts too: declare
    // a function instead.
    static const QRegularExpression handsOn(QStringLiteral(
        "(?<![\\w$.])(?!on[A-Z])([A-Za-z_$][\\w$]*)\\s*:\\s*(?:async\\s+)?"
        "(?:function\\b|\\([^()]*\\)\\s*=>|[A-Za-z_$][\\w$]*\\s*=>)"));
    for (auto it = handsOn.globalMatch(scanned.bare); it.hasNext();) {
        const auto m = it.next();
        found << QStringLiteral("%1:%2: binds %3 to a function")
                     .arg(name).arg(lineOf(scanned.bare, m.capturedStart())).arg(m.captured(1));
    }
    const QString held = page.held.join(QLatin1Char('|'));
    if (QFileInfo(name).fileName() == page.name + QLatin1String(".qml")) {
        // What the page holds leaves it only bound whole to a property
        // (`api: root.settings`); a Connections' target stays.
        const QRegularExpression whole(QStringLiteral(
            "(?<![\\w$.])(?!target\\b)([A-Za-z_$][\\w$]*)\\s*:\\s*(?:root\\.)?(%1)"
            "[ \\t]*(?=$|[;}])").arg(held), QRegularExpression::MultilineOption);
        for (auto it = whole.globalMatch(scanned.bare); it.hasNext();) {
            const auto m = it.next();
            found << QStringLiteral("%1:%2: hands %3 down as %4")
                         .arg(name).arg(lineOf(scanned.bare, m.capturedStart()))
                         .arg(m.captured(2), m.captured(1));
        }
    } else {
        const QRegularExpression reads(QStringLiteral("(?<![\\w$.])root\\.(%1)\\b").arg(held));
        for (auto it = reads.globalMatch(scanned.bare); it.hasNext();) {
            const auto m = it.next();
            found << QStringLiteral("%1:%2: reads root.%3, which only %4 holds")
                         .arg(name).arg(lineOf(scanned.bare, m.capturedStart()))
                         .arg(m.captured(1), page.name);
        }
    }
    return found;
}


// Fails the running test unless every QML and JavaScript file under `dir`
// keeps to the boundary, and `page` is among them.
inline void check(const QString& dir, const Page& page)
{
    const QDir root(dir);
    QStringList names;
    QStringList found;
    QDirIterator it(root.path(), {QStringLiteral("*.qml"), QStringLiteral("*.js")}, QDir::Files,
                    QDirIterator::Subdirectories);
    while (it.hasNext()) {
        const QString path = it.next();
        const QString name = root.relativeFilePath(path);
        names << name;
        QFile file(path);
        QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
        found << crossings(name, QString::fromUtf8(file.readAll()), page);
    }
    QVERIFY2(names.contains(page.name + QLatin1String(".qml")), qPrintable(root.absolutePath()));
    QVERIFY2(found.isEmpty(), qPrintable(found.join(QLatin1Char('\n'))));
}

} // namespace boundary_check

// Settings' screens (src/Basecamp/Settings) reach Basecamp's state only through
// what SettingsPage is handed: Settings' part of Basecamp's API and the theme
// manager. None of them imports the shell, names a shell file, or reads the
// global `backend` or `themeManager`, so each shell can place the page, and a
// test can run it with no shell at all (tests/qml/tst_SettingsPage.qml). Only
// SettingsPage holds those two, and neither they nor a function are handed
// down: a view takes data, emits what it wants and is answered through its
// show/report functions, so each one is tested alone.

#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QTest>

namespace {

const QString kSettingsDir = QStringLiteral(BASECAMP_SRC_DIR "/../src/Basecamp/Settings");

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

Scanned scan(const QString& text)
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

// Qt, the design system, and Basecamp's modules that are not a shell.
bool importAllowed(const QString& what)
{
    if (what.startsWith(QLatin1Char('"')))
        return !what.contains(QLatin1Char('/')) && !what.contains(QLatin1String(".."))
            && !what.contains(QLatin1Char(':'));
    for (const char* prefix : {"Qt", "Logos.", "Basecamp.Common", "Basecamp.Icons",
                               "Basecamp.Backend", "Basecamp.Installer"})
        if (what.startsWith(QLatin1String(prefix))) return true;
    return false;
}

// A string that points at a shell file: a Loader's source, a component's URL.
bool namesShellFile(const QString& text)
{
    for (const char* part : {"Basecamp/Shell", "Basecamp/Sidebar", "/Shell/", "/Sidebar/"})
        if (text.contains(QLatin1String(part))) return true;
    return text.startsWith(QLatin1String("../"));
}

int lineOf(const QString& text, qsizetype at)
{
    return int(text.left(at).count(QLatin1Char('\n'))) + 1;
}

// "<file>:<line>: <what>" for each way a file reaches past what it is handed.
QStringList crossings(const QString& name, const QString& text)
{
    QStringList found;
    const Scanned scanned = scan(text);
    // QML's `import` and a JavaScript file's `.import`.
    static const QRegularExpression import(QStringLiteral("^[ \\t]*\\.?import[ \\t]+(\"[^\"\\n]*\"|\\S+)"),
                                           QRegularExpression::MultilineOption);
    for (auto it = import.globalMatch(scanned.code); it.hasNext();) {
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
    if (QFileInfo(name).fileName() == QLatin1String("SettingsPage.qml")) {
        // The service and the theme manager leave the page only bound whole
        // to a property (`api: root.settings`); a Connections' target stays.
        static const QRegularExpression whole(QStringLiteral(
            "(?<![\\w$.])(?!target\\b)([A-Za-z_$][\\w$]*)\\s*:\\s*(?:root\\.)?(settings|themes)"
            "[ \\t]*(?=$|[;}])"), QRegularExpression::MultilineOption);
        for (auto it = whole.globalMatch(scanned.bare); it.hasNext();) {
            const auto m = it.next();
            found << QStringLiteral("%1:%2: hands %3 down as %4")
                         .arg(name).arg(lineOf(scanned.bare, m.capturedStart()))
                         .arg(m.captured(2), m.captured(1));
        }
    } else {
        static const QRegularExpression held(QStringLiteral("(?<![\\w$.])root\\.(settings|themes)\\b"));
        for (auto it = held.globalMatch(scanned.bare); it.hasNext();) {
            const auto m = it.next();
            found << QStringLiteral("%1:%2: reads root.%3, which only SettingsPage holds")
                         .arg(name).arg(lineOf(scanned.bare, m.capturedStart())).arg(m.captured(1));
        }
    }
    return found;
}

} // namespace

class SettingsBoundaryTest : public QObject {
    Q_OBJECT

private slots:
    void settingsReachesOnlyWhatItIsHanded()
    {
        const QDir dir(kSettingsDir);
        QStringList names;
        QStringList found;
        QDirIterator it(dir.path(), {QStringLiteral("*.qml"), QStringLiteral("*.js")}, QDir::Files,
                        QDirIterator::Subdirectories);
        while (it.hasNext()) {
            const QString path = it.next();
            const QString name = dir.relativeFilePath(path);
            names << name;
            QFile file(path);
            QVERIFY2(file.open(QIODevice::ReadOnly), qPrintable(path));
            found << crossings(name, QString::fromUtf8(file.readAll()));
        }
        QVERIFY2(names.contains(QStringLiteral("SettingsPage.qml")), qPrintable(dir.absolutePath()));
        QVERIFY2(found.isEmpty(), qPrintable(found.join(QLatin1Char('\n'))));
    }

    // The check itself: it finds each way out, and not a comment or a string.
    void theCheckFindsEachWayOut()
    {
        const QString bad = QStringLiteral(
            "import QtQuick\n"
            "\n"
            "import Basecamp.Shell\n"
            "import \"../Shell\"\n"
            "Item {\n"
            "    property var api: typeof backend !== \"undefined\" ? backend : null\n"
            "    function pick(id) { themeManager.select(id) }\n"
            "    property string home: \"https://logos.co\"; property var b: backend\n"
            "    Loader { source: \"qrc:/qt/qml/Basecamp/Shell/ContentViews.qml\" }\n"
            "    property var installedFrom: function(did) { return [] }\n"
            "    View { pick: id => root.pick(id); call: (a, b) => go(a, b); onPicked: id => pick(id) }\n"
            "    property var apps: root.settings.apps; property var t: root.themes\n"
            "    property var later: async (a,\n"
            "        b) => a\n"
            "}\n");
        QCOMPARE(crossings(QStringLiteral("Bad.qml"), bad),
                 (QStringList{"Bad.qml:3: imports Basecamp.Shell", "Bad.qml:4: imports \"../Shell\"",
                              "Bad.qml:4: names ../Shell",
                              "Bad.qml:9: names qrc:/qt/qml/Basecamp/Shell/ContentViews.qml",
                              "Bad.qml:6: reads the global backend", "Bad.qml:6: reads the global backend",
                              "Bad.qml:7: reads the global themeManager",
                              "Bad.qml:8: reads the global backend",
                              "Bad.qml:10: binds installedFrom to a function", "Bad.qml:11: binds pick to a function",
                              "Bad.qml:11: binds call to a function", "Bad.qml:13: binds later to a function",
                              "Bad.qml:12: reads root.settings, which only SettingsPage holds",
                              "Bad.qml:12: reads root.themes, which only SettingsPage holds"}));

        const QString page = QStringLiteral(
            "import QtQuick\n"
            "Item {\n"
            "    Connections { target: root.settings }\n"
            "    SettingsView { moduleInterface: root.settings; repositories: root.settings.repositories\n"
            "        api: themes }\n"
            "}\n");
        QCOMPARE(crossings(QStringLiteral("SettingsPage.qml"), page),
                 (QStringList{"SettingsPage.qml:4: hands settings down as moduleInterface",
                              "SettingsPage.qml:5: hands themes down as api"}));

        const QString badJs = QStringLiteral(".pragma library\n.import \"../Shell/Words.js\" as Words\n");
        QCOMPARE(crossings(QStringLiteral("rows/Bad.js"), badJs),
                 (QStringList{"rows/Bad.js:2: imports \"../Shell/Words.js\"",
                              "rows/Bad.js:2: names ../Shell/Words.js"}));

        const QString good = QStringLiteral(
            "import QtQuick\n"
            "import Logos.Controls\n"
            "import \"Rows.js\" as Rows\n"
            "// backend.settings in Basecamp\n"
            "/* themeManager\n   too */\n"
            "Item {\n"
            "    property string label: \"backend\"\n"
            "    property string quoted: 'a \\' themeManager'\n"
            "    property var x: root.data.backend\n"
            "    property var isBackend: false\n"
            "    Button { onClicked: x => go(x); onPressed: function() {}; text: \"f: x => x\" }\n"
            "    function go(x) { return { key: x, other: y ? a : b } }\n"
            "}\n");
        QCOMPARE(crossings(QStringLiteral("Good.qml"), good), QStringList());
    }
};

QTEST_GUILESS_MAIN(SettingsBoundaryTest)
#include "settings_boundary_test.moc"

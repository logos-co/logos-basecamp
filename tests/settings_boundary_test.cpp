// Settings' screens (shell-common/Basecamp/Settings) reach Basecamp's state
// only through what SettingsPage is handed: Settings' part of Basecamp's API
// and the theme manager. None of them imports the shell, names a shell file, or reads the
// global `backend` or `themeManager`, so each shell can place the page, and a
// test can run it with no shell at all (tests/qml/tst_SettingsPage.qml). Only
// SettingsPage holds those two, and neither they nor a function are handed
// down: a view takes data, emits what it wants and is answered through its
// show/report functions, so each one is tested alone.

#include "boundary_check.h"

using boundary_check::crossings;

namespace {

const boundary_check::Page kPage{QStringLiteral("SettingsPage"),
                                 {QStringLiteral("settings"), QStringLiteral("themes")}};

} // namespace

class SettingsBoundaryTest : public QObject {
    Q_OBJECT

private slots:
    void settingsReachesOnlyWhatItIsHanded()
    {
        boundary_check::check(QStringLiteral(BASECAMP_SRC_DIR "/../shell-common/Basecamp/Settings"), kPage);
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
        QCOMPARE(crossings(QStringLiteral("Bad.qml"), bad, kPage),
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
        QCOMPARE(crossings(QStringLiteral("SettingsPage.qml"), page, kPage),
                 (QStringList{"SettingsPage.qml:4: hands settings down as moduleInterface",
                              "SettingsPage.qml:5: hands themes down as api"}));

        const QString badJs = QStringLiteral(".pragma library\n.import \"../Shell/Words.js\" as Words\n");
        QCOMPARE(crossings(QStringLiteral("rows/Bad.js"), badJs, kPage),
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
        QCOMPARE(crossings(QStringLiteral("Good.qml"), good, kPage), QStringList());
    }
};

QTEST_GUILESS_MAIN(SettingsBoundaryTest)
#include "settings_boundary_test.moc"

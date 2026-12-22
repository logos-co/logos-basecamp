// Home's screens (shell-common/Basecamp/Home) reach Basecamp's state only
// through what WelcomePage is handed: Home's part of Basecamp's API
// (HomeService). None of them imports the shell, names a shell file, or reads
// the global `backend`, so each shell can place the page (Legacy's
// WelcomeTab.qml), and a test
// can run it with no shell at all (tests/qml/tst_WelcomePage.qml). Only
// WelcomePage holds the service, and never hands it down (boundary_check.h).

#include "boundary_check.h"

using boundary_check::crossings;

namespace {

const boundary_check::Page kPage{QStringLiteral("WelcomePage"), {QStringLiteral("home")}};

} // namespace

class HomeBoundaryTest : public QObject {
    Q_OBJECT

private slots:
    void homeReachesOnlyWhatItIsHanded()
    {
        boundary_check::check(QStringLiteral(BASECAMP_SRC_DIR "/../shell-common/Basecamp/Home"), kPage);
    }

    // What the Welcome page used to do, each found.
    void theCheckFindsTheOldWays()
    {
        const QString page = QStringLiteral(
            "import QtQuick\n"
            "import Basecamp.Shell\n"
            "Item {\n"
            "    property var apps: typeof backend !== \"undefined\" ? backend.appsModel : null\n"
            "    Tile { api: root.home }\n"
            "}\n");
        QCOMPARE(crossings(QStringLiteral("WelcomePage.qml"), page, kPage),
                 (QStringList{"WelcomePage.qml:2: imports Basecamp.Shell",
                              "WelcomePage.qml:4: reads the global backend",
                              "WelcomePage.qml:4: reads the global backend",
                              "WelcomePage.qml:5: hands home down as api"}));

        const QString tile = QStringLiteral(
            "import QtQuick\n"
            "Item { onClicked: root.home.openApp(name, \"\") }\n");
        QCOMPARE(crossings(QStringLiteral("AppGridDelegate.qml"), tile, kPage),
                 QStringList{"AppGridDelegate.qml:2: reads root.home, which only WelcomePage holds"});

        const QString good = QStringLiteral(
            "import QtQuick\n"
            "import Basecamp.Backend 1.0\n"
            "Item {\n"
            "    required property var home\n"
            "    property var results: searching ? root.home.search(query, \"app\") : null\n"
            "    Row { onActivated: (name, repo) => root.home.openApp(name, repo) }\n"
            "}\n");
        QCOMPARE(crossings(QStringLiteral("WelcomePage.qml"), good, kPage), QStringList());
    }
};

QTEST_GUILESS_MAIN(HomeBoundaryTest)
#include "home_boundary_test.moc"

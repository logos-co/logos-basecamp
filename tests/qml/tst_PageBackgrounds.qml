import QtQuick
import QtTest

import Logos.Theme

// Directory imports: see tst_IntentInstallDialog.qml.
import "../../src/Basecamp/Settings"
import "../../src/Basecamp/Shell"
import "../../src/Basecamp/Sidebar"

// S2.5: each page of the shell paints the theme's background gradient where it
// has one (fixtures/themes/test.gradient), and the flat colour where it hasn't.
// The C++ chrome around them, and each view's place in the window, are
// workspace_area_test's and view_placement_test's.
TestCase {
    id: testCase
    name: "PageBackgrounds"
    visible: true
    when: windowShown
    width: 900
    height: 700

    property var backend: QtObject {
        property var launcherApps: []
        property int currentActiveSectionIndex: 0
        property var sectionApps: ({})
        property var availableSections: null
        property var loadingModules: []
        property var stoppedApps: []
        property string currentVisibleApp: ""
        property string buildVersion: ""
        property bool devHost: false
        property bool isMockBackend: false
        property bool isPortableBuild: false
        property bool isDevPortableBuild: false
        property var recentlyClosedApps: []
        property var appsModel: null
        property bool appsLoading: false
        property bool packageCatalog: false
        function requestCatalog() {}
        property int storageState: 0
        property string storageError: ""
    }

    Component { id: sidebarComp; SidebarPanel {} }
    Component { id: welcomeComp; WelcomePage {} }
    Component { id: settingsComp; SettingsView {} }
    Component { id: onboardingComp; OnboardingShell {} }
    Component { id: stoppedComp; AppStoppedPanel { appId: "some_app"; appName: "Some App" } }

    function init() {
        failOnWarning(/ReferenceError|TypeError/)
        themeManager.select("dark")
    }
    function cleanupTestCase() { themeManager.select("dark") }

    function test_page_data() {
        return [
            { tag: "sidebar", comp: sidebarComp, surface: "sidebar.page" },
            { tag: "welcome", comp: welcomeComp, surface: "welcomePage.page" },
            { tag: "settings", comp: settingsComp, surface: "" },
            { tag: "onboarding", comp: onboardingComp, surface: "onboarding.page" },
            { tag: "app stopped", comp: stoppedComp, surface: "appStopped.root" },
        ]
    }

    function test_page(data) {
        const view = createTemporaryObject(data.comp, testCase, { width: 900, height: 700 })
        verify(view)
        const page = data.surface === "" || view.objectName === data.surface
            ? view : findChild(view, data.surface)
        verify(page, data.surface)
        compare(page.slot, "background")
        compare(page.width, view.width)
        compare(page.height, view.height)

        verify(!page.hasGradient, "flat under Dark")
        verify(Qt.colorEqual(page.fillItem.color, Theme.palette.background))

        verify(themeManager.select("test.gradient"))
        verify(page.hasGradient, "paints the theme's gradient")
        verify(Theme._backgroundPages > 0, "counted as a page, for the page bars that follow it")
    }

    // The sidebar's page is round its card, under it.
    function test_sidebar_card_is_over_its_page() {
        const sidebar = createTemporaryObject(sidebarComp, testCase, { width: 80, height: 700 })
        verify(sidebar)
        const page = findChild(sidebar, "sidebar.page")
        verify(page.z < sidebar.background.z, "page under the card")
        verify(sidebar.background.visible)
    }
}

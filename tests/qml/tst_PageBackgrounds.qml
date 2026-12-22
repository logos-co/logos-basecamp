import QtQuick
import QtTest
import QtQuick.Window

import Logos.Theme

// Directory imports: see tst_IntentInstallDialog.qml.
import "../../src/Basecamp/Home"
import "../../src/Basecamp/Settings"
import "../../src/Basecamp/Shell"
import "../../src/Basecamp/Sidebar"

// S2.5: each page of the shell paints the theme's background gradient where it
// has one (fixtures/themes/test.gradient), and the flat colour where it hasn't.
// S2.7: the shell's own pages show the theme's picture they are handed, over
// the window, uncached; onboarding doesn't. The C++ chrome around them, and
// each view's place in the window, are workspace_area_test's,
// shell_picture_test's and view_placement_test's.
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
        property int storageState: 0
        property string storageError: ""
    }

    // Basecamp's frame service, which the sidebar reads: nothing open.
    property var frame: QtObject {
        property var launcherApps: []
        property string front: ""
        property string section: "workspace"
        property var sections: ["workspace", "app_manager", "package_manager", "settings"]
        property var loadingApps: []
        property var stoppedApps: []
        property var build: ({ version: "", kind: "dev", standalone: false, mocked: false })
        function sectionApp(section) { return "" }
    }

    Component { id: sidebarComp; SidebarPanel {} }
    // Home's service, with no catalogue: the page's background and picture alone.
    property var home: QtObject {
        property bool catalogAvailable: false
        property bool catalogLoading: false
        property var recentlyClosedApps: []
        function search(query, kind) { return null }
        function refreshCatalog() { return false }
    }

    Component { id: welcomeComp; WelcomePage { home: testCase.home } }
    Component { id: settingsComp; SettingsView {} }
    Component { id: onboardingComp; OnboardingShell {} }
    Component { id: stoppedComp; AppStoppedPanel { appId: "some_app"; appName: "Some App" } }

    function init() {
        failOnWarning(/ReferenceError|TypeError/)
        themeManager.select("dark")
    }
    function cleanupTestCase() {
        themeManager.select("dark")
        themeManager.remove("test.picture")
        Theme.windowOffset = Qt.point(0, 0)
        Theme.windowSize = Qt.size(0, 0)
    }

    function installPicture() {
        const r = themeManager.install(Qt.resolvedUrl("fixtures/install/picture.theme.json"), "test.picture")
        verify(r.ok, r.errors.join("; "))
        verify(themeManager.select("test.picture"))
        verify(themeManager.picture.toString().startsWith("image://logos-theme/test.picture/"))
    }

    function test_picture_data() {
        return [
            { tag: "sidebar", comp: sidebarComp, surface: "sidebar.page" },
            { tag: "welcome", comp: welcomeComp, surface: "welcomePage.page" },
            { tag: "settings", comp: settingsComp, surface: "" },
            { tag: "app stopped", comp: stoppedComp, surface: "appStopped.root" },
        ]
    }

    // Over the whole window, as the gradient: from where the view sits in it.
    function test_picture(data) {
        installPicture()
        Theme.windowOffset = Qt.point(120, 40)
        Theme.windowSize = Qt.size(1200, 800)
        const view = createTemporaryObject(data.comp, testCase, { width: 900, height: 700 })
        verify(view)
        const page = data.surface === "" || view.objectName === data.surface
            ? view : findChild(view, data.surface)
        verify("pictureItem" in page, "a LogosSurface")
        compare(page.pictureItem, null, "nothing until handed one")

        view.picture = themeManager.picture
        compare(page.picture, themeManager.picture)
        tryCompare(page.pictureItem, "status", Image.Ready)
        verify(page.pictureItem.parent.visible)
        verify(page.pictureItem.parent.clip, "cut to the page")
        compare(page.pictureItem.cache, false, "Qt's image cache would hand it to apps' engines")
        compare(page.pictureItem.fillMode, Image.PreserveAspectCrop)
        compare(page.pictureItem.x, -120)
        compare(page.pictureItem.y, -40)
        compare(page.pictureItem.width, 1200)
        compare(page.pictureItem.height, 800)

        view.picture = ""
        compare(page.pictureItem, null, "gone with the theme's picture")
        Theme.windowOffset = Qt.point(0, 0)
        Theme.windowSize = Qt.size(0, 0)
    }

    // Read at the screen's pixels, as the chrome reads it (ShellPicture):
    // for the provider's URL Qt multiplies the screen's size by the ratio.
    function test_picture_is_read_at_the_screens_size() {
        installPicture()
        const view = createTemporaryObject(stoppedComp, testCase, { width: 400, height: 300 })
        view.picture = themeManager.picture
        tryCompare(view.pictureItem, "status", Image.Ready)
        compare(view.pictureItem.sourceSize, Qt.size(Screen.width, Screen.height))
    }

    // Onboarding covers the window before any theme is picked: the shell
    // never hands it the picture (ShellCore), and it takes none itself.
    function test_onboarding_has_no_picture() {
        const view = createTemporaryObject(onboardingComp, testCase, { width: 900, height: 700 })
        verify(view)
        compare(view.picture.toString(), "")
        compare(view.pictureItem, null)
    }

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

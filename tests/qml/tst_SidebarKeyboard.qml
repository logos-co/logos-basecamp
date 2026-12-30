import QtQuick
import QtTest

import "../../src/Basecamp/Sidebar"

// Without a mouse a person sees in the sidebar where the keyboard is [G1484]. A click shows nothing new.
TestCase {
    id: root
    name: "SidebarKeyboard"
    when: windowShown
    width: 80
    height: 600

    Component { id: app; SidebarAppDelegate { width: 60; appName: "wallet"; text: "Wallet" } }
    Component { id: section; SidebarCircleButton { text: "App Manager" } }
    Component { id: workspace; SidebarIconButton { width: 60; text: "Workspace" } }
    Component { id: panel; SidebarPanel { width: 80; height: 600 } }

    readonly property Item page: Window.window ? Window.window.contentItem : null   // a TestCase shows nothing of its own

    // As the shell gives it to its pages, with more apps than the list has room for.
    readonly property QtObject backend: QtObject {
        property int currentActiveSectionIndex: 0
        property string currentVisibleApp: ""
        property string buildVersion: ""
        property bool isPortableBuild: true
        property bool devHost: false
        property bool isMockBackend: false
        property var loadingModules: []
        property var stoppedApps: []
        property var waitingApps: []
        property var sections: []
        property var launcherApps: Array.from({length: 20}, (_, i) => ({name: "app" + i, displayName: "App " + i, isLoaded: i < 2}))
    }

    function test_theMark_data() {
        return [{tag: "app", component: app}, {tag: "section", component: section}, {tag: "workspace", component: workspace}]
    }
    function test_theMark(data) {
        const item = createTemporaryObject(data.component, page)
        const mark = findChild(item, "sidebar.marker.keyboard")
        verify(mark)
        verify(!mark.visible)
        mouseClick(item)
        item.forceActiveFocus(Qt.MouseFocusReason)
        verify(!mark.visible)
        item.focus = false
        item.forceActiveFocus(Qt.TabFocusReason)
        verify(mark.visible)
        verify(mark.width > 0 && mark.height > 0)
    }

    function test_theListShowsTheAppThatTabGoesTo() {
        const sidebar = createTemporaryObject(panel, page)
        const last = findChild(sidebar, "sidebar.app.app19")
        verify(last)
        const list = last.parent.parent.parent   // the column, the content, the Flickable
        const shown = item => {
            const top = item.mapToItem(list, 0, 0).y
            return top >= -0.5 && top + item.height <= list.height + 0.5
        }
        verify(!shown(last))
        last.forceActiveFocus(Qt.TabFocusReason)
        tryVerify(() => shown(last))
        const first = findChild(sidebar, "sidebar.app.app0")
        first.forceActiveFocus(Qt.BacktabFocusReason)
        tryVerify(() => shown(first))
    }
}

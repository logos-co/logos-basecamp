import QtQuick
import QtTest

import "../../src/Basecamp/Sidebar"

// An app that waits for the person's answer has a mark in the sidebar [G1483], open or not, and says so in its tooltip.
TestCase {
    id: root
    name: "SidebarWaiting"
    when: windowShown
    width: 80
    height: 200

    Component { id: app; SidebarAppDelegate { width: 60; appName: "wallet"; text: "Wallet" } }
    Component { id: section; SidebarCircleButton { text: "App Manager" } }

    readonly property Item page: Window.window ? Window.window.contentItem : null   // a TestCase shows nothing of its own

    function test_theMark_data() {
        return [{tag: "open app", component: app, more: {loaded: true}, name: "Wallet"},
                {tag: "app that is not open", component: app, more: {loaded: false}, name: "Wallet"},
                {tag: "section", component: section, more: {hoverEnabled: true}, name: "App Manager"}]
    }
    function test_theMark(data) {
        const item = createTemporaryObject(data.component, page, data.more)
        const mark = findChild(item, "sidebar.marker.waiting")
        verify(mark)
        verify(!mark.visible)
        let said = ""
        item.tooltipRequested.connect((text, y) => said = text)
        mouseMove(item, item.width / 2, item.height / 2)
        tryCompare(item, "hovered", true)
        compare(said, data.name)

        mouseMove(page, 79, 199)
        tryCompare(item, "hovered", false)
        item.waiting = true
        verify(mark.visible)
        mouseMove(item, item.width / 2, item.height / 2)
        tryCompare(item, "hovered", true)
        compare(said, "\"" + data.name + "\" waits for your answer")
    }

    // The other mark has the other corner.
    function test_besideTheOtherMark() {
        const item = createTemporaryObject(app, page, {loaded: true, stopped: true, waiting: true})
        const waits = findChild(item, "sidebar.marker.waiting"), stopped = findChild(item, "sidebar.marker.stopped")
        verify(waits.visible && stopped.visible)
        verify(waits.x + waits.width < stopped.x)
    }
}

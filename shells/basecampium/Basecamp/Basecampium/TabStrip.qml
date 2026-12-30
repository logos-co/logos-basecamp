pragma ComponentBehavior: Bound

import QtQuick
import Logos.Controls
import Logos.Theme

// Basecampium's tab bar: the New tab (Basecamp's home), a tab for each open
// app, and one for a section without an app open while it shows: Settings, or
// one whose app is on its way. The tab of what shows is marked; a click or an
// arrow key asks Basecamp to show another. It reads and asks Basecamp's frame
// service (`frame`) and nothing else.
LogosSurface {
    id: root
    objectName: "basecampium.tabStrip"

    // The key of the tab of what shows, set by the frame: "" for the New tab,
    // an app's name, or "section:<name>".
    property string shown: ""
    // The New tab was clicked: the frame shows it.
    signal newTabClicked()

    slot: "background"
    color: Theme.palette.background
    implicitHeight: d.systemTitleBarPadding + bar.implicitHeight
    // `picture`, the theme's, is set by the shell (ShellPicture).

    QtObject {
        id: d

        // macOS's window buttons lie over the window's top left: room for
        // them above the tabs, as Legacy's sidebar leaves.
        readonly property int systemTitleBarPadding: Qt.platform.os === "osx" ? 30 : 0

        readonly property int shownIndex: {
            const tabs = bar.contentChildren
            for (let i = 0; i < tabs.length; ++i) {
                if (tabs[i].key === root.shown)
                    return i
            }
            return -1
        }

        readonly property var sectionNames: ({
            settings: qsTr("Settings"),
            app_manager: qsTr("App Manager"),
            package_manager: qsTr("Package Manager")
        })

        function show(name, section) {
            if (section === "workspace") {
                // The app first, or the one behind Settings shows a moment.
                frame.bringToFront(name)
                frame.go("workspace")
            } else {
                frame.go(section)
            }
        }
    }

    LogosTabBar {
        id: bar
        objectName: "basecampium.tabBar"
        // As wide as its tabs, from the left; past the strip it scrolls.
        x: Theme.spacing.small
        width: Math.min(contentWidth + leftPadding + rightPadding, root.width - 2 * Theme.spacing.small)
        anchors.bottom: parent.bottom
        currentIndex: d.shownIndex

        // Left and Right click the tab beside. Qt's view would only move the
        // mark, with Alt or Ctrl held too.
        Binding {
            target: bar.contentItem
            property: "keyNavigationEnabled"
            value: false
        }
        Keys.onPressed: event => {
            const step = event.key === Qt.Key_Left ? -1 : event.key === Qt.Key_Right ? 1 : 0
            // On macOS the arrows are keypad keys.
            if (step === 0 || (event.modifiers & ~Qt.KeypadModifier))
                return
            const tab = bar.itemAt(bar.currentIndex + step)
            if (tab)
                tab.clicked()
            event.accepted = true
        }

        LogosTabButton {
            readonly property string key: ""
            objectName: "basecampium.newTab"
            text: qsTr("New tab")
            onClicked: root.newTabClicked()
        }

        Repeater {
            model: frame.apps

            LogosTabButton {
                required property string name
                required property string title
                required property string section
                readonly property string key: name
                objectName: "basecampium.tab." + name
                text: title
                onClicked: d.show(name, section)
            }
        }

        Repeater {
            model: root.shown.startsWith("section:") ? [root.shown.slice(8)] : []

            LogosTabButton {
                required property string modelData
                readonly property string key: "section:" + modelData
                objectName: "basecampium.tab." + modelData
                text: d.sectionNames[modelData] ?? modelData
            }
        }
    }
}

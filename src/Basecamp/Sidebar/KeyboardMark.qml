import QtQuick

import Logos.Theme

// Around the place in the sidebar that the keyboard is at. `at` is a button's visualFocus: a click does not show it.
Rectangle {
    property bool at: false

    objectName: "sidebar.marker.keyboard"
    visible: at
    anchors.fill: parent
    anchors.margins: -2 * Theme.size.focusWidth
    color: "transparent"
    border.color: Theme.palette.text
    border.width: Theme.size.focusWidth
}

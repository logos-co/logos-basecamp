import QtQuick
import QtQuick.Layouts
import Logos.Controls
import Logos.Theme

// The test shell's bar: a button for each section Basecamp offers, the one
// shown marked. It reads and asks Basecamp's frame service (`frame`) and
// nothing else.
LogosSurface {
    id: root
    objectName: "testShell.bar"
    slot: "background"
    color: Theme.palette.background
    implicitHeight: row.implicitHeight + 2 * Theme.spacing.small
    // `picture`, the theme's, is set by the shell (ShellPicture).

    // What the bar is painted with: the test switches the theme and reads it.
    readonly property color background: Theme.palette.background

    function title(section) {
        switch (section) {
        case "workspace": return qsTr("Workspace")
        case "app_manager": return qsTr("Applications")
        case "package_manager": return qsTr("Package Manager")
        case "settings": return qsTr("Settings")
        }
        return section
    }

    RowLayout {
        id: row
        anchors.verticalCenter: parent.verticalCenter
        x: Theme.spacing.small
        spacing: Theme.spacing.small

        Repeater {
            model: frame.sections

            LogosButton {
                required property string modelData
                objectName: "testShell." + modelData
                text: root.title(modelData)
                variant: frame.section === modelData ? LogosButton.Variant.Primary
                                                     : LogosButton.Variant.Secondary
                onClicked: frame.go(modelData)
            }
        }
    }
}

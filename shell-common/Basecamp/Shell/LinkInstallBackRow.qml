import QtQuick
import QtQuick.Layouts
import Logos.Controls
import Logos.Icons
import Logos.Theme

// Back to the link dialog's list, on top of its details pages.
RowLayout {
    id: root

    signal back

    spacing: Theme.spacing.tiny

    LogosIconButton {
        objectName: "linkInstallBack"
        flat: true
        contentItem: Item {
            LogosIcon {
                anchors.centerIn: parent
                width: Theme.size.iconMedium
                height: Theme.size.iconMedium
                source: LogosIcons.back
                brightness: 1.0
                color: Theme.palette.textSecondary
            }
        }
        Accessible.name: qsTr("Back")
        onClicked: root.back()
    }
    LogosText {
        Layout.fillWidth: true
        text: qsTr("Back")
        font.pixelSize: Theme.typography.secondaryText
        color: Theme.palette.textSecondary

        TapHandler {
            onTapped: root.back()
        }
    }
}

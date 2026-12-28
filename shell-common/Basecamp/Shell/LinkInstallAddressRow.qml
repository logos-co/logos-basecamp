import QtQuick
import QtQuick.Layouts
import Logos.Controls
import Logos.Theme

// A repository's address, whole, with a copy button: the one thing a person can
// check elsewhere.
ColumnLayout {
    id: root

    property string url: ""

    spacing: Theme.spacing.tiny

    LogosText {
        Layout.fillWidth: true
        text: qsTr("Repository address")
        font.pixelSize: Theme.typography.secondaryText
        font.weight: Theme.typography.weightBold
        color: Theme.palette.textSecondary
    }
    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.small

        LogosSelectableText {
            objectName: "linkInstallDetailsUrl"
            Layout.fillWidth: true
            text: root.url
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.text
            wrapMode: TextEdit.WrapAnywhere
        }
        LogosCopyButton {
            objectName: "linkInstallDetailsCopy"
            Layout.alignment: Qt.AlignTop
            value: root.url
            size: Theme.touch ? Theme.size.touchTarget : Theme.controls.copyButton.size
        }
    }
}

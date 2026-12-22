import QtQuick

import Logos.Controls

// Asked before an added theme is removed, saying what Basecamp shows after.
LogosWarningDialog {
    id: root
    objectName: "removeThemeDialog"

    property string themeName: ""
    // The theme Basecamp goes back to when this one is being tried, else "".
    property string backTo: ""
    // It is the theme in use, so Basecamp switches to Dark.
    property bool switchesToDark: false

    signal removeRequested()

    preferredWidth: 420
    title: qsTr("Remove “%1”?").arg(themeName)
    message: backTo.length > 0
             ? qsTr("You're trying it, so Basecamp goes back to “%1”. You can add it again from its file.").arg(backTo)
             : switchesToDark
             ? qsTr("It's the theme in use, so Basecamp switches back to Dark. You can add it again from its file.")
             : qsTr("You can add it again from its file.")

    leftActions: [
        LogosButton {
            objectName: "removeThemeDialog.cancel"
            text: qsTr("Cancel")
            onClicked: root.close()
        }
    ]
    rightActions: [
        LogosButton {
            objectName: "removeThemeDialog.confirm"
            text: qsTr("Remove")
            variant: LogosButton.Variant.Primary
            onClicked: {
                root.removeRequested()
                root.close()
            }
        }
    ]
}

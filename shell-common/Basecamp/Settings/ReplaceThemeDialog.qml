import QtQuick

import Logos.Controls

// Asked before a theme file takes the place of an installed theme with the
// same id.
LogosWarningDialog {
    id: root
    objectName: "replaceThemeDialog"

    // The installed theme's name, and the new one's name and author.
    property string replacing: ""
    property string themeName: ""
    property string author: ""

    signal replaceRequested()

    preferredWidth: 420
    title: qsTr("Replace “%1”?").arg(replacing)
    message: d.fill(qsTr("“%1” by %2 is a new version of it: it takes its place. You can add the old one again from its file."),
                    [themeName, author])

    QtObject {
        id: d

        // One pass, unlike chained arg(): a name that reads "%2" stays as it is.
        function fill(template, values) {
            return template.replace(/%([1-9])/g, (match, n) => n <= values.length ? values[n - 1] : match)
        }
    }

    leftActions: [
        LogosButton {
            objectName: "replaceThemeDialog.cancel"
            text: qsTr("Cancel")
            onClicked: root.close()
        }
    ]
    rightActions: [
        LogosButton {
            objectName: "replaceThemeDialog.confirm"
            text: qsTr("Replace")
            variant: LogosButton.Variant.Primary
            onClicked: {
                root.replaceRequested()
                root.close()
            }
        }
    ]
}

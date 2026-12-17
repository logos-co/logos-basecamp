import QtQuick
import QtQuick.Controls

import Logos.Controls

// Settings → Appearance's offer to try a theme, and then the trial, in one
// dialog: "Try it" or "Later", then "Use it", "Not now" or "Remove". The
// trial dims nothing, so Basecamp is seen as the theme shows it, and a press
// outside doesn't end it; Escape is Later or Not now. Its buttons wait while
// it slides in or out. AppearanceView keeps the state; this says it and asks.
LogosDialog {
    id: root
    objectName: "themeTrialDialog"

    // The theme offered, or being tried.
    property string themeName: ""
    // Offered just after it was added (else picked from the list), and what
    // of its file was ignored.
    property bool added: false
    property var warnings: []
    // Being tried: shown, not saved, until used; back to `beforeName` in
    // `secondsLeft` s.
    property bool trying: false
    property string beforeName: ""
    property int secondsLeft: 0

    signal tryRequested()
    signal useRequested()
    signal notNowRequested()
    signal removeRequested()

    preferredWidth: 420
    dim: !trying
    closePolicy: trying ? Popup.CloseOnEscape : Popup.CloseOnEscape | Popup.CloseOnPressOutside

    title: trying ? qsTr("Use “%1”?").arg(themeName)
           : !added ? qsTr("Try “%1”?").arg(themeName)
           : warnings.length > 0 ? qsTr("Added “%1”, but some of it was ignored").arg(themeName)
           : qsTr("Added “%1”").arg(themeName)
    // Warnings quote keys from the file: a dialog's text is plain.
    message: trying ? d.fill(qsTr("Basecamp goes back to “%1” in %2 s."), [beforeName, secondsLeft])
             : (warnings.length > 0 ? warnings.join("\n") + "\n\n" : "")
               + qsTr("Try it to see Basecamp with it, then choose whether to use it.")

    // The keyboard is on Use it.
    onTryingChanged: if (trying) useButton.forceActiveFocus()

    QtObject {
        id: d

        // One pass, unlike chained arg(): a name that reads "%2" stays as it is.
        function fill(template, values) {
            return template.replace(/%([1-9])/g, (match, n) => n <= values.length ? values[n - 1] : match)
        }
    }

    leftActions: [
        LogosButton {
            objectName: "themeTrialDialog.later"
            visible: !root.trying
            enabled: root.opened
            text: qsTr("Later")
            onClicked: root.close()
        },
        LogosButton {
            objectName: "themeTrialDialog.remove"
            visible: root.trying
            enabled: root.opened
            text: qsTr("Remove")
            onClicked: root.removeRequested()
        }
    ]
    rightActions: [
        LogosButton {
            objectName: "themeTrialDialog.try"
            visible: !root.trying
            enabled: root.opened
            text: qsTr("Try it")
            variant: LogosButton.Variant.Primary
            onClicked: root.tryRequested()
        },
        LogosButton {
            objectName: "themeTrialDialog.notNow"
            visible: root.trying
            enabled: root.opened
            text: qsTr("Not now")
            onClicked: root.notNowRequested()
        },
        LogosButton {
            id: useButton
            objectName: "themeTrialDialog.use"
            visible: root.trying
            enabled: root.opened
            text: qsTr("Use it")
            variant: LogosButton.Variant.Primary
            onClicked: root.useRequested()
        }
    ]
}

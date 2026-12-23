pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Layouts
import Logos.Theme

// Settings > Intents (#612): what the intent chooser was told to remember.
// Each choice answers a request without the chooser; Revoke takes one back,
// Revoke all every one, after asking. The rows come from Basecamp, which
// alone holds them: no app sees them.
Item {
    id: root
    objectName: "intentsView"

    // Newest first: [{ intent, requester ("*" for any app), requesterName,
    // provider, providerName, createdAt }].
    property var choices: []
    // The last change to the choices didn't reach the profile.
    property bool saveFailed: false

    // The chooser asks again for this intent when `requester` asks ("*": any app).
    signal revokeRequested(string intent, string requester)
    signal revokeAllRequested()

    QtObject {
        id: d

        readonly property bool empty: root.choices.length === 0
        // How many choices this page last revoked; a save that works forgets it.
        property int revoked: 0

        function revokedLine(n) {
            return n === 1 ? qsTr("Couldn't save. This choice comes back after a restart.")
                           : qsTr("Couldn't save. These %n choices come back after a restart.", "", n)
        }

        // One pass, unlike chained arg(): a name that reads "%2" stays as it is.
        function fill(template, values) {
            return template.replace(/%([1-9])/g, (match, n) => n <= values.length ? values[n - 1] : match)
        }

        function asks(choice) {
            return choice.requester === "*"
                   ? fill(qsTr("When any app asks, %1 answers"), [choice.providerName || choice.provider])
                   : fill(qsTr("When %1 asks, %2 answers"), [choice.requesterName || choice.requester,
                                                            choice.providerName || choice.provider])
        }

        function since(choice) {
            const made = new Date(choice.createdAt || "")
            return isNaN(made.getTime()) ? ""
                   : fill(qsTr("Since %1"), [made.toLocaleDateString(Qt.locale(), "d MMM yyyy")])
        }

        function who(choice) {
            return choice.requester === "*" ? qsTr("when any app asks")
                   : fill(qsTr("when %1 asks"), [choice.requesterName || choice.requester])
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.topMargin: Theme.spacing.large
        anchors.bottomMargin: Theme.spacing.large
        spacing: Theme.spacing.medium

        InspectorPanelHeader {
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacing.large
            Layout.rightMargin: Theme.spacing.large
            Layout.minimumWidth: 0

            title: qsTr("Remembered choices")
            subtitle: qsTr("When an app asks for something another app does, these answer without "
                           + "asking you. Revoke one and Basecamp asks again.")
            showReload: false
            visibleCount: list.count
            totalCount: list.count
        }

        LogosButton {
            objectName: "intents.revokeAll"
            Layout.alignment: Qt.AlignRight
            Layout.rightMargin: Theme.spacing.large
            visible: !d.empty
            text: qsTr("Revoke all")
            onClicked: revokeAllDialog.open()
        }

        LogosStateView {
            objectName: "intents.empty"
            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: d.empty
            title: qsTr("Nothing remembered")
            message: qsTr("When Basecamp asks which app to use, choose one of the “Always” "
                          + "answers and it is listed here.")
        }

        LogosListView {
            id: list
            objectName: "intents.list"

            Layout.fillWidth: true
            Layout.fillHeight: true
            visible: !d.empty
            spacing: 0
            model: root.choices

            // The row only shows; its Revoke is what acts.
            delegate: LogosListRow {
                id: row

                required property var modelData
                required property int index

                objectName: "intents.choice." + modelData.intent + "." + modelData.requester
                width: ListView.view.width
                interactive: false
                title: modelData.intent
                subtitle: d.asks(modelData)
                subtitleWraps: true
                caption: d.since(modelData)
                showSeparator: index < root.choices.length - 1

                accessory: LogosButton {
                    objectName: "intents.revoke." + row.modelData.intent + "." + row.modelData.requester
                    text: qsTr("Revoke")
                    Accessible.name: d.fill(qsTr("Revoke: %1, %2"), [row.modelData.intent, d.who(row.modelData)])
                    onClicked: {
                        d.revoked = 1
                        root.revokeRequested(row.modelData.intent, row.modelData.requester)
                    }
                }
            }
        }

        // A revoke the profile didn't take lasts only until Basecamp quits.
        LogosNotice {
            objectName: "intents.saveFailed"
            Layout.fillWidth: true
            Layout.leftMargin: Theme.spacing.large
            Layout.rightMargin: Theme.spacing.large
            severity: LogosNotice.Error
            message: d.revokedLine(d.revoked)
            shown: root.saveFailed && d.revoked > 0
        }
    }

    onSaveFailedChanged: if (!saveFailed) d.revoked = 0

    LogosWarningDialog {
        id: revokeAllDialog
        objectName: "intents.revokeAllConfirm"

        preferredWidth: 420
        title: qsTr("Revoke every remembered choice?")

        body: LogosText {
            text: qsTr("Basecamp asks again which app to use the next time any app asks for something.")
            color: Theme.palette.textSecondary
            font.pixelSize: Theme.typography.secondaryText
            wrapMode: Text.WordWrap
        }

        leftActions: [
            LogosButton {
                objectName: "intents.revokeAllConfirm.cancel"
                text: qsTr("Cancel")
                onClicked: revokeAllDialog.close()
            }
        ]

        rightActions: [
            LogosButton {
                objectName: "intents.revokeAllConfirm.confirm"
                text: qsTr("Revoke all")
                variant: LogosButton.Variant.Primary
                onClicked: {
                    d.revoked = root.choices.length
                    root.revokeAllRequested()
                    revokeAllDialog.close()
                }
            }
        ]
    }
}

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Logos.Controls
import Logos.Theme
import Basecamp.Installer

import "LinkInstallWords.js" as Words

// An app the link's click installs, as a card (as in IntentChooserDialog): its
// icon (the installed copy's, else the monogram), its name and package, and
// its state as a pill, as Applications says it.
Item {
    id: root

    // One of LinkInstallFlow::progress()'s `items`.
    required property var item
    // Open on the card; one app's is the footer's main button instead.
    property bool showsOpen: true

    signal openRequested

    QtObject {
        id: d

        readonly property bool failed: root.item.state === "failed"
        readonly property bool inFlight: root.item.state === "installing" || root.item.state === "waiting"
        property bool expanded: false

        // App Manager's install badge: queued and in flight in the warning
        // colour.
        readonly property color stateColor: {
            switch (root.item.state) {
            case "waiting":
            case "installing":
                return Theme.palette.warning;
            case "installed":
                return Theme.palette.success;
            case "failed":
                return Theme.palette.error;
            }
            return Theme.palette.textTertiary;
        }
    }

    objectName: "linkInstallItem_" + root.item.name
    implicitHeight: content.implicitHeight + 2 * Theme.spacing.small

    LogosFrame {
        anchors.fill: parent
        padding: 0
    }

    ColumnLayout {
        id: content

        anchors.left: parent.left
        anchors.right: parent.right
        anchors.verticalCenter: parent.verticalCenter
        anchors.margins: Theme.spacing.small
        spacing: Theme.spacing.tiny

        RowLayout {
            Layout.fillWidth: true
            Layout.minimumHeight: Theme.touch ? Theme.size.touchTarget : 0
            spacing: Theme.spacing.small

            // Decoration only (G1): the installed copy's icon, never one the
            // repository names.
            LogosTile {
                objectName: "linkInstallItemIcon_" + root.item.name
                Layout.preferredWidth: Theme.size.controlSmall
                Layout.preferredHeight: Theme.size.controlSmall
                Layout.alignment: Qt.AlignVCenter
                label: root.item.displayName || root.item.name
                source: root.item.iconSource || ""
                tileSize: Theme.size.controlSmall
                interactive: false
                Accessible.ignored: true
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                spacing: 0

                LogosText {
                    Layout.fillWidth: true
                    text: root.item.displayName || root.item.name
                    font.pixelSize: Theme.typography.primaryText
                    color: Theme.palette.text
                    elide: Text.ElideRight
                }
                // One short line; a failure's whole message is behind Details.
                LogosText {
                    objectName: "linkInstallItemState_" + root.item.name
                    Layout.fillWidth: true
                    text: Words.itemLine(root.item)
                    font.pixelSize: Theme.typography.secondaryText
                    color: d.failed ? Theme.palette.error : Theme.palette.textSubtle
                    elide: Text.ElideRight
                }
            }

            LogosBadge {
                id: pill

                objectName: "linkInstallItemPill_" + root.item.name
                Layout.alignment: Qt.AlignVCenter
                // As wide as the widest count of bytes while it installs, so
                // the row doesn't jump as they move.
                Layout.preferredWidth: d.inFlight ? Math.ceil(widest.width) + leftPadding + rightPadding : implicitWidth
                text: Words.itemState(root.item)
                color: d.stateColor
                radius: Theme.spacing.radiusLarge

                TextMetrics {
                    id: widest

                    font: pill.labelItem.font
                    text: Downloads.widestProgressLabel
                }

                LogosProgressBar {
                    objectName: "linkInstallItemProgress_" + root.item.name
                    visible: root.item.state === "installing"
                    anchors.left: parent.left
                    anchors.right: parent.right
                    anchors.bottom: parent.bottom
                    anchors.margins: pill.borderWidth + 1
                    height: 3
                    from: 0
                    to: (root.item.total || 0) > 0 ? root.item.total : 1
                    value: root.item.received || 0
                    indeterminate: !Downloads.transferring(root.item.received || 0, root.item.total || 0)
                    trackColor: "transparent"
                    fillColor: Theme.colors.getColor(Theme.palette.warning, 0.95)
                }
            }

            LogosButton {
                objectName: "linkInstallItemDetails_" + root.item.name
                Layout.alignment: Qt.AlignVCenter
                compact: true
                // A failure always has more to read than its line.
                visible: d.failed && Words.failedDetails(root.item) !== ""
                text: d.expanded ? qsTr("Hide details") : qsTr("Details")
                onClicked: d.expanded = !d.expanded
            }
            LogosButton {
                objectName: "linkInstallItemOpen_" + root.item.name
                Layout.alignment: Qt.AlignVCenter
                compact: true
                visible: root.item.state === "installed" && root.showsOpen
                text: qsTr("Open")
                onClicked: root.openRequested()
            }
        }

        LogosSelectableText {
            objectName: "linkInstallItemError_" + root.item.name
            Layout.fillWidth: true
            visible: d.expanded
            text: d.failed ? Words.failedDetails(root.item) : ""
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.textSecondary
            wrapMode: TextEdit.Wrap
        }
    }
}

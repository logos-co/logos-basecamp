import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Logos.Controls
import Logos.Icons
import Logos.Theme
import Basecamp.Common

import "LinkInstallWords.js" as Words

// An app on the link dialog's list, as a card (as in IntentChooserDialog): its
// tick, its name and package, who signed it, its status, and the way to its
// details. The frame and the row share their corners, and the tick's tint
// stays inside them.
Item {
    id: root

    // A row of LinkInstallFlow::state()'s `apps`.
    required property var app
    property bool ticked: false
    property int minimumRowHeight: Theme.controls.listRow.subtitleHeight

    signal toggled
    signal detailsRequested

    implicitHeight: row.implicitHeight

    LogosFrame {
        anchors.fill: parent
        padding: 0
    }

    LogosItemDelegate {
        id: row

        readonly property string appName: root.app.name
        readonly property bool canCheck: root.app.status === "available"
        readonly property bool hasDetails: root.app.status !== "not_found" && root.app.status !== "not_app"
        readonly property string words: Words.appLine(root.app)
        // A row a click does something with: a tick, or details.
        readonly property bool acts: row.canCheck || row.hasDetails
        // A row's grey words on the design system's hover (palette.hover)
        // fall to about 2:1. While the row is hovered or focused (and not
        // ticked or pressed, which have their own colours) its words are
        // Theme.palette.text (6.7:1); otherwise their own colour.
        readonly property bool lit: !row.pressed && !row.highlighted && (row.hovered || row.visualFocus)

        objectName: "linkInstallApp_" + row.appName
        anchors.fill: parent
        implicitHeight: Math.max(root.minimumRowHeight, rowContent.implicitHeight + row.topPadding + row.bottomPadding)
        radius: Theme.spacing.radiusSmall
        highlighted: row.canCheck && root.ticked
        // One tab stop per row: the row is the checkbox.
        Accessible.role: row.canCheck ? Accessible.CheckBox : Accessible.ListItem
        Accessible.name: root.app.displayName || row.appName
        Accessible.checkable: row.canCheck
        Accessible.checked: row.canCheck && root.ticked
        // A row that does nothing takes no focus and shows no hover.
        Binding on hoverEnabled {
            when: !row.acts
            value: false
        }
        Binding on focusPolicy {
            when: !row.acts
            value: Qt.NoFocus
        }
        Binding on activeFocusOnTab {
            when: !row.acts
            value: false
        }

        onClicked: {
            if (row.canCheck)
                root.toggled();
            else if (row.hasDetails)
                root.detailsRequested();
        }

        contentItem: RowLayout {
            id: rowContent

            spacing: Theme.spacing.small

            // The tick, or, where there is none, the app's icon in its place,
            // so the names line up.
            Item {
                id: slot

                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth: Math.max(check.implicitWidth, Theme.touch ? Theme.size.touchTarget : 0)
                Layout.preferredHeight: Math.max(check.implicitHeight, Theme.touch ? Theme.size.touchTarget : 0)

                LogosCheckbox {
                    id: check

                    objectName: "linkInstallAppCheck_" + row.appName
                    anchors.fill: parent
                    visible: row.canCheck
                    // The row is the tab stop and says its state; this is the
                    // same tick drawn.
                    focusPolicy: Qt.NoFocus
                    Accessible.ignored: true
                    checked: root.ticked
                    onClicked: {
                        root.toggled();
                        check.checked = Qt.binding(() => root.ticked);
                    }
                }

                // Decoration only (G1): the installed copy's icon (the shell
                // sets none from the repository), or the monogram. The name,
                // version and trust line say which app it is.
                LogosTile {
                    objectName: "linkInstallAppIcon_" + row.appName
                    anchors.centerIn: parent
                    visible: !row.canCheck
                    label: root.app.displayName || row.appName
                    source: root.app.iconSource || ""
                    tileSize: Math.min(slot.width, slot.height)
                    interactive: false
                    Accessible.ignored: true
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                Layout.alignment: Qt.AlignVCenter
                spacing: 0

                LogosText {
                    Layout.fillWidth: true
                    text: root.app.displayName || row.appName
                    font.pixelSize: Theme.typography.primaryText
                    color: row.canCheck || row.lit ? Theme.palette.text : Theme.palette.textSecondary
                    elide: Text.ElideRight
                }
                // The package name always: a display name is whatever its
                // author typed.
                LogosText {
                    objectName: "linkInstallAppSubtitle_" + row.appName
                    Layout.fillWidth: true
                    text: [root.app.version || "", row.appName].filter(s => s !== "").join(" · ")
                    font.pixelSize: Theme.typography.secondaryText
                    color: row.lit ? Theme.palette.text : Theme.palette.textSubtle
                    elide: Text.ElideRight
                }
                RowLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny
                    visible: row.words !== ""

                    InstallTrustMark {
                        Layout.alignment: Qt.AlignTop
                        verdict: root.app.trust
                        showsTooltip: false
                    }
                    LogosText {
                        objectName: "linkInstallAppTrust_" + row.appName
                        Layout.fillWidth: true
                        text: row.words
                        font.pixelSize: Theme.typography.secondaryText
                        color: row.lit ? Theme.palette.text : Theme.palette.textSecondary
                        wrapMode: Text.Wrap
                    }
                }
            }

            // A pill, as the install dialog's rows say a package's state
            // (PackageRowDelegate).
            LogosBadge {
                objectName: "linkInstallAppStatus_" + row.appName
                Layout.alignment: Qt.AlignVCenter
                visible: !row.canCheck
                text: Words.status(root.app.status)
                color: Words.statusIsProblem(root.app.status) ? Theme.palette.error : Theme.palette.textTertiary
                radius: Theme.spacing.radiusLarge
            }

            // The arrow's slot stays on rows without details, so every status
            // ends at the same x.
            Item {
                objectName: "linkInstallAppDrillSlot_" + row.appName
                Layout.alignment: Qt.AlignVCenter
                Layout.preferredWidth: drill.implicitWidth
                Layout.preferredHeight: drill.implicitHeight

                LogosIconButton {
                    id: drill

                    objectName: "linkInstallAppDrill_" + row.appName
                    anchors.fill: parent
                    visible: row.hasDetails
                    flat: true
                    // The button's tap target, its arrow lit (the icon art is
                    // dark and the button only tints it).
                    contentItem: Item {
                        LogosIcon {
                            anchors.centerIn: parent
                            width: Theme.size.iconMedium
                            height: Theme.size.iconMedium
                            source: LogosIcons.arrowRight
                            brightness: 1.0
                            color: row.lit ? Theme.palette.text : Theme.palette.textSecondary
                        }
                    }
                    Accessible.name: qsTr("%1, details").arg(root.app.displayName || row.appName)
                    onClicked: root.detailsRequested()
                }
            }
        }
    }
}

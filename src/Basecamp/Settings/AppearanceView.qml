pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import Logos.Controls
import Logos.Theme

// Settings → Appearance. Pick a theme, add your own theme.json, or remove one
// you added, and pick how big controls are.
Item {
    id: root

    signal installRequested(url file)
    signal selectRequested(string themeId)
    signal removeRequested(string themeId)
    // One of Theme.densities, or "" to follow the device.
    signal densityRequested(string density)

    // Logos::ThemeManager's densityChoice ("" for Automatic) and
    // defaultDensity, what Automatic is on this device.
    property string densityChoice: ""
    property string defaultDensity: "comfortable"
    // The slider's steps, smallest first: the design system's densities.
    property var densities: Theme.densities

    // `result` is Logos::ThemeManager::install()'s
    // { ok, id, name, errors, warnings }. A clean install is a toast; problems
    // stay on the page until dismissed, so they can be read.
    function showInstallResult(result) {
        if (result.ok && result.warnings.length === 0) {
            d.showToast(qsTr("Added “%1”").arg(result.name), qsTr("It's now your theme."))
        } else if (result.ok) {
            d.showNotice(LogosNotice.Warning,
                         qsTr("Added “%1”, but some of it was ignored").arg(result.name),
                         result.warnings.join("\n"))
        } else {
            d.showNotice(LogosNotice.Error, qsTr("That file isn't a valid theme"),
                         result.errors.join("\n"))
        }
    }

    // `result` is Logos::ThemeManager::remove()'s { ok, id, name, errors }.
    function showRemoveResult(result) {
        if (result.ok)
            d.showToast(qsTr("Removed “%1”").arg(result.name),
                        d.removedWasCurrent ? qsTr("Switched back to Dark.")
                                            : qsTr("It's no longer in your themes."))
        else
            d.showNotice(LogosNotice.Error, qsTr("Couldn't remove the theme"),
                         result.errors.join("\n"))
    }

    QtObject {
        id: d

        // Theme.themeInfo entries in Theme.themeNames order: Dark first.
        readonly property var themes: Theme.themeNames.map(id => Theme.themeInfo[id])

        // A theme's own colour for `token`, Dark's where the theme leaves it out.
        // Read per row for the swatch, so any theme, not only the current one.
        function themeColour(id, token) {
            return ThemeRegistry.paletteOf(id)[token]
        }

        // The step shown: the saved density, or the device's while it
        // follows the device.
        readonly property int densityStep: Math.max(0, root.densities.indexOf(root.densityChoice || root.defaultDensity))

        // A density Basecamp has no name for yet shows as it is.
        readonly property var densityNames: ({
            compact: qsTr("Compact"),
            comfortable: qsTr("Comfortable"),
            touch: qsTr("Touch")
        })
        function densityName(density) {
            return densityNames[density] ?? density
        }

        function requestStep(step) {
            const density = root.densities[Math.round(step)]
            if (density !== root.densityChoice)
                root.densityRequested(density)
        }

        // The preview is a picture of the size: Tab and screen readers pass
        // its controls by.
        function skipFocus(item) {
            if (item.focusPolicy !== undefined)
                item.focusPolicy = Qt.NoFocus
            item.activeFocusOnTab = false
            item.Accessible.ignored = true
            for (let i = 0; i < item.children.length; ++i)
                skipFocus(item.children[i])
        }

        // The theme the remove dialog asks about.
        property var pendingRemove: null
        property bool removedWasCurrent: false

        property int resultSeverity: LogosNotice.Info
        property string resultTitle: ""
        property string resultMessage: ""

        function showNotice(severity, title, message) {
            resultSeverity = severity
            resultTitle = title
            resultMessage = message
        }

        function showToast(title, message) {
            resultTitle = ""
            toast.show(title, message)
        }
    }

    FileDialog {
        id: fileDialog
        objectName: "appearance.fileDialog"
        title: qsTr("Choose a theme file")
        modality: Qt.NonModal
        nameFilters: [qsTr("Logos theme (*.json)")]
        onAccepted: root.installRequested(selectedFile)
    }

    LogosScrollView {
        id: scroll
        anchors.fill: parent
        anchors.margins: Theme.spacing.large
        contentWidth: availableWidth
        clip: true

        ColumnLayout {
            width: scroll.availableWidth
            spacing: Theme.spacing.large

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Appearance")
                    font.pixelSize: Theme.typography.panelTitleText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.text
                    wrapMode: Text.Wrap
                }
                LogosText {
                    text: qsTr("Choose a theme, or add your own theme file.")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // One row per theme: pick with the radio, remove the ones you added.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                Repeater {
                    model: d.themes
                    delegate: ThemeListDelegate {
                        id: themeRow
                        required property var modelData
                        Layout.fillWidth: true
                        themeId: themeRow.modelData.id
                        name: themeRow.modelData.name
                        author: themeRow.modelData.author
                        builtin: themeRow.modelData.builtin
                        current: themeRow.modelData.id === Theme.currentTheme
                        background: d.themeColour(themeRow.modelData.id, "background")
                        accent: d.themeColour(themeRow.modelData.id, "primary")
                        onSelectRequested: root.selectRequested(themeRow.themeId)
                        onRemoveRequested: {
                            d.pendingRemove = themeRow.modelData
                            removeDialog.open()
                        }
                    }
                }
            }

            LogosButton {
                objectName: "appearance.addButton"
                text: qsTr("Add custom theme…")
                variant: LogosButton.Variant.Primary
                onClicked: fileDialog.open()
            }

            // Errors and warnings quote keys from the file: keep them plain text.
            LogosNotice {
                objectName: "appearance.resultNotice"
                Layout.fillWidth: true
                shown: d.resultTitle.length > 0
                closable: true
                severity: d.resultSeverity
                title: d.resultTitle
                message: d.resultMessage
                titleItem.textFormat: Text.PlainText
                messageItem.textFormat: Text.PlainText
                onDismissed: d.resultTitle = ""
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.size.borderWidth
                color: Theme.palette.borderSubtle
            }

            // Density: a preview at the size in use, whether it follows the
            // device, and the size when it doesn't.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.medium

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny

                    LogosText {
                        objectName: "appearance.densityTitle"
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: qsTr("Density")
                        font.pixelSize: Theme.typography.subtitleText
                        font.weight: Theme.typography.weightMedium
                        color: Theme.palette.text
                    }
                    LogosText {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("How big buttons, fields and rows are, in Basecamp and in every app. The preview shows the size you pick.")
                        font.pixelSize: Theme.typography.secondaryText
                        color: Theme.palette.textSecondary
                    }
                }

                LogosFrame {
                    objectName: "appearance.densityPreviewFrame"
                    Layout.fillWidth: true
                    Accessible.role: Accessible.Graphic
                    Accessible.name: qsTr("Preview of the size")

                    Item {
                        id: densityPreview
                        objectName: "appearance.densityPreview"
                        // As wide as the frame, which is as wide as the page.
                        anchors.fill: parent
                        implicitHeight: previewColumn.implicitHeight
                        Component.onCompleted: d.skipFocus(densityPreview)

                        ColumnLayout {
                            id: previewColumn
                            anchors.fill: parent
                            spacing: Theme.spacing.small

                            LogosText {
                                text: qsTr("Preview")
                                font.pixelSize: Theme.typography.secondaryText
                                color: Theme.palette.textTertiary
                            }
                            LogosSearchBar {
                                Layout.fillWidth: true
                                placeholderText: qsTr("Search apps")
                            }
                            LogosListRow {
                                Layout.fillWidth: true
                                title: qsTr("Wallet")
                                subtitle: qsTr("Send and receive tokens")
                                value: qsTr("1.2 ETH")
                            }
                            LogosListRow {
                                Layout.fillWidth: true
                                title: qsTr("Notifications")
                                subtitle: qsTr("Show a banner for new messages")
                                accessory: LogosSwitch {
                                    objectName: "appearance.densityPreviewSwitch"
                                    checked: true
                                }
                            }
                            LogosListRow {
                                Layout.fillWidth: true
                                title: qsTr("Storage")
                                subtitle: qsTr("3 of 10 GB used")
                            }
                            // On the right; on the narrowest page they give a little.
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing.small
                                Item { Layout.fillWidth: true }
                                LogosButton {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: implicitWidth
                                    text: qsTr("Cancel")
                                }
                                LogosButton {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: implicitWidth
                                    text: qsTr("Install")
                                    variant: LogosButton.Variant.Primary
                                }
                            }
                        }

                        // Nothing in it is clicked or hovered; the page still scrolls.
                        MouseArea {
                            objectName: "appearance.densityPreviewBlocker"
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.AllButtons
                            // An arrow over the controls' pointing hands and
                            // I-beams. A handler's: a MouseArea never sets its
                            // default Qt.ArrowCursor.
                            HoverHandler {
                                objectName: "appearance.densityPreviewCursor"
                                cursorShape: Qt.ArrowCursor
                            }
                        }
                    }
                }

                LogosListRow {
                    objectName: "appearance.densityMatchDevice"
                    Layout.fillWidth: true
                    title: qsTr("Match this device")
                    subtitle: qsTr("Comfortable on a computer, Touch on phones and tablets")
                    subtitleWraps: true
                    accessory: LogosSwitch {
                        id: matchSwitch
                        objectName: "appearance.densityMatchSwitch"
                        checked: root.densityChoice === ""
                        Accessible.name: qsTr("Match this device")
                        // Off keeps the size in use. Only the page changes the choice.
                        // On any change, not toggled: a screen reader's Toggle
                        // sends no toggled.
                        onCheckedChanged: {
                            if (checked === (root.densityChoice === ""))
                                return
                            root.densityRequested(checked ? "" : root.defaultDensity)
                            checked = Qt.binding(() => root.densityChoice === "")
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny
                    opacity: densitySlider.enabled ? 1 : 0.5

                    LogosSlider {
                        id: densitySlider
                        objectName: "appearance.densitySlider"
                        Layout.fillWidth: true
                        from: 0
                        to: root.densities.length - 1
                        stepSize: 1
                        snapMode: Slider.SnapAlways
                        value: d.densityStep
                        enabled: root.densityChoice !== ""
                        Accessible.name: qsTr("Density")
                        Accessible.description: d.densityName(root.densities[Math.round(value)])
                        // Asked for once it's let go, not at each step of a drag;
                        // and for any other change to a step that isn't the one in
                        // use, as a screen reader's, which sends no moved. Anything
                        // else, a value between steps or a change while it follows
                        // the device, goes back to the step in use.
                        onPressedChanged: if (!pressed) d.requestStep(value)
                        onValueChanged: {
                            if (pressed || value === d.densityStep)
                                return
                            if (enabled && Math.round(value) !== d.densityStep)
                                d.requestStep(value)
                            else
                                value = Qt.binding(() => d.densityStep)
                        }
                    }

                    // Each name centred under the handle's place at its step,
                    // kept inside at the ends. The one the handle is on stands out.
                    Item {
                        id: densityStepNames
                        Layout.fillWidth: true
                        implicitHeight: childrenRect.height

                        Repeater {
                            model: root.densities

                            LogosText {
                                required property int index
                                required property string modelData
                                objectName: "appearance.densityStep." + modelData
                                readonly property real stepCentre: densitySlider.leftPadding
                                    + densitySlider.handleItem.width / 2
                                    + (densitySlider.availableWidth - densitySlider.handleItem.width)
                                      * index / Math.max(1, root.densities.length - 1)
                                x: Math.max(0, Math.min(densityStepNames.width - width, stepCentre - width / 2))
                                text: d.densityName(modelData)
                                font.pixelSize: Theme.typography.secondaryText
                                color: Math.round(densitySlider.value) === index ? Theme.palette.text : Theme.palette.textTertiary
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.size.borderWidth
                color: Theme.palette.borderSubtle
            }

            // The shortcut is WorkspaceArea's Ctrl+Shift+L; Qt maps Ctrl to Cmd on macOS.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    objectName: "appearance.dockedLayout.title"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: qsTr("Docked layout (experimental)")
                    font.pixelSize: Theme.typography.subtitleText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.text
                }
                LogosText {
                    objectName: "appearance.dockedLayout.description"
                    text: qsTr("With two or more apps open, press %1 to show them side by side, and again to go back to tabs. You can drag apps to rearrange them. This mode isn't feature complete yet and you may run into layout issues; your arrangement resets each time you switch.")
                          .arg(Qt.platform.os === "osx" ? "⇧⌘L" : "Ctrl+Shift+L")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }
    }

    LogosToast {
        id: toast
        objectName: "appearance.toast"
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.spacing.large
        width: Math.min(parent.width - Theme.spacing.large * 2, 480)
        severity: LogosNotice.Success
    }

    LogosWarningDialog {
        id: removeDialog
        objectName: "appearance.removeDialog"
        preferredWidth: 420
        title: d.pendingRemove ? qsTr("Remove “%1”?").arg(d.pendingRemove.name) : ""
        message: d.pendingRemove && d.pendingRemove.id === Theme.currentTheme
                 ? qsTr("It's the theme in use, so Basecamp switches back to Dark. You can add it again from its file.")
                 : qsTr("You can add it again from its file.")

        leftActions: [
            LogosButton {
                objectName: "appearance.removeDialog.cancel"
                text: qsTr("Cancel")
                onClicked: removeDialog.close()
            }
        ]
        rightActions: [
            LogosButton {
                objectName: "appearance.removeDialog.confirm"
                text: qsTr("Remove")
                variant: LogosButton.Variant.Primary
                onClicked: {
                    d.removedWasCurrent = d.pendingRemove.id === Theme.currentTheme
                    root.removeRequested(d.pendingRemove.id)
                    removeDialog.close()
                }
            }
        ]
    }
}

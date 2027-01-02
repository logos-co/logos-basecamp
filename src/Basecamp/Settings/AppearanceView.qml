pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme

// Settings → Appearance. Pick a theme, add your own theme.json, or remove one
// you added
Item {
    id: root

    // "Add custom theme…": the shell opens its own file dialog (MainUIBackend::chooseThemeFile), not
    // QtQuick.Dialogs, which no QML in Basecamp's process may load (a view could then import it).
    signal addRequested()
    signal selectRequested(string themeId)
    signal removeRequested(string themeId)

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
                onClicked: root.addRequested()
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

            // The keys are WindowParts'.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    objectName: "appearance.keyboard.title"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: qsTr("Using Basecamp with the keyboard")
                    font.pixelSize: Theme.typography.subtitleText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.text
                }
                LogosText {
                    objectName: "appearance.keyboard.description"
                    text: qsTr("Press %1 to go from an app to its tab, to the sidebar and back to the app, and %2 to go the other way. The arrow keys change the tab, and Space opens what is marked in the sidebar. %3 closes the app in front.")
                          .arg("F6", Qt.platform.os === "osx" ? "⇧F6" : "Shift+F6", Qt.platform.os === "osx" ? "⌘W" : "Ctrl+W")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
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

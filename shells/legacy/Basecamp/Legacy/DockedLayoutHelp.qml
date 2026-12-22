import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme

// Legacy's layout help, under Settings → Appearance (LegacyFrame::layoutHelp).
// The shortcut is WorkspaceArea's Ctrl+Shift+L; Qt maps Ctrl to Cmd on macOS.
ColumnLayout {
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

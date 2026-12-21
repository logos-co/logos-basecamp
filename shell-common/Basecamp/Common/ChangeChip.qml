import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme

// What a change does to a package, as the install dialog's list says it: a
// pill keyed by colour, "Install", "Upgrade" or "Downgrade". The link dialog's
// repository row uses the same pill for the repository's state, with its own
// words (`label`) in one of the same colours (`tone`).
Rectangle {
    id: root

    // "install", "upgrade" or "downgrade".
    property string action: ""
    // The words, when they aren't the action's.
    property string label: root.action ? root.action.charAt(0).toUpperCase() + root.action.slice(1) : ""
    // "success", "info", "warning" or "neutral"; the action's by default.
    property string tone: {
        switch (root.action) {
        case "install":
            return "success";
        case "upgrade":
            return "info";
        case "downgrade":
            return "warning";
        default:
            return "neutral";
        }
    }

    // Never narrower than the action chips, never narrower than its words.
    Layout.preferredWidth: Math.max(76, Math.ceil(words.implicitWidth) + 2 * Theme.spacing.small)
    Layout.minimumWidth: Layout.preferredWidth
    Layout.preferredHeight: 20
    radius: Theme.spacing.radiusPill
    color: {
        switch (root.tone) {
        case "success":
            return Theme.colors.getColor(Theme.palette.success, 0.18);
        case "warning":
            return Theme.colors.getColor(Theme.palette.warning, 0.18);
        default:
            return Theme.colors.getColor(Theme.palette.info, 0.18);
        }
    }

    LogosText {
        id: words

        anchors.centerIn: parent
        text: root.label
        color: {
            switch (root.tone) {
            case "success":
                return Theme.palette.success;
            case "info":
                return Theme.palette.info;
            case "warning":
                return Theme.palette.warning;
            default:
                return Theme.palette.text;
            }
        }
        font.pixelSize: Theme.typography.secondaryText
        font.weight: Theme.typography.weightMedium
    }
}

import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme

// What a change does to a package, as the install dialog's list says it: a
// pill keyed by colour, "Install", "Upgrade" or "Downgrade".
Rectangle {
    id: root

    // "install", "upgrade" or "downgrade".
    property string action: ""

    Layout.preferredWidth: 76
    Layout.preferredHeight: 20
    radius: Theme.spacing.radiusPill
    color: {
        switch (root.action) {
        case "install":
            return Theme.colors.getColor(Theme.palette.success, 0.18);
        case "upgrade":
            return Theme.colors.getColor(Theme.palette.info, 0.18);
        case "downgrade":
            return Theme.colors.getColor(Theme.palette.warning, 0.18);
        default:
            return Theme.colors.getColor(Theme.palette.info, 0.18);
        }
    }

    LogosText {
        anchors.centerIn: parent
        text: root.action ? root.action.charAt(0).toUpperCase() + root.action.slice(1) : ""
        color: {
            switch (root.action) {
            case "install":
                return Theme.palette.success;
            case "upgrade":
                return Theme.palette.info;
            case "downgrade":
                return Theme.palette.warning;
            default:
                return Theme.palette.text;
            }
        }
        font.pixelSize: Theme.typography.secondaryText
        font.weight: Theme.typography.weightMedium
    }
}

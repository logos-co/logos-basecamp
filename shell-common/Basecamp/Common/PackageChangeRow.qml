import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme

import Basecamp.Installer

// One package an install changes: the action as a pill, "name (repository)
// v1 → v2", and who signed it. The install dialogs' rows, whichever dialog.
RowLayout {
    id: root

    // "install", "upgrade", "downgrade", "reinstall" or "error"
    // (PackageCoordinator::depAction()).
    property string action: ""
    property string name: ""
    // As shown; "" leaves it out.
    property string repository: ""
    property string fromVersion: ""
    property string toVersion: ""
    // The trust check's word on it, or undefined.
    property var verdict
    // Before "action.<name>", "change.<name>" and "trust.<name>", the names
    // its parts have for UI automation.
    property string objectNamePrefix: ""

    spacing: Theme.spacing.small

    QtObject {
        id: d

        readonly property string word: {
            switch (root.action) {
            case "install":   return Stages.actionWord(Types.RowAction.Install)
            case "upgrade":   return Stages.actionWord(Types.RowAction.Upgrade)
            case "downgrade": return Stages.actionWord(Types.RowAction.Downgrade)
            case "reinstall": return Stages.actionWord(Types.RowAction.Reinstall)
            }
            return root.action.charAt(0).toUpperCase() + root.action.slice(1)
        }
        readonly property color tint: {
            switch (root.action) {
            case "install":   return Theme.palette.success
            case "downgrade": return Theme.palette.warning
            }
            return Theme.palette.info
        }
        readonly property string versions: {
            const to = root.toVersion ? "v" + root.toVersion : ""
            return root.fromVersion && to && root.fromVersion !== root.toVersion
                   ? "v" + root.fromVersion + " → " + to : to
        }
    }

    // The widest of its words, so the names of a list line up.
    LogosBadge {
        id: widest
        visible: false
        text: Stages.actionWord(Types.RowAction.Downgrade)
    }

    Item {
        Layout.alignment: Qt.AlignVCenter
        implicitWidth: Math.max(pill.implicitWidth, widest.implicitWidth)
        implicitHeight: pill.implicitHeight

        LogosBadge {
            id: pill
            objectName: root.objectNamePrefix + "action." + root.name
            anchors.left: parent.left
            anchors.verticalCenter: parent.verticalCenter
            text: d.word
            color: d.tint
            radius: Theme.spacing.radiusLarge
        }
    }

    LogosText {
        objectName: root.objectNamePrefix + "change." + root.name
        Layout.fillWidth: true
        Layout.maximumWidth: Math.ceil(implicitWidth)
        text: (root.repository ? root.name + " (" + root.repository + ")" : root.name)
              + (d.versions ? "  " + d.versions : "")
        color: Theme.palette.text
        font.pixelSize: Theme.typography.primaryText
        elide: Text.ElideMiddle
    }

    InstallTrustMark {
        objectName: root.objectNamePrefix + "trust." + root.name
        verdict: root.verdict
    }

    Item { Layout.fillWidth: true }
}

import QtQuick
import QtQuick.Layouts
import Logos.Controls
import Logos.Theme

// The link dialog's page about the repository: its name, description, whole
// address and homepage, and whether it is one of yours.
ColumnLayout {
    id: root

    // LinkInstallFlow::state()'s `repository`, and the name the dialog has
    // for it.
    required property var repository
    required property string repositoryName

    signal back

    objectName: "linkInstallDetailsSource"
    spacing: Theme.spacing.medium

    LinkInstallBackRow {
        Layout.fillWidth: true
        onBack: root.back()
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.small

        LogosText {
            objectName: "linkInstallDetailsSourceName"
            Layout.fillWidth: true
            Layout.maximumWidth: Math.ceil(implicitWidth)
            text: root.repositoryName
            font.pixelSize: Theme.typography.primaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.text
            elide: Text.ElideRight
        }
        LogosBadge {
            objectName: "linkInstallDetailsSourceNew"
            Layout.alignment: Qt.AlignVCenter
            visible: !root.repository.added
            text: qsTr("New")
        }
        Item {
            Layout.fillWidth: true
        }
    }

    LogosText {
        Layout.fillWidth: true
        visible: text !== ""
        text: root.repository.description || ""
        font.pixelSize: Theme.typography.primaryText
        color: Theme.palette.text
        wrapMode: Text.Wrap
    }

    LinkInstallAddressRow {
        Layout.fillWidth: true
        url: root.repository.url || ""
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.tiny
        visible: (root.repository.homepage || "") !== ""

        LogosText {
            Layout.fillWidth: true
            text: qsTr("Homepage")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        LogosSelectableText {
            objectName: "linkInstallDetailsHomepage"
            Layout.fillWidth: true
            text: root.repository.homepage || ""
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.text
            wrapMode: TextEdit.WrapAnywhere
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.tiny

        LogosText {
            Layout.fillWidth: true
            text: qsTr("In your repositories")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        LogosText {
            objectName: "linkInstallDetailsYours"
            Layout.fillWidth: true
            text: !root.repository.added ? qsTr("Not yet. Installing from it adds it, and Applications then lists its apps.") : root.repository.enabled ? qsTr("Yes") : qsTr("Yes, but disabled. Installing from it enables it.")
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.text
            wrapMode: Text.Wrap
        }
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.tiny

        LogosText {
            Layout.fillWidth: true
            text: qsTr("Apps")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        LogosText {
            Layout.fillWidth: true
            text: (root.repository.appCount || 0) === 1 ? qsTr("1 app in this repository") : qsTr("%n apps in this repository", "", root.repository.appCount || 0)
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.text
        }
    }

    LogosNotice {
        Layout.fillWidth: true
        shown: (root.repository.sameNameAs || "") !== ""
        severity: LogosNotice.Warning
        message: qsTr("Another repository you added is also called %1.").arg(root.repository.sameNameAs || "")
    }
}

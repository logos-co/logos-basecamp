pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Layouts
import Logos.Controls
import Logos.Theme
import Basecamp.Common
import Basecamp.Installer

import "LinkInstallWords.js" as Words

// The link dialog's page about an app: the sections of its Details in
// Applications (who signed it, the description, the systems it runs on, the
// required packages split by what installs and what you have, the size).
ColumnLayout {
    id: root

    // A row of LinkInstallFlow::state()'s `apps`, whether it is ticked, and
    // its repository with the name the dialog has for it.
    required property var app
    required property bool ticked
    required property var repository
    required property string repositoryName

    signal back
    // The page's tick is the list's: one state, two places.
    signal toggled

    QtObject {
        id: d

        readonly property var packages: root.app.packages || []

        function packagesIn(states) {
            return d.packages.filter(p => states.indexOf(p.state) >= 0);
        }
    }

    objectName: "linkInstallDetailsApp"
    spacing: Theme.spacing.medium

    LinkInstallBackRow {
        Layout.fillWidth: true
        onBack: root.back()
    }

    RowLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.medium

        LogosTile {
            Layout.preferredWidth: implicitWidth
            Layout.preferredHeight: implicitHeight
            Layout.alignment: Qt.AlignTop
            label: root.app.displayName || root.app.name
            tileSize: Theme.size.controlLarge
            interactive: false
        }

        ColumnLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing.tiny

            LogosText {
                Layout.fillWidth: true
                text: root.app.displayName || root.app.name
                font.pixelSize: Theme.typography.primaryText
                font.weight: Theme.typography.weightBold
                color: Theme.palette.text
                elide: Text.ElideRight
            }
            LogosText {
                Layout.fillWidth: true
                text: root.app.name
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSubtle
                elide: Text.ElideRight
            }
            InstallTrustLine {
                Layout.fillWidth: true
                visible: !!root.app.trust && !root.app.trust.pending && !!root.app.trust.status
                verdict: root.app.trust
            }
            LogosText {
                objectName: "linkInstallDetailsProblem"
                Layout.fillWidth: true
                visible: !!root.app.problem
                text: root.app.problem ? Words.unplanned(root.app.problem) : ""
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSecondary
                wrapMode: Text.Wrap
            }
            LogosText {
                Layout.fillWidth: true
                visible: root.app.status !== "available"
                text: Words.status(root.app.status)
                font.pixelSize: Theme.typography.secondaryText
                color: Words.statusIsProblem(root.app.status) ? Theme.palette.error : Theme.palette.textSecondary
            }
        }

        LogosCheckbox {
            id: detailsCheck

            objectName: "linkInstallDetailsCheck"
            Layout.alignment: Qt.AlignTop
            Layout.minimumHeight: Theme.touch ? Theme.size.touchTarget : 0
            visible: root.app.status === "available"
            text: Stages.actionWord(Types.RowAction.Install)
            checked: root.ticked
            onClicked: {
                root.toggled();
                detailsCheck.checked = Qt.binding(() => root.ticked);
            }
        }
    }

    LogosText {
        objectName: "linkInstallDetailsDescription"
        Layout.fillWidth: true
        visible: text !== ""
        text: root.app.description || ""
        font.pixelSize: Theme.typography.primaryText
        color: Theme.palette.text
        wrapMode: Text.Wrap
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.tiny

        LogosText {
            Layout.fillWidth: true
            text: qsTr("Version")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        LogosText {
            Layout.fillWidth: true
            text: [root.app.version || "", root.app.releasedAt ? qsTr("released %1").arg(root.app.releasedAt.slice(0, 10)) : "", root.app.downloadSize > 0 ? qsTr("%1 to download").arg(Downloads.bytes(root.app.downloadSize)) : ""].filter(s => s !== "").join(" · ")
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
            text: qsTr("Runs on")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        LogosText {
            objectName: "linkInstallDetailsPlatforms"
            Layout.fillWidth: true
            text: (root.app.platforms || []).length > 0 ? root.app.platforms.join(", ") : qsTr("Any system Basecamp runs on")
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.text
            wrapMode: Text.Wrap
        }
    }

    // Applications' "Required Packages", split by what the click does.
    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.tiny
        visible: d.packages.length > 0

        LogosText {
            Layout.fillWidth: true
            visible: willInstall.count > 0
            text: qsTr("Will install")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        Repeater {
            id: willInstall

            objectName: "linkInstallDetailsWillInstall"
            model: d.packagesIn(["install", "change"])
            delegate: PackageChangeRow {
                required property var modelData

                Layout.fillWidth: true
                objectNamePrefix: "linkInstall."
                action: modelData.action || "install"
                name: modelData.name
                repository: root.repositoryName
                fromVersion: modelData.from || ""
                toVersion: modelData.version || ""
                verdict: modelData.trust
            }
        }
        LogosText {
            Layout.fillWidth: true
            visible: have.count > 0
            text: qsTr("Already have")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        Repeater {
            id: have

            objectName: "linkInstallDetailsHave"
            model: d.packagesIn(["have"])
            delegate: PackageLine {}
        }
        LogosText {
            Layout.fillWidth: true
            visible: outside.count > 0
            text: qsTr("From another repository")
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
        }
        LogosText {
            Layout.fillWidth: true
            visible: outside.count > 0
            text: qsTr("Not in this repository. Basecamp asks before it takes them from one you added.")
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.textSecondary
            wrapMode: Text.Wrap
        }
        Repeater {
            id: outside

            objectName: "linkInstallDetailsOutside"
            model: d.packagesIn(["outside"])
            delegate: PackageLine {}
        }
    }

    // A link takes nothing optional: that is a choice, made in
    // Applications.
    LogosText {
        objectName: "linkInstallDetailsOptional"
        Layout.fillWidth: true
        visible: (root.app.optional || []).length > 0
        text: Stages.fill(qsTr("Also works with %1. A link doesn't install them: add them in Applications."), (root.app.optional || []).join(", "))
        font.pixelSize: Theme.typography.secondaryText
        color: Theme.palette.textSecondary
        wrapMode: Text.Wrap
    }

    ColumnLayout {
        Layout.fillWidth: true
        spacing: Theme.spacing.tiny
        visible: (root.app.homepage || "") !== ""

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
            text: root.app.homepage || ""
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.text
            wrapMode: TextEdit.WrapAnywhere
        }
    }

    LinkInstallAddressRow {
        Layout.fillWidth: true
        url: root.repository.url || ""
    }

    component PackageLine: LogosText {
        required property var modelData

        Layout.fillWidth: true
        text: [modelData.name, modelData.version || "", modelData.size > 0 ? Downloads.bytes(modelData.size) : ""].filter(s => s !== "").join(" · ")
        font.pixelSize: Theme.typography.secondaryText
        color: Theme.palette.text
        elide: Text.ElideRight
    }
}

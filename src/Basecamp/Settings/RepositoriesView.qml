import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import Logos.Controls
import Logos.Icons
import Logos.Layouts
import Logos.Theme

Item {
    id: root

    property var repositories: []
    property bool loading: false
    // "any", "logos" or "http"; empty hides the selector (a downloader that
    // predates the setting).
    property string downloadSource: ""
    // The offline catalogue: { kind: "nowhere" | "empty" | "inUse" | "notInUse", apps: ["name version"],
    // step: "" or what is being done, said: what was done }.
    property var catalogue: ({})

    signal catalogueAddRequested()
    signal catalogueRemoveRequested()
    signal refreshRequested()
    signal removeRequested(string url)
    signal setEnabledRequested(string url, bool enabled)
    signal downloadSourceRequested(string source)

    onDownloadSourceChanged: d.pendingDownloadSource = ""

    function reportOperationResult(operation, url, success, error) {
        // A refused source snaps the selector back to the real one.
        if (operation === "setDownloadSource" && !success) d.pendingDownloadSource = ""
        if (operation === "refresh")
            d.refreshedAt = new Date().toLocaleTimeString(Qt.locale(), Locale.ShortFormat)
        if (success) {
            // A read clears only what a read raised, not a refused change.
            if (operation !== "list" || d.lastErrorFromList) d.lastError = ""
            return
        }
        d.lastErrorFromList = operation === "list"
        if (operation === "refresh" && error.length > 0)
            d.lastError = qsTr("Some repositories couldn't be refreshed:") + "\n" + error
        else
            d.lastError = error.length > 0 ? error : qsTr("Operation failed")
    }

    QtObject {
        id: d
        property string lastError: ""

        readonly property string catalogueKind: (root.catalogue && root.catalogue.kind) || "nowhere"
        readonly property var catalogueApps: (root.catalogue && root.catalogue.apps) || []
        readonly property string catalogueStep: (root.catalogue && root.catalogue.step) || ""
        readonly property string catalogueText: {
            switch (catalogueStep) {
            case "waiting":  return qsTr("Waiting until the install or the removal that is running has ended…")
            case "checking": return qsTr("Copying and checking the catalogue…")
            case "asking":   return qsTr("Waiting for your answer…")
            case "adding":   return qsTr("Adding the catalogue…")
            case "removing": return qsTr("Removing the catalogue…")
            }
            switch (catalogueKind) {
            case "empty":    return qsTr("There is no app to install yet. Download the offline catalogue of Logos "
                                         + "Basecamp, unpack it, and choose its folder here.")
            case "inUse":    return qsTr("You can install these in the App Manager: %1.").arg(catalogueApps.join(qsTr(", ")))
            case "notInUse": return qsTr("There is a catalogue, but Logos Core does not use it. Add it once more.")
            }
            return qsTr("The node that Logos Basecamp is connected to takes no catalogue from here.")
        }
        property bool lastErrorFromList: false
        // When Refresh last answered, as the time of day.
        property string refreshedAt: ""
        property string pendingRemoveUrl: ""

        readonly property var downloadSourceValues: ["any", "logos", "http"]
        // The onboarding's words for the same choice.
        readonly property var downloadSourceLabels: [qsTr("GitHub and Logos Storage"),
                                                     qsTr("Logos Storage only"),
                                                     qsTr("GitHub only")]
        // The pick, shown until the downloader confirms it.
        property string pendingDownloadSource: ""
        readonly property int downloadSourceIndex: Math.max(0,
            downloadSourceValues.indexOf(pendingDownloadSource || root.downloadSource))

        // Display names claimed by more than one configured repository.
        readonly property var duplicateNames: {
            const counts = ({})
            const originals = ({})
            const repos = root.repositories || []
            for (let i = 0; i < repos.length; ++i) {
                const label = String(repos[i].displayName || repos[i].name || "")
                if (label.length === 0) continue
                const key = label.toLowerCase()
                counts[key] = (counts[key] || 0) + 1
                if (originals[key] === undefined) originals[key] = label
            }
            const dupes = []
            for (const key in counts)
                if (counts[key] > 1) dupes.push(originals[key])
            dupes.sort()
            return dupes
        }

        function isDuplicateName(label) {
            const l = String(label || "").toLowerCase()
            if (l.length === 0) return false
            for (let i = 0; i < duplicateNames.length; ++i)
                if (String(duplicateNames[i]).toLowerCase() === l) return true
            return false
        }

        readonly property string duplicateSignature: duplicateNames.join("\u0001")
        property string dismissedDuplicateSignature: ""
        readonly property bool showDuplicateWarning:
            duplicateNames.length > 0
            && duplicateSignature !== dismissedDuplicateSignature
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

            LogosItemLayout {
                Layout.fillWidth: true

                ColumnLayout {
                    spacing: Theme.spacing.tiny

                    LogosText {
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: qsTr("Package Repositories")
                        font.pixelSize: Theme.typography.panelTitleText
                        font.weight: Theme.typography.weightMedium
                        color: Theme.palette.text
                    }
                    LogosText {
                        text: qsTr("Where the apps come from that you can install.")
                        font.pixelSize: Theme.typography.secondaryText
                        color: Theme.palette.textSecondary
                        wrapMode: Text.WordWrap
                        Layout.fillWidth: true
                    }
                }

                meta: LogosButton {
                    objectName: "repositories.refreshButton"
                    text: root.loading ? qsTr("Refreshing…") : qsTr("Refresh")
                    enabled: !root.loading
                    implicitWidth: 120
                    implicitHeight: Theme.size.controlMedium
                    onClicked: root.refreshRequested()
                }
            }

            LogosText {
                objectName: "repositories.refreshedAt"
                Layout.fillWidth: true
                visible: d.refreshedAt.length > 0 && !root.loading
                wrapMode: Text.WordWrap
                text: qsTr("Refreshed at %1.").arg(d.refreshedAt)
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSecondary
            }

            LogosNotice {
                objectName: "repositories.errorBanner"
                closeButtonItem.objectName: "repositories.errorDismiss"
                Layout.fillWidth: true
                severity: LogosNotice.Error
                message: d.lastError
                shown: false
                closable: true
                onMessageChanged: shown = message.length > 0
                onDismissed: d.lastError = ""
            }

            // Duplicate-name warning. Derived from the current repository
            // list rather than raised once on add, so it stays visible for
            // as long as the clash exists and can't be missed by an add
            // that completes while the user is elsewhere.
            LogosNotice {
                id: duplicateNameNotice
                objectName: "repositories.duplicateNameWarning"
                Layout.fillWidth: true
                severity: LogosNotice.Warning
                closable: true
                shown: false
                title: d.duplicateNames.length === 1
                       ? qsTr("More than one repository calls itself “%1”.")
                             .arg(d.duplicateNames[0])
                       : qsTr("These names are each claimed by more than one repository: %1.")
                             .arg(d.duplicateNames.join(qsTr(", ")))
                message: qsTr("A repository's name comes from its own logos-repo.json, so any "
                            + "repository can claim any name. Check the URLs below to tell "
                            + "them apart before installing.")
                onDismissed: d.dismissedDuplicateSignature = d.duplicateSignature
                Component.onCompleted: shown = d.showDuplicateWarning
            }

            Connections {
                target: d
                function onShowDuplicateWarningChanged() {
                    duplicateNameNotice.shown = d.showDuplicateWarning
                }
            }

            // The offline catalogue: the one source until there is an online one.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.small

                LogosText {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: qsTr("Offline catalogue")
                    font.pixelSize: Theme.typography.subtitleText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.text
                }
                LogosText {
                    objectName: "catalogue.text"
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: d.catalogueText
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                }
                LogosSelectableText {
                    objectName: "catalogue.said"
                    Layout.fillWidth: true
                    visible: text.length > 0 && d.catalogueStep.length === 0
                    wrapMode: TextEdit.Wrap
                    persistentSelection: true
                    text: (root.catalogue && root.catalogue.said) || ""
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                }
                Flow {
                    Layout.fillWidth: true
                    Layout.topMargin: Theme.spacing.tiny
                    spacing: Theme.spacing.small

                    LogosButton {
                        objectName: "catalogue.addButton"
                        text: qsTr("Add an offline catalogue")
                        enabled: d.catalogueStep.length === 0 && d.catalogueKind !== "nowhere"
                        implicitWidth: 220
                        width: Math.min(implicitWidth, parent.width)
                        implicitHeight: Theme.size.controlLarge
                        onClicked: root.catalogueAddRequested()
                    }
                    LogosButton {
                        objectName: "catalogue.removeButton"
                        text: qsTr("Remove the catalogue")
                        visible: d.catalogueKind === "inUse" || d.catalogueKind === "notInUse"
                        enabled: d.catalogueStep.length === 0
                        implicitWidth: 200
                        width: Math.min(implicitWidth, parent.width)
                        implicitHeight: Theme.size.controlLarge
                        onClicked: removeCatalogueDialog.open()
                    }
                }
            }

            // Where packages download from.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.small
                visible: root.downloadSource.length > 0

                LogosText {
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: qsTr("Download source")
                    font.pixelSize: Theme.typography.subtitleText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.text
                }
                LogosText {
                    Layout.fillWidth: true
                    wrapMode: Text.WordWrap
                    text: qsTr("Where packages download from. Versions the selected source "
                             + "cannot serve are listed as not available.")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textTertiary
                }
                LogosComboBox {
                    objectName: "repositories.downloadSource"
                    Layout.topMargin: Theme.spacing.tiny
                    Layout.fillWidth: true
                    Layout.maximumWidth: 260
                    Layout.preferredHeight: Theme.size.controlLarge
                    model: d.downloadSourceLabels
                    currentIndex: d.downloadSourceIndex
                    onActivated: function(idx) {
                        const picked = d.downloadSourceValues[idx]
                        if (picked && picked !== (d.pendingDownloadSource || root.downloadSource)) {
                            d.pendingDownloadSource = picked
                            root.downloadSourceRequested(picked)
                        }
                        currentIndex = Qt.binding(function() { return d.downloadSourceIndex })
                    }
                }
            }

            // Divider above the repositories.
            Rectangle {
                visible: root.repositories.length > 0
                Layout.fillWidth: true
                Layout.bottomMargin: Theme.spacing.medium
                Layout.preferredHeight: Theme.size.borderWidth
                color: Theme.palette.borderSubtle
            }

            // Repository list.
            Repeater {
                model: root.repositories
                delegate: Rectangle {
                    required property var modelData

                    readonly property string url:          modelData.url || ""
                    readonly property string displayName:  modelData.displayLabel || modelData.displayName || modelData.name || ""
                    readonly property string claimedName:  modelData.displayName || modelData.name || ""
                    readonly property string description:  modelData.description || ""
                    readonly property string resolveError: modelData.resolveError || ""
                    readonly property bool   isDefault:    modelData.isDefault === true
                    readonly property bool   isEnabled:    modelData.enabled !== false
                    readonly property bool   nameReused:   d.isDuplicateName(claimedName)

                    objectName: "repositories.row." + url
                    Layout.fillWidth: true
                    implicitHeight: rowCol.implicitHeight + Theme.spacing.medium * 2
                    radius: Theme.spacing.radiusLarge
                    color: Theme.palette.background
                    border.color: Theme.palette.borderSubtle
                    border.width: Theme.size.borderWidth

                    ColumnLayout {
                        id: rowCol
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.medium
                        spacing: Theme.spacing.tiny

                        LogosItemLayout {
                            Layout.fillWidth: true
                            spacing: Theme.spacing.small

                            LogosText {
                                text: displayName.length > 0 ? displayName : qsTr("(unnamed repository)")
                                font.pixelSize: Theme.typography.primaryText
                                font.weight: Theme.typography.weightMedium
                                color: Theme.palette.text
                                elide: Text.ElideRight
                            }

                            meta: [
                                LogosBadge {
                                    visible: isDefault
                                    text: qsTr("Default")
                                    color: Theme.palette.accentOrange
                                },
                                LogosBadge {
                                    visible: !isEnabled
                                    text: qsTr("Disabled")
                                    color: Theme.palette.textTertiary
                                },
                                LogosBadge {
                                    objectName: "repositories.duplicateNameBadge." + url
                                    visible: nameReused
                                    text: qsTr("Name reused")
                                    color: Theme.palette.warning
                                },
                                LogosBadge {
                                    visible: resolveError.length > 0
                                    text: qsTr("Unreachable")
                                    color: Theme.palette.error
                                }
                            ]

                            trailing: [
                                LogosSwitch {
                                    objectName: "repositories.enableSwitch." + url
                                    checked: isEnabled
                                    onToggled: root.setEnabledRequested(url, checked)
                                },
                                LogosIconButton {
                                    objectName: "repositories.remove." + url
                                    size: Theme.size.controlSmall
                                    iconSize: 18
                                    iconSource: LogosIcons.trash
                                    flat: true
                                    Accessible.name: qsTr("Remove")
                                    onClicked: {
                                        if (isDefault) {
                                            d.pendingRemoveUrl = url
                                            removeDefaultDialog.open()
                                        } else {
                                            root.removeRequested(url)
                                        }
                                    }
                                }
                            ]
                        }

                        LogosSelectableText {
                            visible: url.length > 0
                            Layout.fillWidth: true
                            text: url
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.textSecondary
                            wrapMode: TextEdit.WrapAnywhere
                            persistentSelection: true
                        }

                        LogosText {
                            visible: description.length > 0
                            Layout.fillWidth: true
                            text: description
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.textSecondary
                            wrapMode: Text.WordWrap
                        }

                        LogosText {
                            visible: resolveError.length > 0
                            Layout.fillWidth: true
                            text: resolveError
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.error
                            wrapMode: Text.WordWrap
                        }
                    }
                }
            }

            Item { Layout.fillHeight: true; Layout.minimumHeight: 1 }
        }
    }

    LogosWarningDialog {
        id: removeCatalogueDialog

        title: qsTr("Remove the catalogue?")
        preferredWidth: 420

        message: qsTr("Logos Basecamp then offers no apps to install. The apps that you installed stay, and go on working. "
                      + "The publisher's key stays trusted for the apps that were in the catalogue. When the catalogue is "
                      + "removed, this page says how to take the key out too.")

        leftActions: [
            LogosButton {
                objectName: "catalogue.removeConfirm.cancel"
                text: qsTr("Cancel")
                onClicked: removeCatalogueDialog.close()
            }
        ]

        rightActions: [
            LogosButton {
                objectName: "catalogue.removeConfirm.confirm"
                text: qsTr("Remove")
                variant: LogosButton.Variant.Primary
                onClicked: {
                    removeCatalogueDialog.close()
                    root.catalogueRemoveRequested()
                }
            }
        ]
    }

    // Confirmation for removing the default repository. Removal is a real
    // delete: the row leaves the list, and there is no field to bring it
    // back with. Disable (toggle) is the reversible affordance.
    LogosWarningDialog {
        id: removeDefaultDialog

        title: qsTr("Remove default repository?")
        preferredWidth: 420

        message: qsTr("The default Logos repository provides the official package catalog. "
                      + "Logos Basecamp cannot add it again. If you only want to leave it out for "
                      + "a while, turn it off with the switch instead.")

        leftActions: [
            LogosButton {
                objectName: "repositories.removeConfirm.cancel"
                text: qsTr("Cancel")
                onClicked: {
                    d.pendingRemoveUrl = ""
                    removeDefaultDialog.close()
                }
            }
        ]

        rightActions: [
            LogosButton {
                objectName: "repositories.removeConfirm.confirm"
                text: qsTr("Remove")
                variant: LogosButton.Variant.Primary
                onClicked: {
                    root.removeRequested(d.pendingRemoveUrl)
                    d.pendingRemoveUrl = ""
                    removeDefaultDialog.close()
                }
            }
        ]
    }
}

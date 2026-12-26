import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme
import Basecamp.Common

Item {
    id: root
    objectName: "permissionsView"

    property var api: typeof backend !== "undefined" ? backend : null
    property string selectedInstance: ""
    property var permissionSettings: ({})
    property var grants: []
    property string statusMessage: ""
    property bool statusError: false
    // What the person's own rules do in this run that they may not expect; empty most of the time.
    readonly property var ownRules: OwnRules.lines(api ? api.ownRules : null, 0)

    function refresh() {
        if (!api) return
        if (selectedInstance.length > 0 && api.modulePermissions) {
            permissionSettings = api.modulePermissions(selectedInstance) || ({})
        } else {
            permissionSettings = ({})
        }
        if (api.moduleGrants) {
            grants = api.moduleGrants(selectedInstance) || []
        } else {
            grants = []
        }
    }

    function togglePermission(permissionName, enabled) {
        if (!api || !api.updateModulePermissions || selectedInstance.length === 0) return
        const current = permissionSettings.permissions || []
        let updated = []
        for (let i = 0; i < current.length; ++i) {
            const p = current[i]
            updated.push({
                permission: p.permission,
                enabled: p.permission === permissionName ? enabled : !!p.enabled,
                actions: p.actions || [],
                resources: p.resources || []
            })
        }
        const rev = permissionSettings.revision || 0
        const res = api.updateModulePermissions(selectedInstance, rev, updated)
        if (res && res.ok) {
            statusError = false
            statusMessage = qsTr("Permissions updated.")
            refresh()
        } else {
            statusError = true
            statusMessage = (res && res.error) ? res.error : qsTr("Failed to update permissions.")
        }
    }

    function revokeGrant(grantId) {
        if (!api || !api.revokeModuleGrant) return
        const res = api.revokeModuleGrant(grantId, "user_revoked")
        if (res && res.ok) {
            statusError = false
            statusMessage = qsTr("Grant revoked.")
            refresh()
        } else {
            statusError = true
            statusMessage = (res && res.error) ? res.error : qsTr("Failed to revoke grant.")
        }
    }

    onVisibleChanged: if (visible) refresh()
    onSelectedInstanceChanged: refresh()

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacing.large
        spacing: Theme.spacing.medium

        InspectorPanelHeader {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            title: qsTr("Permissions & Grants")
            subtitle: qsTr("Review module permission profiles and revoke active capability grants.")
            reloadObjectName: "permissions.reloadButton"
            visibleCount: root.grants.length
            totalCount: root.grants.length
            onReloadClicked: root.refresh()
        }

        RowLayout {
            Layout.fillWidth: true
            spacing: Theme.spacing.small

            LogosTextField {
                id: instanceField
                objectName: "permissions.instanceField"
                Layout.fillWidth: true
                Layout.minimumWidth: 0
                placeholderText: qsTr("Module or app instance (leave blank for all grants)")
                text: root.selectedInstance
            }

            LogosButton {
                objectName: "permissions.inspectButton"
                text: qsTr("Inspect")
                compact: true
                onClicked: {
                    root.selectedInstance = instanceField.text.trim()
                    root.refresh()
                }
            }
        }

        LogosText {
            Layout.fillWidth: true
            visible: root.statusMessage.length > 0
            text: root.statusMessage
            font.pixelSize: Theme.typography.secondaryText
            color: root.statusError ? Theme.palette.error : Theme.palette.success
            wrapMode: Text.WordWrap
        }

        LogosText {
            objectName: "permissions.ownRulesTitle"
            Layout.fillWidth: true
            visible: root.ownRules.length > 0
            text: visible ? OwnRules.title(root.api.ownRules) : ""
            font.pixelSize: Theme.typography.secondaryText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.textSecondary
            wrapMode: Text.WordWrap
        }

        LogosText {
            objectName: "permissions.ownRules"
            Layout.fillWidth: true
            visible: root.ownRules.length > 0
            text: root.ownRules.join("\n")
            textFormat: Text.PlainText
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.text
            wrapMode: Text.Wrap
        }

        LogosScrollView {
            id: permScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: permScroll.availableWidth
                spacing: Theme.spacing.medium

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Permission Profile")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }

                LogosText {
                    Layout.fillWidth: true
                    visible: !(root.permissionSettings.permissions && root.permissionSettings.permissions.length > 0)
                    text: root.selectedInstance.length > 0
                          ? qsTr("No configurable permissions declared for %1.").arg(root.selectedInstance)
                          : qsTr("Enter a module instance above to inspect its permission profile.")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textTertiary
                    wrapMode: Text.WordWrap
                }

                Repeater {
                    model: root.permissionSettings.permissions || []

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: permRow.implicitHeight + 2 * Theme.spacing.medium
                        color: Theme.palette.surface
                        radius: Theme.spacing.radiusMedium

                        RowLayout {
                            id: permRow
                            anchors.fill: parent
                            anchors.margins: Theme.spacing.medium
                            spacing: Theme.spacing.medium

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: Theme.spacing.tiny

                                LogosText {
                                    Layout.fillWidth: true
                                    text: modelData.permission || ""
                                    font.weight: Theme.typography.weightBold
                                    color: Theme.palette.text
                                    wrapMode: Text.WrapAnywhere
                                }

                                LogosText {
                                    Layout.fillWidth: true
                                    visible: (modelData.actions && modelData.actions.length > 0)
                                    text: qsTr("Actions: %1").arg((modelData.actions || []).join(", "))
                                    font.pixelSize: Theme.typography.secondaryText
                                    color: Theme.palette.textSecondary
                                    wrapMode: Text.WordWrap
                                }
                            }

                            LogosSwitch {
                                objectName: "permissions.toggle." + (modelData.permission || "")
                                checked: !!modelData.enabled
                                onToggled: root.togglePermission(modelData.permission, checked)
                            }
                        }
                    }
                }

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Active Capability Grants")
                    font.pixelSize: Theme.typography.secondaryText
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.textSecondary
                }

                LogosText {
                    Layout.fillWidth: true
                    visible: root.grants.length === 0
                    text: qsTr("No active grants returned by the capability authority.")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textTertiary
                    wrapMode: Text.WordWrap
                }

                Repeater {
                    model: root.grants

                    Rectangle {
                        Layout.fillWidth: true
                        implicitHeight: grantRow.implicitHeight + 2 * Theme.spacing.medium
                        color: Theme.palette.surface
                        radius: Theme.spacing.radiusMedium

                        RowLayout {
                            id: grantRow
                            anchors.fill: parent
                            anchors.margins: Theme.spacing.medium
                            spacing: Theme.spacing.medium

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.minimumWidth: 0
                                spacing: Theme.spacing.tiny

                                LogosText {
                                    Layout.fillWidth: true
                                    text: modelData.grant_id || modelData.id || qsTr("Grant")
                                    font.weight: Theme.typography.weightBold
                                    color: Theme.palette.text
                                    wrapMode: Text.WrapAnywhere
                                }

                                LogosText {
                                    Layout.fillWidth: true
                                    text: qsTr("Subject: %1").arg(modelData.subject || modelData.target || "")
                                    font.pixelSize: Theme.typography.secondaryText
                                    color: Theme.palette.textSecondary
                                    wrapMode: Text.WrapAnywhere
                                }
                            }

                            LogosButton {
                                objectName: "permissions.revoke." + (modelData.grant_id || modelData.id || "")
                                text: qsTr("Revoke")
                                compact: true
                                variant: LogosButton.Variant.Secondary
                                onClicked: root.revokeGrant(modelData.grant_id || modelData.id || "")
                            }
                        }
                    }
                }
            }
        }
    }
}

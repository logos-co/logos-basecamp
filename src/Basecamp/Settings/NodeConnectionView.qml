import QtQuick
import QtQuick.Layouts

import Logos.Controls
import Logos.Theme

Item {
    id: root
    objectName: "nodeConnectionView"

    property var api: typeof backend !== "undefined" ? backend : null
    property var nodeStatus: api && api.nodeStatus ? api.nodeStatus : ({})
    property string statusFeedback: ""
    property bool statusError: false

    function fill(template, values) {
        return template.replace(/%([1-9])/g, (match, n) => n <= values.length ? values[n - 1] : match);
    }

    function applyResult(res, okText) {
        if (res && res.ok) {
            statusError = false
            statusFeedback = okText
        } else {
            statusError = true
            statusFeedback = (res && res.error) ? res.error : qsTr("Failed to switch node connection.")
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Theme.spacing.large
        spacing: Theme.spacing.medium

        InspectorPanelHeader {
            Layout.fillWidth: true
            Layout.minimumWidth: 0
            title: qsTr("Node Connection")
            subtitle: qsTr("Choose between a managed local daemon, an external local session, or remote facades.")
            showReload: false
            visibleCount: 0
            totalCount: 0
        }

        LogosScrollView {
            id: nodeScroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true

            ColumnLayout {
                width: nodeScroll.availableWidth
                spacing: Theme.spacing.medium

                // Current connection summary card
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: statusCol.implicitHeight + 2 * Theme.spacing.medium
                    color: Theme.palette.surface
                    radius: Theme.spacing.radiusMedium

                    ColumnLayout {
                        id: statusCol
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.medium
                        spacing: Theme.spacing.tiny

                        LogosText {
                            objectName: "nodeConnection.modeValue"
                            Layout.fillWidth: true
                            text: root.fill(qsTr("Mode: %1 (%2)"), [
                                root.nodeStatus.mode || "managed",
                                root.nodeStatus.connected ? qsTr("Connected")
                                    : root.nodeStatus.waiting ? qsTr("Waiting for logosd") : qsTr("Disconnected")
                            ])
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.text
                            wrapMode: Text.WordWrap
                        }

                        LogosText {
                            Layout.fillWidth: true
                            visible: !!root.nodeStatus.remoteReadOnly
                            text: qsTr("Remote read-only mode: local filesystem and install actions are disabled.")
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.warning
                            wrapMode: Text.WordWrap
                        }

                        // BCP l.404, D27: a node with development trust is non-production and says so.
                        LogosText {
                            objectName: "nodeConnection.nonProduction"
                            Layout.fillWidth: true
                            visible: !!root.nodeStatus.nonProduction
                            text: qsTr("NON-PRODUCTION node: development trust is on, so packages signed with "
                                       + "development keys install and run. Do not keep funds or real data here.")
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.warning
                            wrapMode: Text.WordWrap
                        }

                        LogosText {
                            Layout.fillWidth: true
                            visible: !!(root.nodeStatus.sessionDir && root.nodeStatus.sessionDir.length > 0)
                            text: qsTr("Session: %1").arg(root.nodeStatus.sessionDir || "")
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.textSecondary
                            wrapMode: Text.WrapAnywhere
                        }

                        LogosText {
                            Layout.fillWidth: true
                            visible: !!(root.nodeStatus.version && root.nodeStatus.version.length > 0)
                            text: qsTr("Daemon: %1 (trust rev %2)")
                                .replace("%1", String(root.nodeStatus.version || ""))
                                .replace("%2", String(root.nodeStatus.trustRevision || 0))
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.textSecondary
                            wrapMode: Text.WordWrap
                        }
                    }
                }

                // Mode 1: Managed Local Node
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: managedCol.implicitHeight + 2 * Theme.spacing.medium
                    color: Theme.palette.surface
                    radius: Theme.spacing.radiusMedium

                    ColumnLayout {
                        id: managedCol
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.medium
                        spacing: Theme.spacing.small

                        LogosText {
                            Layout.fillWidth: true
                            text: qsTr("Managed Local Node")
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.text
                            wrapMode: Text.WordWrap
                        }

                        LogosText {
                            Layout.fillWidth: true
                            text: qsTr("Logos Basecamp starts and stops a local daemon automatically.")
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.textSecondary
                            wrapMode: Text.WordWrap
                        }

                        LogosButton {
                            objectName: "nodeConnection.managedButton"
                            Layout.fillWidth: true
                            Layout.maximumWidth: 220
                            text: qsTr("Use Managed Node")
                            compact: true
                            onClicked: if (root.api && root.api.connectManagedLocal) {
                                root.applyResult(root.api.connectManagedLocal(),
                                                 qsTr("Switched to Managed Local Node."))
                            }
                        }
                    }
                }

                // Mode 2: External Local logosd
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: externalCol.implicitHeight + 2 * Theme.spacing.medium
                    color: Theme.palette.surface
                    radius: Theme.spacing.radiusMedium

                    ColumnLayout {
                        id: externalCol
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.medium
                        spacing: Theme.spacing.small

                        LogosText {
                            Layout.fillWidth: true
                            text: qsTr("External Local Daemon")
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.text
                            wrapMode: Text.WordWrap
                        }

                        LogosTextField {
                            id: externalSessionField
                            objectName: "nodeConnection.externalSessionField"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            placeholderText: qsTr("Path to running daemon session directory")
                        }

                        LogosButton {
                            objectName: "nodeConnection.externalButton"
                            Layout.fillWidth: true
                            Layout.maximumWidth: 220
                            text: qsTr("Attach Session")
                            compact: true
                            onClicked: if (root.api && root.api.connectExternalLocal) {
                                root.applyResult(root.api.connectExternalLocal(externalSessionField.text),
                                                 qsTr("Attached to external local daemon."))
                            }
                        }
                    }
                }

                // Mode 3: Remote Facades (Mode T2-Remote)
                Rectangle {
                    Layout.fillWidth: true
                    implicitHeight: remoteCol.implicitHeight + 2 * Theme.spacing.medium
                    color: Theme.palette.surface
                    radius: Theme.spacing.radiusMedium

                    ColumnLayout {
                        id: remoteCol
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.medium
                        spacing: Theme.spacing.small

                        LogosText {
                            Layout.fillWidth: true
                            text: qsTr("Remote Node Facades")
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.text
                            wrapMode: Text.WordWrap
                        }

                        LogosTextField {
                            id: remoteEndpointField
                            objectName: "nodeConnection.remoteEndpointField"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            placeholderText: qsTr("host:port")
                        }

                        LogosTextField {
                            id: remoteNameField
                            objectName: "nodeConnection.remoteNameField"
                            Layout.fillWidth: true
                            Layout.minimumWidth: 0
                            placeholderText: qsTr("Remote node label (optional)")
                        }

                        LogosButton {
                            objectName: "nodeConnection.remoteButton"
                            Layout.fillWidth: true
                            Layout.maximumWidth: 220
                            text: qsTr("Connect Remote")
                            compact: true
                            onClicked: if (root.api && root.api.connectRemoteFacades) {
                                root.applyResult(
                                    root.api.connectRemoteFacades(remoteEndpointField.text,
                                                                  remoteNameField.text, ""),
                                    qsTr("Connected in remote facade mode."))
                            }
                        }
                    }
                }

                LogosText {
                    Layout.fillWidth: true
                    visible: root.statusFeedback.length > 0
                    text: root.statusFeedback
                    font.pixelSize: Theme.typography.secondaryText
                    color: root.statusError ? Theme.palette.error : Theme.palette.success
                    wrapMode: Text.WordWrap
                }
            }
        }
    }
}

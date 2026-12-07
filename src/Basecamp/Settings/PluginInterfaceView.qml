import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Logos.Theme
import Logos.Controls

Item {
    id: root
    objectName: "pluginInterfaceView"

    property string pluginName: ""
    property var methods: []
    property var events: []
    property string resultText: ""
    // The host's backend; a test gives its own.
    property var api: typeof backend !== "undefined" ? backend : null

    Component.onCompleted: { loadMethods(); loadEvents() }
    onPluginNameChanged: { loadMethods(); loadEvents() }

    function loadMethods() {
        if (pluginName.length > 0 && api) {
            let methodsJson = root.api.getCoreModuleMethods(pluginName)
            try {
                methods = JSON.parse(methodsJson)
            } catch (e) {
                methods = []
            }
        } else {
            // Cleared/reset: don't leave a previous plugin's data on screen.
            methods = []
            resultText = ""
        }
    }

    // An example for a parameter that isn't plain text (CBOR/CDDL & Qt types).
    function typeHint(type) {
        if (type === "bool") return "true or false"
        if (type === "quint64" || type === "uint64") return "unsigned integer"
        if (type === "qint64" || type === "int64") return "signed integer"
        if (type === "QByteArray" || type === "bstr") return "UTF-8 or hex bytes"
        if (type === "QStringList") return "[\"a\", \"b\"]"
        if (type === "QVariantList" || type === "QJsonArray" || type.startsWith("QList<")) return "[1, 2]"
        if (type === "QVariantMap" || type === "QJsonObject" || type.startsWith("QMap<")) return "{\"key\": 1}"
        return ""
    }

    function loadEvents() {
        if (pluginName.length > 0 && api) {
            let eventsJson = root.api.getCoreModuleEvents(pluginName)
            try {
                events = JSON.parse(eventsJson)
            } catch (e) {
                events = []
            }
        } else {
            events = []
        }
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: Theme.spacing.xlarge

        // Its way back is Settings' back row, over it.
        LogosText {
            Layout.fillWidth: true
            text: "Interface: " + root.pluginName
            font.pixelSize: Theme.typography.panelTitleText
            font.weight: Theme.typography.weightBold
            color: Theme.palette.text
            elide: Text.ElideRight
        }

        // Methods list
        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: Theme.palette.backgroundSecondary
            radius: Theme.spacing.radiusLarge
            border.color: Theme.palette.border
            border.width: Theme.size.borderWidth

            ColumnLayout {
                anchors.fill: parent
                anchors.margins: Theme.spacing.xlarge
                spacing: Theme.spacing.large

                LogosScrollView {
                    id: interfaceScroll
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true

                    ColumnLayout {
                        // Bind to the ScrollView's `availableWidth`, not
                        // `parent.width`: inside a Qt 6 ScrollView the latter
                        // resolves against the internal Flickable's contentItem,
                        // which can transiently collapse to 0 while a Repeater
                        // recreates delegates — snapping every `fillWidth` child
                        // to width 0 without always recovering. `availableWidth`
                        // is the stable public property (scrollbars included).
                        width: interfaceScroll.availableWidth
                        spacing: Theme.spacing.small

                        // ── Methods ──
                        LogosText {
                            text: "Methods"
                            font.pixelSize: Theme.typography.secondaryText
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.textSecondary
                            visible: root.methods.length > 0
                        }

                        Repeater {
                            model: root.methods

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: methodColumn.implicitHeight + 2 * Theme.spacing.medium
                                color: Theme.palette.surface
                                radius: Theme.spacing.radiusMedium

                                ColumnLayout {
                                    id: methodColumn
                                    readonly property string methodName: modelData.name || modelData
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacing.medium
                                    spacing: Theme.spacing.small

                                    RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacing.medium

                                        // The signature beside the name while
                                        // it fits, under it when it doesn't.
                                        Flow {
                                            id: methodTitle
                                            Layout.fillWidth: true
                                            spacing: Theme.spacing.medium

                                            LogosText {
                                                width: Math.min(implicitWidth, methodTitle.width)
                                                text: modelData.name || modelData
                                                font.weight: Theme.typography.weightBold
                                                color: Theme.palette.info
                                                elide: Text.ElideRight
                                            }

                                            LogosText {
                                                width: Math.min(implicitWidth, methodTitle.width)
                                                text: modelData.signature || ""
                                                font.pixelSize: Theme.typography.secondaryText
                                                // textTertiary is under 4.5:1 on the surface card.
                                                color: Theme.palette.textSecondary
                                                wrapMode: Text.WrapAnywhere
                                                visible: modelData.signature !== undefined
                                            }
                                        }

                                        LogosButton {
                                            objectName: "pluginInterface.call." + methodColumn.methodName
                                            text: "Call"
                                            compact: true
                                            variant: LogosButton.Variant.Primary

                                            onClicked: {
                                                let texts = []
                                                for (let i = 0; i < argRepeater.count; ++i)
                                                    texts.push(argRepeater.itemAt(i).text)
                                                root.resultText = root.api.callCoreModuleMethod(
                                                    root.pluginName, methodColumn.methodName,
                                                    JSON.stringify(modelData.parameters || []),
                                                    JSON.stringify(texts))
                                            }
                                        }
                                    }

                                    LogosText {
                                        text: modelData.description || ""
                                        font.pixelSize: Theme.typography.secondaryText
                                        color: Theme.palette.textSecondary
                                        wrapMode: Text.Wrap
                                        Layout.fillWidth: true
                                        visible: modelData.description !== undefined && modelData.description.length > 0
                                    }

                                    // One field per parameter, read as its type on Call.
                                    Repeater {
                                        id: argRepeater
                                        model: modelData.parameters || []

                                        ColumnLayout {
                                            id: arg
                                            required property var modelData
                                            required property int index
                                            readonly property string type: String(modelData.type || "")
                                            readonly property alias text: argField.text
                                            Layout.fillWidth: true
                                            spacing: Theme.spacing.tiny

                                            LogosText {
                                                Layout.fillWidth: true
                                                text: (modelData.name || ("argument " + (index + 1)))
                                                      + (arg.type ? " · " + arg.type : "")
                                                font.pixelSize: Theme.typography.secondaryText
                                                color: Theme.palette.textSecondary
                                                wrapMode: Text.WrapAnywhere
                                            }

                                            LogosTextField {
                                                id: argField
                                                Layout.fillWidth: true
                                                objectName: "pluginInterface.arg." + methodColumn.methodName + "." + index
                                                placeholderText: root.typeHint(arg.type)
                                            }
                                        }
                                    }
                                }
                            }
                        }

                        // Empty state
                        LogosText {
                            text: "No methods available for this plugin."
                            color: Theme.palette.textTertiary
                            Layout.fillWidth: true
                            horizontalAlignment: Text.AlignHCenter
                            wrapMode: Text.Wrap
                            Layout.topMargin: Theme.spacing.xxlarge
                            visible: root.methods.length === 0
                        }

                        // ── Events ──
                        LogosText {
                            text: "Events"
                            font.pixelSize: Theme.typography.secondaryText
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.textSecondary
                            Layout.topMargin: Theme.spacing.medium
                            visible: root.events.length > 0
                        }

                        Repeater {
                            model: root.events

                            Rectangle {
                                Layout.fillWidth: true
                                Layout.preferredHeight: eventColumn.implicitHeight + 2 * Theme.spacing.medium
                                color: Theme.palette.surface
                                radius: Theme.spacing.radiusMedium

                                ColumnLayout {
                                    id: eventColumn
                                    anchors.fill: parent
                                    anchors.margins: Theme.spacing.medium
                                    spacing: Theme.spacing.small

                                    // As a method's: beside the name, or under it.
                                    Flow {
                                        id: eventTitle
                                        Layout.fillWidth: true
                                        spacing: Theme.spacing.medium

                                        LogosText {
                                            width: Math.min(implicitWidth, eventTitle.width)
                                            text: modelData.name || modelData
                                            font.weight: Theme.typography.weightBold
                                            // Amber to distinguish events from the blue methods.
                                            color: Theme.palette.warning
                                            elide: Text.ElideRight
                                        }

                                        LogosText {
                                            width: Math.min(implicitWidth, eventTitle.width)
                                            text: modelData.signature || ""
                                            font.pixelSize: Theme.typography.secondaryText
                                            // textTertiary is under 4.5:1 on the surface card.
                                            color: Theme.palette.textSecondary
                                            wrapMode: Text.WrapAnywhere
                                            visible: modelData.signature !== undefined
                                        }
                                    }

                                    LogosText {
                                        text: modelData.description || ""
                                        font.pixelSize: Theme.typography.secondaryText
                                        color: Theme.palette.textSecondary
                                        wrapMode: Text.Wrap
                                        Layout.fillWidth: true
                                        visible: modelData.description !== undefined && modelData.description.length > 0
                                    }
                                }
                            }
                        }
                    }
                }

                // Result area
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 150
                    color: Theme.palette.surfaceRecessed
                    radius: Theme.spacing.radiusSmall
                    border.color: Theme.palette.border
                    border.width: Theme.size.borderWidth
                    visible: root.resultText.length > 0

                    ColumnLayout {
                        anchors.fill: parent
                        anchors.margins: Theme.spacing.medium
                        spacing: Theme.spacing.small

                        LogosText {
                            text: "Result:"
                            font.pixelSize: Theme.typography.secondaryText
                            font.weight: Theme.typography.weightBold
                            color: Theme.palette.textSecondary
                        }

                        LogosScrollView {
                            Layout.fillWidth: true
                            Layout.fillHeight: true
                            clip: true

                            TextArea {
                                objectName: "pluginInterface.result"
                                text: root.resultText
                                font.pixelSize: Theme.typography.secondaryText
                                font.family: Theme.typography.publicSans
                                color: Theme.palette.success
                                readOnly: true
                                wrapMode: Text.Wrap
                                background: Rectangle {
                                    color: "transparent"
                                }
                            }
                        }
                    }
                }
            }
        }
    }
}




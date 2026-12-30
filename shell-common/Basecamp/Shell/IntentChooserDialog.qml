import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import Logos.Controls
import Logos.Icons
import Logos.Theme
import Basecamp.Common

// Which app should handle this request?
//
// IT RETURNS A DECISION AND DOES NOT ROUTE — picking an entry calls back into
// the broker, which dispatches. That is what lets this be re-pointed at a
// runtime-supplied selection without touching anything that calls it.
//
// EVERY STRING HERE COMES FROM THE SHELL. `displayName` and `iconSource` are
// resolved by IntentRegistry through the same callables the sidebar uses, so a
// requesting app cannot influence how a provider is presented and nothing
// renderable crosses from the requester.
//
// Dismissal is a real answer: `cancelled`, distinct from `unavailable`, so an
// app can tell "the user said no" from "there was nobody to ask".
IntentDialog {
    id: root

    objectName: "intentChooserDialog"

    // ── Injected by the shell ───────────────────────────────────────────────
    property var displayNameLookup: function (name) { return name }
    property var detailsLookup:     function (name) { return ({}) }
    // Catalog packages that could service this intent and are not installed.
    property var installableLookup: function (intent) { return [] }

    // ── The request on screen. Read-only: openWith() is the only way in, so
    //    the four fields cannot drift out of step with each other. ───────────
    readonly property alias dispatchId:    d.dispatchId
    readonly property alias intentName:    d.intentName
    readonly property alias requesterName: d.requesterName
    readonly property alias providers:     d.providers

    // Read once at openWith, not bound: the catalog can refresh under a dialog
    // the user is reading, and a row appearing mid-decision is the same class
    // of problem as repointing a chooser.
    readonly property alias installable:   d.installable

    // moduleName of the row whose details are open, or "".
    readonly property alias expandedProvider: d.expanded

    function toggleDetails(moduleName) {
        d.expanded = (d.expanded === moduleName) ? "" : moduleName
    }

    // `dispatchId` is the BROKER's id for this request, never the requester's
    // own — that one never leaves its side.
    // `remember`: "once", "app" (this intent from this app) or "any" (from
    // any app).
    signal providerChosen(string dispatchId, string providerName, string remember)
    signal choiceCancelled(string dispatchId)

    // After the exit transition, however it closed: the slot is free.
    signal choiceClosed(string dispatchId)

    // Emitted AFTER choiceCancelled for the same dispatch: an uninstalled
    // package cannot be dispatched to, so the request ends before the install
    // begins. The user retries once it lands, exactly as on the
    // nothing-installed path.
    signal installRequested(string intent, string providerName)

    // One object, taken whole: the previous positional form was
    // (dispatchId, intent, requester, providers), three of them strings, so
    // transposing intent and requester produced a plausible-looking prompt
    // describing the wrong app.
    function openWith(request) {
        var r = request || ({})
        // Never repointed under the person deciding: the host queues the next.
        if (visible || d.dispatchId !== "") {
            console.warn("IntentChooserDialog: a chooser is already up; not replacing it with",
                         r.dispatchId)
            return
        }
        d.dispatchId    = r.dispatchId    || ""
        d.intentName    = r.intent        || ""
        d.requesterName = r.requesterName || ""
        d.providers     = r.providers     || []
        d.installable   = root.installableLookup(d.intentName) || []
        d.expanded      = ""
        // One app: preselected, so the button reads as consent. Several: none,
        // so nothing nudges the person toward one of them (not even last used).
        d.selected      = d.providers.length === 1 ? (d.providers[0].moduleName || "") : ""
        d.answered      = false
        d.remember      = "once"
        open()
    }

    // A withdrawal for a request that already ended must not shut whatever has
    // since taken the slot.
    function closeFor(dispatchId) {
        if (dispatchId !== d.dispatchId)
            return
        d.answered = true
        close()
    }

    // Escape, or any Dialog-managed dismissal. Something is blocked on an
    // answer, so silence is not an option.
    onClosed: {
        if (d.answered)
            d.answered = false
        else
            root.choiceCancelled(d.dispatchId)

        // However it closed, the request is over. Cleared here rather than in
        // closeFor() so it happens after the exit transition, and for every
        // path rather than just a withdrawal.
        const closedId = d.dispatchId
        d.dispatchId  = ""
        d.installable = []
        d.selected    = ""
        root.choiceClosed(closedId)
    }

    // One provider is not a choice. The broker sends it here anyway — see its
    // "ONE PROVIDER IS NOT A REASON TO SKIP THE USER" — but what it is asking
    // for then is consent, not a selection.
    title: d.providers.length === 1 ? qsTr("Use this app?")
                                    : qsTr("Choose an app")

    QtObject {
        id: d

        property string dispatchId: ""
        property string intentName: ""
        property string requesterName: ""
        property var    providers: []
        property var    installable: []

        // moduleName of the expanded row, or "". One at a time, so the dialog
        // cannot outgrow the screen on a long provider list.
        property string expanded: ""

        // Collapsed height of a provider row. The single number this layout is
        // built from — the header strip and the icon tile are both derived from
        // it, so changing it here moves everything together.
        readonly property int rowHeight: 56

        // Set before close() by anything that has already answered, so onClosed
        // does not send a second, contradictory `cancelled`.
        property bool answered: false

        // moduleName of the provider picked in the list, or "". Picking only
        // selects; the Open button is the answer (#612).
        property string selected: ""

        readonly property string selectedName: {
            for (var i = 0; i < d.providers.length; ++i)
                if (d.providers[i].moduleName === d.selected)
                    return d.nameFor(d.providers[i])
            return ""
        }

        // The provider list is built when the registry indexes the apps, which
        // can be before their names load; the shell's lookup is live, so ask it
        // whenever the entry still carries the module name (#612).
        function nameFor(entry) {
            const n = entry.displayName || ""
            if (n !== "" && n !== entry.moduleName)
                return n
            return root.displayNameLookup(entry.moduleName) || entry.moduleName
        }

        // One size for every provider icon. The tile adds its own touch margin
        // around this, so the row never squeezes it.
        readonly property int iconSize: 32

        // How long the choice lasts, as picked. Each provider says whether a
        // choice of it can be kept (`canRemember`, from the shell): never for
        // a link's request, nor for an app Basecamp can't tell apart from
        // another package under its name (#612).
        property string remember: "once"
        function canRememberFor(name) {
            for (var i = 0; i < d.providers.length; ++i)
                if (d.providers[i].moduleName === name)
                    return d.providers[i].canRemember === true
            return false
        }
        readonly property bool canRememberAny: {
            for (var i = 0; i < d.providers.length; ++i)
                if (d.providers[i].canRemember === true)
                    return true
            return false
        }
        // Picked, and one that can't be kept: only this time, and said so.
        readonly property bool selectedNotRemembered: d.selected !== "" && !d.canRememberFor(d.selected)
        readonly property string rememberShown: d.selectedNotRemembered ? "once" : d.remember

        // Human phrasing for the shell's own capabilities. Anything else falls
        // back to the raw name rather than inventing wording for a capability
        // the shell does not define.
        readonly property var intentLabels: ({
            "basecamp.repositories.manage": qsTr("manage package repositories"),
            "basecamp.settings.open":       qsTr("open Settings"),
            "basecamp.apps.open":           qsTr("open the App Manager"),
            "basecamp.apps.launch":         qsTr("open an app"),
            "basecamp.packages.open":       qsTr("open the Package Manager")
        })

        readonly property string intentLabel:
            intentLabels[d.intentName] !== undefined ? intentLabels[d.intentName]
                                                     : d.intentName

        function answer(providerName) {
            d.answered = true
            root.providerChosen(d.dispatchId, providerName, d.canRememberFor(providerName) ? d.remember : "once")
            root.close()
        }

        function cancel() {
            d.answered = true
            root.choiceCancelled(d.dispatchId)
            root.close()
        }

        // Answer FIRST, then ask for the install. Both, in that order: the
        // broker is holding a request that nothing here can service, and
        // leaving it open across a download would give AwaitingChoice — which
        // has no deadline, because a human is deciding — a transfer to cover.
        function installInstead(moduleName) {
            // Read BEFORE close(): onClosed can run inside it, and it clears
            // the request state.
            const dispatch = d.dispatchId
            const intent   = d.intentName

            // close() first, unlike cancel(): installRequested runs straight
            // through the shell into the install dialog's open(), so emitting
            // before closing leaves two modal popups up with the outgoing one
            // closing second. answered suppresses onClosed either way.
            d.answered = true
            root.close()
            root.choiceCancelled(dispatch)
            root.installRequested(intent, moduleName)
        }

    }

    rightActions: [
        LogosButton {
            objectName: "intentChooserCancel"
            text: qsTr("Cancel")
            onClicked: d.cancel()
        },
        // The answer. A row only selects (#612), so the person picks the app,
        // then how long the choice lasts, then confirms, and the button names
        // the app it will open. Disabled until something is selected; with one
        // provider that one is preselected.
        LogosButton {
            objectName: "intentChooserConfirm"
            text: d.selectedName !== "" ? qsTr("Open in %1").arg(d.selectedName) : qsTr("Open")
            variant: LogosButton.Variant.Primary
            visible: d.providers.length > 0
            enabled: d.selected !== ""
            onClicked: d.answer(d.selected)
        }
    ]

    contentItem: ColumnLayout {
        spacing: Theme.spacing.medium

        LogosText {
            Layout.fillWidth: true
            text: root.displayNameLookup(d.requesterName)
                  + qsTr(" wants to ") + d.intentLabel + "."
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.textSecondary
            wrapMode: Text.Wrap
        }

        // The display name above is whatever its author typed — 
        // a package called evil_ui may ship `"display_name": "Wallet"` 
        // — and this line is the only thing that says otherwise.
        LogosText {
            Layout.fillWidth: true
            text: d.requesterName
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.textSubtle
            elide: Text.ElideRight
            visible: d.requesterName !== ""
                     && root.displayNameLookup(d.requesterName) !== d.requesterName
        }

        LogosText {
            objectName: "intentChooserOnlyProvider"
            Layout.fillWidth: true
            visible: d.providers.length === 1
            text: qsTr("Only %1 can answer this.").arg(d.selectedName)
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.textSecondary
            wrapMode: Text.Wrap
        }

        // Who signed the package asking, as Details says for each app below.
        InstallTrustLine {
            objectName: "intentRequesterTrust"
            Layout.fillWidth: true
            verdict: d.requesterName !== "" ? root.detailsLookup(d.requesterName).trust : undefined
        }

        LogosListView {
            objectName: "intentChooserProviders"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 240)
            model: d.providers
            interactive: contentHeight > height

            spacing: Theme.spacing.small

            // One card per provider: the row and its Details share the
            // frame, and the selected tint covers both (#612).
            delegate: Item {
                id: card
                width: ListView.view.width
                implicitHeight: row.implicitHeight

                LogosFrame {
                    anchors.fill: parent
                    padding: 0
                }

                LogosItemDelegate {
                    id: row
                    anchors.fill: parent

                    readonly property bool expanded: d.expanded === modelData.moduleName
                    readonly property var facts:
                        row.expanded ? root.detailsLookup(modelData.moduleName) : ({})
                    // Resolved by the shell alongside the rest of the facts; the
                    // dialog does not turn a catalog URL into anything.
                    readonly property var source: ({
                        label: row.facts.repositoryLabel || "",
                        link:  row.facts.repositoryLink || ""
                    })

                    objectName: "intentProvider_" + modelData.moduleName
                    readonly property int headerHeight:
                        d.rowHeight - row.topPadding - row.bottomPadding

                    implicitHeight: row.expanded ? d.rowHeight + facts_.implicitHeight
                                                 : d.rowHeight
                    radius: Theme.spacing.radiusSmall
                    highlighted: d.selected === modelData.moduleName
                    onClicked: d.selected = modelData.moduleName

                    contentItem: ColumnLayout {
                        spacing: Theme.spacing.tiny

                        RowLayout {
                            id: headerRow

                            Layout.fillWidth: true
                            Layout.preferredHeight: row.headerHeight
                            spacing: Theme.spacing.small

                            LogosTile {
                                objectName: "intentProviderIcon_" + modelData.moduleName
                                Layout.preferredWidth: implicitWidth
                                Layout.preferredHeight: implicitHeight
                                Layout.alignment: Qt.AlignVCenter
                                label: d.nameFor(modelData)
                                source: modelData.iconSource || ""
                                tileSize: d.iconSize
                                interactive: false
                            }

                            ColumnLayout {
                                Layout.fillWidth: true
                                Layout.alignment: Qt.AlignVCenter
                                spacing: 0

                                LogosText {
                                    objectName: "intentProviderName_" + modelData.moduleName
                                    Layout.fillWidth: true
                                    text: d.nameFor(modelData)
                                    font.pixelSize: Theme.typography.primaryText
                                    color: Theme.palette.text
                                    elide: Text.ElideRight
                                }

                                LogosText {
                                    Layout.fillWidth: true
                                    text: modelData.moduleName
                                    font.pixelSize: Theme.typography.secondaryText
                                    color: Theme.palette.textSubtle
                                    elide: Text.ElideRight
                                    visible: d.nameFor(modelData) !== modelData.moduleName
                                }
                            }

                            LogosLink {
                                objectName: "intentProviderDetails_" + modelData.moduleName
                                text: row.expanded ? qsTr("Hide") : qsTr("Details")
                                underline: false
                                Layout.alignment: Qt.AlignVCenter
                                onActivated: root.toggleDetails(modelData.moduleName)
                            }
                        }

                        // What the user needs to judge "should this app get this
                        // capability", and nothing else. Every field is resolved
                        // shell-side; the provider contributes none of it.
                        Item {
                            id: facts_

                            objectName: "intentProviderFacts_" + modelData.moduleName
                            Layout.fillWidth: true
                            Layout.leftMargin: Theme.spacing.medium
                            Layout.bottomMargin: Theme.spacing.small
                            visible: row.expanded
                            implicitWidth: factsColumn.implicitWidth
                            implicitHeight: factsColumn.implicitHeight

                            // Absorbs clicks, so reading the panel cannot choose the
                            // provider by accident. The row around it stays live.
                            MouseArea {
                                anchors.fill: parent
                                acceptedButtons: Qt.AllButtons
                                onClicked: function (mouse) { mouse.accepted = true }
                            }

                            ColumnLayout {
                                id: factsColumn

                                anchors.fill: parent
                                spacing: Theme.spacing.tiny

                                Rectangle {
                                    Layout.fillWidth: true
                                    Layout.preferredHeight: Theme.size.borderWidth
                                    Layout.bottomMargin: Theme.spacing.tiny
                                    color: Theme.palette.border
                                }

                                InstallTrustLine {
                                    objectName: "intentProviderTrust_" + modelData.moduleName
                                    Layout.fillWidth: true
                                    verdict: row.facts.trust
                                }

                                Repeater {
                                    model: [
                                        { label: qsTr("Package"), value: modelData.moduleName },
                                        { label: qsTr("Version"), value: row.facts.version || "" },
                                        { label: qsTr("Install"), value: row.facts.installType || "" }
                                    ]

                                    delegate: RowLayout {
                                        Layout.fillWidth: true
                                        spacing: Theme.spacing.small
                                        visible: modelData.value !== ""

                                        LogosText {
                                            Layout.preferredWidth: 64
                                            text: modelData.label
                                            font.pixelSize: Theme.typography.secondaryText
                                            color: Theme.palette.textSubtle
                                        }

                                        LogosText {
                                            Layout.fillWidth: true
                                            text: modelData.value
                                            font.pixelSize: Theme.typography.secondaryText
                                            color: Theme.palette.textSecondary
                                            elide: Text.ElideRight
                                        }
                                    }
                                }

                                // Pulled out of the fact rows above because it is the
                                // one value a user acts on elsewhere: they open it. A
                                // catalog URL was here before, which for anything on
                                // GitHub meant raw.githubusercontent.com/<path> — not
                                // a page, not readable, and elided to a stub besides.
                                RowLayout {
                                    objectName: "intentProviderSource_" + modelData.moduleName
                                    Layout.fillWidth: true
                                    spacing: Theme.spacing.small
                                    visible: row.source.link !== ""

                                    LogosText {
                                        Layout.preferredWidth: 64
                                        Layout.alignment: Qt.AlignTop
                                        text: qsTr("From")
                                        font.pixelSize: Theme.typography.secondaryText
                                        color: Theme.palette.textSubtle
                                    }

                                    LogosSelectableText {
                                        objectName: "intentProviderSourceLink_" + modelData.moduleName
                                        Layout.fillWidth: true
                                        text: row.source.link
                                        font.pixelSize: Theme.typography.secondaryText
                                        color: Theme.palette.textSecondary
                                        wrapMode: TextEdit.WrapAnywhere
                                        persistentSelection: true
                                    }

                                    LogosCopyButton {
                                        objectName: "intentProviderSourceCopy_" + modelData.moduleName
                                        Layout.alignment: Qt.AlignTop
                                        value: row.source.link
                                        size: 20
                                        iconSize: 14
                                    }
                                }

                                LogosText {
                                    Layout.fillWidth: true
                                    text: row.facts.description || ""
                                    font.pixelSize: Theme.typography.secondaryText
                                    color: Theme.palette.textSubtle
                                    wrapMode: Text.Wrap
                                    maximumLineCount: 3
                                    elide: Text.ElideRight
                                    visible: text !== ""
                                }
                            }
                        }
                    }
                }
            }
        }

        // ── Remember (#612) ────────────────────────────────────────────────
        //
        // Between the list and the Open button: pick the app, then how long
        // the choice lasts, then confirm. Every intent gets all three, since
        // whether one moves value can't be told from its name; the person
        // decides. Offered when some provider can be remembered (never for a
        // link); the options follow the one selected.
        ColumnLayout {
            objectName: "intentChooserRemember"
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing.small
            visible: d.canRememberAny
            spacing: 0

            Repeater {
                model: [
                    { key: "once", text: qsTr("Use only this time") },
                    { key: "app",  text: qsTr("Always for this intent when requested by this app") },
                    { key: "any",  text: qsTr("Always for this intent when requested by any app") }
                ]

                // The label is its own text so it wraps on a phone rather than
                // lose the end of the sentence; tapping it picks the option too.
                delegate: RowLayout {
                    id: option
                    required property var modelData
                    Layout.fillWidth: true
                    spacing: 0

                    LogosRadioButton {
                        objectName: "intentChooserRemember_" + option.modelData.key
                        Accessible.name: option.modelData.text
                        enabled: !d.selectedNotRemembered
                        checked: d.rememberShown === option.modelData.key
                        onClicked: d.remember = option.modelData.key
                    }
                    LogosText {
                        Layout.fillWidth: true
                        enabled: !d.selectedNotRemembered
                        text: option.modelData.text
                        font.pixelSize: Theme.typography.primaryText
                        color: enabled ? Theme.palette.text : Theme.palette.textSubtle
                        wrapMode: Text.Wrap

                        TapHandler { onTapped: d.remember = option.modelData.key }
                    }
                }
            }

            LogosText {
                objectName: "intentChooserNotRemembered"
                Layout.fillWidth: true
                visible: d.selectedNotRemembered
                text: qsTr("Basecamp can't confirm who published %1, so this choice can't be remembered.")
                          .arg(d.selectedName)
                font.pixelSize: Theme.typography.secondaryText
                color: Theme.palette.textSecondary
                wrapMode: Text.Wrap
            }
        }

        // ── Not installed ──────────────────────────────────────────────────
        //
        // The catalog knows packages that could service this too. With none
        // installed the shell already offers them; with one installed it used
        // to show nothing, so "the only app that can do this" and "the only one
        // you have" looked identical — and no other screen surfaces what a
        // package provides.
        //
        // A SECTION, not more rows in the list above. These do the opposite
        // thing: choosing one ends this request rather than servicing it, and
        // two rows that look alike and diverge like that is a trap. Hence the
        // heading, and "Install…" rather than a bare clickable row.
        LogosText {
            objectName: "intentChooserInstallableHeader"
            Layout.fillWidth: true
            Layout.topMargin: Theme.spacing.small
            visible: d.installable.length > 0
            text: qsTr("Not installed")
            font.pixelSize: Theme.typography.secondaryText
            color: Theme.palette.textSubtle
        }

        LogosListView {
            objectName: "intentChooserInstallable"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, 2 * d.rowHeight)
            visible: d.installable.length > 0
            model: d.installable
            interactive: contentHeight > height

            delegate: LogosItemDelegate {
                width: ListView.view.width
                objectName: "intentInstallable_" + modelData.moduleName
                implicitHeight: d.rowHeight
                radius: Theme.spacing.radiusSmall

                // Deliberately inert. The row carries no onClicked because the
                // action it would trigger is not the one the rows above take.
                contentItem: RowLayout {
                    id: installableRow

                    spacing: Theme.spacing.small

                    LogosTile {
                        objectName: "intentInstallableIcon_" + modelData.moduleName

                        Layout.preferredWidth: implicitWidth
                        Layout.preferredHeight: implicitHeight
                        Layout.alignment: Qt.AlignVCenter
                        label: modelData.displayName || modelData.moduleName
                        tileSize: d.iconSize
                        interactive: false
                    }

                    ColumnLayout {
                        Layout.fillWidth: true
                        Layout.alignment: Qt.AlignVCenter
                        spacing: 0

                        LogosText {
                            Layout.fillWidth: true
                            text: modelData.displayName || modelData.moduleName
                            font.pixelSize: Theme.typography.primaryText
                            color: Theme.palette.text
                            elide: Text.ElideRight
                        }

                        LogosText {
                            objectName: "intentInstallableSubtitle_" + modelData.moduleName
                            Layout.fillWidth: true
                            text: modelData.repositoryLabel
                                  ? modelData.moduleName + " · " + modelData.repositoryLabel
                                  : modelData.moduleName
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.textSubtle
                            elide: Text.ElideRight
                        }
                    }

                    // The ellipsis is doing work: something else follows, and
                    // what follows is not this request being serviced.
                    LogosLink {
                        objectName: "intentInstallableAction_" + modelData.moduleName
                        text: qsTr("Install…")
                        underline: false
                        Layout.alignment: Qt.AlignVCenter
                        onActivated: d.installInstead(modelData.moduleName)
                    }
                }
            }
        }
    }
}

pragma ComponentBehavior: Bound

import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import QtQuick.Dialogs

import Logos.Controls
import Logos.Theme

// Settings → Appearance. Pick a theme, add your own theme.json (checked, and
// tried before it is used), or remove one you added, and pick how big
// controls are. A theme you added is offered to try each time it is picked
// until you use it; built-in ones, and added ones used before, switch at
// once. Notices are for problems; what went well is a toast.
Item {
    id: root

    // Answered by showCheckResult().
    signal checkRequested(url file)
    // `replacing`: the installed theme the person agreed to replace, else "".
    // Answered by showInstallResult().
    signal installRequested(url file, string replacing)
    // Switch to a theme and save it.
    signal selectRequested(string themeId)
    // Switch to a theme without saving it: trying one, or going back.
    signal previewRequested(string themeId)
    signal removeRequested(string themeId)
    // Remember an added theme as used, or as not tried yet (a new version):
    // answered through `usedThemes`.
    signal usedRequested(string themeId, bool used)
    // One of Theme.densities, or "" to follow the device.
    signal densityRequested(string density)

    // The theme a safe start set aside, shown as Dark this time:
    // { id, reason: "asked" | "unfinished" }, or null.
    property var setAside: null
    // The theme kept: the theme manager's `saved`, whatever is being tried.
    property string savedTheme: "dark"
    // Ids of the added themes used before: picked again, they switch at once.
    property var usedThemes: []
    // How long a new theme is tried before going back.
    property int trialSeconds: 15

    // Logos::ThemeManager's densityChoice ("" for Automatic) and
    // defaultDensity, what Automatic is on this device.
    property string densityChoice: ""
    property string defaultDensity: "comfortable"
    // The slider's steps, smallest first: the design system's densities.
    property var densities: Theme.densities

    // A theme file chosen to add, as the file dialog hands it over: checked
    // first, and answered by showCheckResult().
    function chooseFile(file) {
        d.checkingFile = file
        d.checking = true
        root.checkRequested(file)
    }

    // `result` is Logos::ThemeManager::check()'s { ok, id, name, author,
    // replaces, errors, warnings }: installed at once unless it would
    // replace one, which is asked first.
    function showCheckResult(file, result) {
        // Only the answer to the file this view asked about.
        if (!d.checking || String(file) !== String(d.checkingFile))
            return
        d.checking = false
        if (!result.ok) {
            d.showNotice(LogosNotice.Error, qsTr("That file isn't a valid theme"),
                         result.errors.join("\n"))
        } else if (result.replaces.length > 0) {
            d.pendingReplace = { file: file, id: result.id, name: result.name,
                                 author: result.author, replaces: result.replaces }
            replaceDialog.open()
        } else {
            root.installRequested(file, "")
        }
    }

    // `result` is Logos::ThemeManager::install()'s
    // { ok, id, name, errors, warnings }. A theme added, or a new version of
    // one, isn't tried yet: a dialog offers to try it. One replaced while
    // shown is shown as it is now: there is nothing to try.
    function showInstallResult(result) {
        if (!result.ok) {
            d.showNotice(LogosNotice.Error, qsTr("That file isn't a valid theme"),
                         result.errors.join("\n"))
            return
        }
        // Added during a trial (the file picker doesn't block the page): the
        // trial ends first, as Not now, so it is judged against what shows then.
        if (d.trial)
            d.endTrial(false)
        // A new version of the theme in use stays used: it is shown as it is.
        if (result.id !== Theme.currentTheme || result.id !== root.savedTheme)
            root.usedRequested(result.id, false)
        if (result.id !== Theme.currentTheme)
            d.offer(result.id, result.name, result.warnings, true)
        else if (result.warnings.length > 0)
            d.showNotice(LogosNotice.Warning,
                         qsTr("Added “%1”, but some of it was ignored").arg(result.name),
                         result.warnings.join("\n"))
        else
            d.showToast(qsTr("Added “%1”").arg(result.name), qsTr("Basecamp shows it now."))
    }

    // `result` is Logos::ThemeManager::remove()'s { ok, id, name, errors }.
    function showRemoveResult(result) {
        if (result.ok) {
            root.usedRequested(result.id, false)
            d.showToast(qsTr("Removed “%1”").arg(result.name),
                        d.removedWasCurrent ? qsTr("Switched back to Dark.")
                                            : qsTr("It's no longer in your themes."))
        } else {
            d.showNotice(LogosNotice.Error, qsTr("Couldn't remove the theme"),
                         result.errors.join("\n"))
        }
    }

    QtObject {
        id: d

        // Theme.themeInfo entries in Theme.themeNames order: Dark first.
        readonly property var themes: Theme.themeNames.map(id => Theme.themeInfo[id])

        // A theme's own colour for `token`, Dark's where the theme leaves it out.
        // Read per row for the swatch, so any theme, not only the current one.
        function themeColour(id, token) {
            return ThemeRegistry.paletteOf(id)[token]
        }

        // The step shown: the saved density, or the device's while it
        // follows the device.
        readonly property int densityStep: Math.max(0, root.densities.indexOf(root.densityChoice || root.defaultDensity))

        // A density Basecamp has no name for yet shows as it is.
        readonly property var densityNames: ({
            compact: qsTr("Compact"),
            comfortable: qsTr("Comfortable"),
            touch: qsTr("Touch")
        })
        function densityName(density) {
            return densityNames[density] ?? density
        }

        function requestStep(step) {
            const density = root.densities[Math.round(step)]
            if (density !== root.densityChoice)
                root.densityRequested(density)
        }

        // The preview is a picture of the size: Tab and screen readers pass
        // its controls by.
        function skipFocus(item) {
            if (item.focusPolicy !== undefined)
                item.focusPolicy = Qt.NoFocus
            item.activeFocusOnTab = false
            item.Accessible.ignored = true
            for (let i = 0; i < item.children.length; ++i)
                skipFocus(item.children[i])
        }

        // The theme the remove dialog asks about.
        property var pendingRemove: null
        property bool removedWasCurrent: false
        // A file chosen is read in the background (its picture can take a
        // moment); said so only past `busyDelay`, so a quick read doesn't flash.
        property bool checking: false
        property url checkingFile
        property bool slow: false
        onCheckingChanged: {
            slow = false
            if (checking)
                busyDelay.restart()
            else
                busyDelay.stop()
        }
        // Removing the saved theme saves Dark: a change on screen unless
        // Dark is shown already, as after a safe start.
        function removesShown(id) {
            return id === root.savedTheme && Theme.currentTheme !== "dark"
        }

        property int resultSeverity: LogosNotice.Info
        property string resultTitle: ""
        property string resultMessage: ""

        // `shown` is set, not bound: closing a notice sets it (LogosNotice).
        function showNotice(severity, title, message) {
            resultSeverity = severity
            resultTitle = title
            resultMessage = message
            resultNotice.shown = true
        }
        function hideNotice() {
            resultNotice.shown = false
        }

        // The theme the dialog offers to try: { id, name, warnings, added },
        // `added` when it was just added, else picked from the list; or null.
        property var offered: null
        // The theme the replace dialog asks about.
        property var pendingReplace: null

        // A theme being tried: { id, name, before }, `before` the theme shown
        // until then, which it goes back to unless kept.
        property var trial: null
        // The trial the dialog shows, kept until the next offer: a sheet
        // sliding away still shows the trial, not the offer.
        property var shownTrial: null
        property int secondsLeft: 0

        function nameOf(id) {
            const info = Theme.themeInfo[id]
            return info ? info.name : id
        }

        // Built-in themes, the saved one and added ones used before.
        function isUsed(id) {
            const info = Theme.themeInfo[id]
            return !info || info.builtin || id === root.savedTheme || root.usedThemes.indexOf(id) >= 0
        }

        // A row picked: switched to at once if used before, else offered to
        // try; the theme set aside at start is tried again.
        function pick(id) {
            if (setAsideNotice.shown && id === setAsideNotice.themeId)
                tryAgain(id)
            else if (isUsed(id))
                root.selectRequested(id)
            else
                offer(id, nameOf(id), [], false)
        }

        function offer(id, name, warnings, added) {
            hideNotice()
            offered = { id: id, name: name, warnings: warnings, added: added }
            shownTrial = null
            trialDialog.open()
        }

        // From the offer, which the dialog turns into the trial.
        function startTrial(id, name) {
            trial = { id: id, name: name, before: Theme.currentTheme }
            shownTrial = trial
            secondsLeft = root.trialSeconds
            hideNotice()
            root.previewRequested(id)
            trialTimer.restart()
        }

        // After a safe start, as a trial: one that can't be used goes back to
        // Dark by itself.
        function tryAgain(id) {
            offered = null
            startTrial(id, nameOf(id))
            trialDialog.open()
        }

        // Used, it is saved and switches at once from then on; not, it stays
        // in the list, still to try.
        function endTrial(use) {
            const t = trial
            trial = null
            trialTimer.stop()
            trialDialog.close()
            if (use) {
                root.selectRequested(t.id)
                root.usedRequested(t.id, true)
            } else {
                root.previewRequested(t.before)
            }
        }

        // Not wanted after all: back to the theme from before, then removed.
        // Nothing to confirm: it was just seen, and its file can add it again.
        function removeTried() {
            const t = trial
            removedWasCurrent = removesShown(t.id)
            endTrial(false)
            root.removeRequested(t.id)
        }

        function showToast(title, message) {
            hideNotice()
            toast.show(title, message)
        }
    }

    // Ends with its theme shown no longer: picked or removed meanwhile.
    Connections {
        target: Theme
        function onCurrentThemeChanged() {
            if (d.trial && Theme.currentTheme !== d.trial.id) {
                d.trial = null
                trialTimer.stop()
                trialDialog.close()
            }
        }
    }

    Timer {
        id: trialTimer
        interval: 1000
        repeat: true
        onTriggered: {
            d.secondsLeft -= 1
            if (d.secondsLeft <= 0)
                d.endTrial(false)
        }
    }

    FileDialog {
        id: fileDialog
        objectName: "appearance.fileDialog"
        title: qsTr("Choose a theme file")
        modality: Qt.NonModal
        nameFilters: [qsTr("Logos theme (*.json)")]
        onAccepted: root.chooseFile(selectedFile)
    }

    Timer {
        id: busyDelay
        objectName: "appearance.busyDelay"
        interval: 300
        onTriggered: d.slow = true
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

            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    Layout.fillWidth: true
                    text: qsTr("Appearance")
                    font.pixelSize: Theme.typography.panelTitleText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.text
                    wrapMode: Text.Wrap
                }
                LogosText {
                    text: qsTr("Choose a theme, or add your own theme file.")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }

            // While Dark is shown and the theme set aside is still the one
            // saved: answered by its buttons or by picking a theme.
            LogosNotice {
                id: setAsideNotice
                objectName: "appearance.setAsideNotice"
                readonly property string themeId: root.setAside ? root.setAside.id : ""
                Layout.fillWidth: true
                shown: themeId.length > 0 && root.savedTheme === themeId && Theme.currentTheme === "dark"
                       && Theme.themeInfo[themeId] !== undefined
                severity: LogosNotice.Warning
                title: qsTr("Basecamp started in Dark")
                message: root.setAside && root.setAside.reason === "asked"
                         ? qsTr("It was started with --dark-theme or LOGOS_DARK_THEME=1. “%1” is still your theme.").arg(d.nameOf(themeId))
                         : qsTr("It didn't finish starting last time, with “%1”. That is still your theme.").arg(d.nameOf(themeId))
                titleItem.textFormat: Text.PlainText
                messageItem.textFormat: Text.PlainText
                actions: [
                    LogosButton {
                        objectName: "appearance.setAsideNotice.use"
                        text: qsTr("Use “%1” again").arg(d.nameOf(setAsideNotice.themeId))
                        variant: LogosButton.Variant.Primary
                        onClicked: d.tryAgain(setAsideNotice.themeId)
                    },
                    // Dark is shown, so its row can't be picked to keep it.
                    LogosButton {
                        objectName: "appearance.setAsideNotice.keepDark"
                        text: qsTr("Keep Dark")
                        onClicked: root.selectRequested("dark")
                    }
                ]
            }

            // One row per theme: pick with the radio, remove the ones you added.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                Repeater {
                    model: d.themes
                    delegate: ThemeListDelegate {
                        id: themeRow
                        required property var modelData
                        Layout.fillWidth: true
                        themeId: themeRow.modelData.id
                        name: themeRow.modelData.name
                        author: themeRow.modelData.author
                        builtin: themeRow.modelData.builtin
                        current: themeRow.modelData.id === Theme.currentTheme
                        background: d.themeColour(themeRow.modelData.id, "background")
                        accent: d.themeColour(themeRow.modelData.id, "primary")
                        onSelectRequested: d.pick(themeRow.themeId)
                        onRemoveRequested: {
                            d.pendingRemove = themeRow.modelData
                            removeDialog.open()
                        }
                    }
                }
            }

            RowLayout {
                spacing: Theme.spacing.medium

                LogosButton {
                    id: addButton
                    objectName: "appearance.addButton"
                    readonly property bool busy: d.checking && d.slow
                    text: busy ? qsTr("Reading the theme…") : qsTr("Add custom theme…")
                    enabled: !busy
                    variant: LogosButton.Variant.Primary
                    onClicked: if (!d.checking) fileDialog.open()
                }

                LogosSpinner {
                    objectName: "appearance.addSpinner"
                    visible: addButton.busy
                    running: visible
                }
            }

            // Errors and warnings quote keys from the file: keep them plain text.
            LogosNotice {
                id: resultNotice
                objectName: "appearance.resultNotice"
                Layout.fillWidth: true
                shown: false
                closable: true
                severity: d.resultSeverity
                title: d.resultTitle
                message: d.resultMessage
                titleItem.textFormat: Text.PlainText
                messageItem.textFormat: Text.PlainText
                onDismissed: d.resultTitle = ""
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.size.borderWidth
                color: Theme.palette.borderSubtle
            }

            // Density: a preview at the size in use, whether it follows the
            // device, and the size when it doesn't.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.medium

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny

                    LogosText {
                        objectName: "appearance.densityTitle"
                        Layout.fillWidth: true
                        wrapMode: Text.Wrap
                        text: qsTr("Density")
                        font.pixelSize: Theme.typography.subtitleText
                        font.weight: Theme.typography.weightMedium
                        color: Theme.palette.text
                    }
                    LogosText {
                        Layout.fillWidth: true
                        wrapMode: Text.WordWrap
                        text: qsTr("How big buttons, fields and rows are, in Basecamp and in every app. The preview shows the size you pick.")
                        font.pixelSize: Theme.typography.secondaryText
                        color: Theme.palette.textSecondary
                    }
                }

                LogosFrame {
                    objectName: "appearance.densityPreviewFrame"
                    Layout.fillWidth: true
                    Accessible.role: Accessible.Graphic
                    Accessible.name: qsTr("Preview of the size")

                    Item {
                        id: densityPreview
                        objectName: "appearance.densityPreview"
                        // As wide as the frame, which is as wide as the page.
                        anchors.fill: parent
                        implicitHeight: previewColumn.implicitHeight
                        Component.onCompleted: d.skipFocus(densityPreview)

                        ColumnLayout {
                            id: previewColumn
                            anchors.fill: parent
                            spacing: Theme.spacing.small

                            LogosText {
                                text: qsTr("Preview")
                                font.pixelSize: Theme.typography.secondaryText
                                color: Theme.palette.textTertiary
                            }
                            LogosSearchBar {
                                Layout.fillWidth: true
                                placeholderText: qsTr("Search apps")
                            }
                            LogosListRow {
                                Layout.fillWidth: true
                                title: qsTr("Wallet")
                                subtitle: qsTr("Send and receive tokens")
                                value: qsTr("1.2 ETH")
                            }
                            LogosListRow {
                                Layout.fillWidth: true
                                title: qsTr("Notifications")
                                subtitle: qsTr("Show a banner for new messages")
                                accessory: LogosSwitch {
                                    objectName: "appearance.densityPreviewSwitch"
                                    checked: true
                                }
                            }
                            LogosListRow {
                                Layout.fillWidth: true
                                title: qsTr("Storage")
                                subtitle: qsTr("3 of 10 GB used")
                            }
                            // On the right; on the narrowest page they give a little.
                            RowLayout {
                                Layout.fillWidth: true
                                spacing: Theme.spacing.small
                                Item { Layout.fillWidth: true }
                                LogosButton {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: implicitWidth
                                    text: qsTr("Cancel")
                                }
                                LogosButton {
                                    Layout.fillWidth: true
                                    Layout.maximumWidth: implicitWidth
                                    text: qsTr("Install")
                                    variant: LogosButton.Variant.Primary
                                }
                            }
                        }

                        // Nothing in it is clicked or hovered; the page still scrolls.
                        MouseArea {
                            objectName: "appearance.densityPreviewBlocker"
                            anchors.fill: parent
                            hoverEnabled: true
                            acceptedButtons: Qt.AllButtons
                            // An arrow over the controls' pointing hands and
                            // I-beams. A handler's: a MouseArea never sets its
                            // default Qt.ArrowCursor.
                            HoverHandler {
                                objectName: "appearance.densityPreviewCursor"
                                cursorShape: Qt.ArrowCursor
                            }
                        }
                    }
                }

                LogosListRow {
                    objectName: "appearance.densityMatchDevice"
                    Layout.fillWidth: true
                    title: qsTr("Match this device")
                    subtitle: qsTr("Comfortable on a computer, Touch on phones and tablets")
                    subtitleWraps: true
                    accessory: LogosSwitch {
                        id: matchSwitch
                        objectName: "appearance.densityMatchSwitch"
                        checked: root.densityChoice === ""
                        Accessible.name: qsTr("Match this device")
                        // Off keeps the size in use. Only the page changes the choice.
                        // On any change, not toggled: a screen reader's Toggle
                        // sends no toggled.
                        onCheckedChanged: {
                            if (checked === (root.densityChoice === ""))
                                return
                            root.densityRequested(checked ? "" : root.defaultDensity)
                            checked = Qt.binding(() => root.densityChoice === "")
                        }
                    }
                }

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: Theme.spacing.tiny
                    opacity: densitySlider.enabled ? 1 : 0.5

                    LogosSlider {
                        id: densitySlider
                        objectName: "appearance.densitySlider"
                        Layout.fillWidth: true
                        from: 0
                        to: root.densities.length - 1
                        stepSize: 1
                        snapMode: Slider.SnapAlways
                        value: d.densityStep
                        enabled: root.densityChoice !== ""
                        Accessible.name: qsTr("Density")
                        Accessible.description: d.densityName(root.densities[Math.round(value)])
                        // Asked for once it's let go, not at each step of a drag;
                        // and for any other change to a step that isn't the one in
                        // use, as a screen reader's, which sends no moved. Anything
                        // else, a value between steps or a change while it follows
                        // the device, goes back to the step in use.
                        onPressedChanged: if (!pressed) d.requestStep(value)
                        onValueChanged: {
                            if (pressed || value === d.densityStep)
                                return
                            if (enabled && Math.round(value) !== d.densityStep)
                                d.requestStep(value)
                            else
                                value = Qt.binding(() => d.densityStep)
                        }
                    }

                    // Each name centred under the handle's place at its step,
                    // kept inside at the ends. The one the handle is on stands out.
                    Item {
                        id: densityStepNames
                        Layout.fillWidth: true
                        implicitHeight: childrenRect.height

                        Repeater {
                            model: root.densities

                            LogosText {
                                required property int index
                                required property string modelData
                                objectName: "appearance.densityStep." + modelData
                                readonly property real stepCentre: densitySlider.leftPadding
                                    + densitySlider.handleItem.width / 2
                                    + (densitySlider.availableWidth - densitySlider.handleItem.width)
                                      * index / Math.max(1, root.densities.length - 1)
                                x: Math.max(0, Math.min(densityStepNames.width - width, stepCentre - width / 2))
                                text: d.densityName(modelData)
                                font.pixelSize: Theme.typography.secondaryText
                                color: Math.round(densitySlider.value) === index ? Theme.palette.text : Theme.palette.textTertiary
                            }
                        }
                    }
                }
            }

            Rectangle {
                Layout.fillWidth: true
                Layout.preferredHeight: Theme.size.borderWidth
                color: Theme.palette.borderSubtle
            }

            // The shortcut is WorkspaceArea's Ctrl+Shift+L; Qt maps Ctrl to Cmd on macOS.
            ColumnLayout {
                Layout.fillWidth: true
                spacing: Theme.spacing.tiny

                LogosText {
                    objectName: "appearance.dockedLayout.title"
                    Layout.fillWidth: true
                    wrapMode: Text.Wrap
                    text: qsTr("Docked layout (experimental)")
                    font.pixelSize: Theme.typography.subtitleText
                    font.weight: Theme.typography.weightMedium
                    color: Theme.palette.text
                }
                LogosText {
                    objectName: "appearance.dockedLayout.description"
                    text: qsTr("With two or more apps open, press %1 to show them side by side, and again to go back to tabs. You can drag apps to rearrange them. This mode isn't feature complete yet and you may run into layout issues; your arrangement resets each time you switch.")
                          .arg(Qt.platform.os === "osx" ? "⇧⌘L" : "Ctrl+Shift+L")
                    font.pixelSize: Theme.typography.secondaryText
                    color: Theme.palette.textSecondary
                    wrapMode: Text.WordWrap
                    Layout.fillWidth: true
                }
            }
        }
    }

    LogosToast {
        id: toast
        objectName: "appearance.toast"
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom
        anchors.bottomMargin: Theme.spacing.large
        width: Math.min(parent.width - Theme.spacing.large * 2, 480)
        severity: LogosNotice.Success
    }

    // A theme added, or picked before it was used, is offered to try, never
    // used outright: you decide in the trial. Later leaves it in the list,
    // still to try. Tried, it is shown, not saved, until used, and goes back
    // by itself in case it can't be read; closed any way, it is Not now.
    ThemeTrialDialog {
        id: trialDialog
        themeName: d.shownTrial ? d.shownTrial.name : d.offered ? d.offered.name : ""
        added: !!d.offered && d.offered.added
        warnings: d.offered ? d.offered.warnings : []
        trying: d.shownTrial !== null
        beforeName: d.shownTrial ? d.nameOf(d.shownTrial.before) : ""
        secondsLeft: d.secondsLeft
        onTryRequested: d.startTrial(d.offered.id, d.offered.name)
        onUseRequested: d.endTrial(true)
        onNotNowRequested: d.endTrial(false)
        onRemoveRequested: d.removeTried()
        onClosed: if (d.trial) d.endTrial(false)
    }

    ReplaceThemeDialog {
        id: replaceDialog
        replacing: d.pendingReplace ? d.pendingReplace.replaces : ""
        themeName: d.pendingReplace ? d.pendingReplace.name : ""
        author: d.pendingReplace ? d.pendingReplace.author : ""
        onReplaceRequested: root.installRequested(d.pendingReplace.file, d.pendingReplace.id)
    }

    RemoveThemeDialog {
        id: removeDialog
        themeName: d.pendingRemove ? d.pendingRemove.name : ""
        backTo: d.pendingRemove && d.trial && d.pendingRemove.id === d.trial.id
                ? d.nameOf(d.trial.before) : ""
        switchesToDark: !!d.pendingRemove && d.removesShown(d.pendingRemove.id)
        onRemoveRequested: {
            // As the dialog said, before a trial ends.
            d.removedWasCurrent = d.removesShown(d.pendingRemove.id)
            // Back to what was shown before it, not to the saved theme;
            // removing the saved one ends a trial too, for Dark.
            if (d.trial && (d.trial.id === d.pendingRemove.id
                            || root.savedTheme === d.pendingRemove.id))
                d.endTrial(false)
            root.removeRequested(d.pendingRemove.id)
        }
    }
}

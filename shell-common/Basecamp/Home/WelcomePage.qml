import QtQuick
import QtQuick.Layouts

import Logos.Theme
import Logos.Controls
import Logos.Icons
import Logos.Layouts

import Basecamp.Common
import Basecamp.Backend 1.0

// Home's page, on Home's part of Basecamp's API (HomeService), which each
// shell hands it: it shows what that holds and asks it for everything.
Item {
    id: root

    required property var home

    // The theme's picture, set by the shell (ShellPicture); "" for none.
    property url picture: ""

    function clearSearch() {
        searchField.text = ""
        d.typeFilter = ""
        searchField.textInput.forceActiveFocus()
    }

    // `sequence`, not `sequences`: Qt 6.9's nativeText reads only `sequence`.
    Shortcut {
        id: searchShortcut
        objectName: "welcomePage.searchShortcut"
        sequence: "Ctrl+K"
        context: Qt.WindowShortcut
        enabled: root.visible
        onActivated: searchField.forceActiveFocus()
    }

    QtObject {
        id: d
        readonly property int maxRecent: 5
        readonly property var recentApps: (root.home.recentlyClosedApps || []).slice(0, maxRecent)

        readonly property int columnWidth: 992
        readonly property bool phone: Theme.windowClass(root.width) === "phone"
        readonly property int sectionSpacing: phone ? Theme.spacing.xlarge : 48
        readonly property int cardGap: 24
        readonly property int greetingSize: Theme.typography.displayText
        // Depends only on the window, so typing never moves the page.
        readonly property int topMargin: phone ? Theme.spacing.xlarge
                                               : Math.round(Math.max(Theme.spacing.xxlarge, root.height * 0.12))
        readonly property int sectionGap: phone ? Theme.spacing.large : 42
        readonly property real cardScale: Theme.typography.panelTitleText / 24
        readonly property int tileSize: 80
        readonly property int labelHeight: Math.ceil(2 * labelMetrics.height)
        readonly property int tilePitch: Theme.tileWidth(column.width)
        readonly property int cellHeight: tileSize + Theme.spacing.medium + labelHeight
        readonly property int resultTileSize: tileSize
        readonly property int resultCellWidth: resultTileSize
        readonly property int resultCellHeight: resultTileSize + Theme.spacing.medium + labelHeight
        readonly property int resultGap: Theme.spacing.xxlarge
        readonly property int rowIconSize: 24
        readonly property int resultCapacity:
            Math.max(1, Math.floor((column.width - rowIconSize)
                                   / (resultCellWidth + resultGap)))

        // ─── Search ───
        property string typeFilter: ""
        readonly property string query: searchField.text.trim()
        readonly property bool searching: query.length > 0

        // Results come from the catalog, which is fetched the first time
        // something needs it: the first query here, unless something else was.
        onSearchingChanged: if (searching) root.home.refreshCatalog()
        readonly property bool catalogLoading: root.home.catalogLoading
        // A model per query: its rows follow the catalog while shown.
        readonly property var appResults: searching ? root.home.search(query, "app") : null
        readonly property var packageResults: searching ? root.home.search(query, "package") : null
        readonly property bool noMatches:
            (typeFilter !== "package" ? appsRow.matches : 0)
            + (typeFilter !== "app" ? packagesRow.matches : 0) === 0

        // ─── The keyboard ───
        // The result Enter opens, counted through the rows shown as they are
        // read: the best match, until Down or Up chooses one. The one chosen
        // stays marked as the catalog loads around it; gone, or behind "+N",
        // it leaves none (-1), so Enter never opens one nobody marked. Marked
        // only while the search has the focus, where Enter is the search's.
        property bool chosen: false
        readonly property int stops: appsRow.stops + packagesRow.stops
        readonly property int current: {
            if (!searchField.textInput.activeFocus || stops === 0) return -1
            if (!chosen) return 0
            if (appsRow.held >= 0) return appsRow.held
            return packagesRow.held >= 0 ? appsRow.stops + packagesRow.held : -1
        }
        onQueryChanged: {
            chosen = false
            scroller.contentItem.contentY = 0   // back to the search
        }
        onTypeFilterChanged: chosen = false

        function choose(stop) {
            chosen = true
            appsRow.hold(stop)
            packagesRow.hold(stop - appsRow.stops)
        }

        // Keys nothing on the page has taken: the search leaves Enter, Down,
        // Up and Esc, and a button all but its own.
        function handleKey(event) {
            const input = searchField.textInput
            const plain = !(event.modifiers & ~Qt.KeypadModifier)
            if (event.key === Qt.Key_Return || event.key === Qt.Key_Enter) {
                if (current < 0 || event.isAutoRepeat) return
                if (current < appsRow.stops) appsRow.open(current)
                else packagesRow.open(current - appsRow.stops)
                event.accepted = true
                return
            }
            if (event.key === Qt.Key_Escape) {
                if (searchField.text === "") return
                root.clearSearch()
            } else if (stops > 0 && plain && (event.key === Qt.Key_Down || event.key === Qt.Key_Up)) {
                // From elsewhere on the page, back to where it was first.
                if (input.activeFocus)
                    choose(Math.max(0, Math.min(current + (event.key === Qt.Key_Down ? 1 : -1), stops - 1)))
                input.forceActiveFocus()
                show(current < appsRow.stops ? appsRow : packagesRow)
            } else if (!input.activeFocus && isTyping(event)) {
                input.insert(input.cursorPosition, event.text)
            } else {
                return
            }
            input.forceActiveFocus()
            event.accepted = true
        }

        // Scrolls a row into a window too short for it.
        function show(row) {
            const flick = scroller.contentItem
            const top = row.mapToItem(flick.contentItem, 0, 0).y
            flick.contentY = Math.min(top, Math.max(flick.contentY, top + row.height - flick.height))
        }

        // A character the search would take itself: not a shortcut's, but
        // AltGr's, which Windows sends as Ctrl+Alt.
        function isTyping(event) {
            const ctrl = event.modifiers & Qt.ControlModifier, alt = event.modifiers & Qt.AltModifier
            return !(event.modifiers & Qt.MetaModifier) && (alt || !ctrl)
                && /^[^\x00-\x20\x7f]/.test(event.text)
        }

        readonly property int greetingToSearch: phone ? Theme.spacing.xlarge : 40
        readonly property int searchFieldHeight: 54
        readonly property int filterButtonSize: 50
        readonly property int filterIconSize: 28
    }

    FontMetrics {
        id: labelMetrics
        font.pixelSize: Theme.typography.secondaryText
    }

    implicitWidth: 1000

    // Without the catalogue there is nothing to search or discover; this tab
    // then only shows when every app tab is closed.
    readonly property bool catalogAvailable: root.home.catalogAvailable !== false

    // The page: the theme's background, gradient and picture.
    LogosSurface {
        objectName: "welcomePage.page"
        anchors.fill: parent
        slot: "background"
        color: Theme.palette.background
        picture: root.picture
    }

    EmptyView {
        anchors.fill: parent
        visible: !root.catalogAvailable
        title: qsTr("No app open")
        subtitle: qsTr("Open one from the sidebar.")
    }

    LogosScrollView {
        id: scroller
        objectName: "welcomePage.scroller"

        // A focus scope: without it the search's own `focus` ends here.
        focus: true
        anchors.fill: parent
        visible: root.catalogAvailable
        contentHeight: column.implicitHeight + d.topMargin + Theme.spacing.xxlarge

        Item {
            width: scroller.availableWidth
            height: Math.max(scroller.availableHeight, scroller.contentHeight)

            // Anchored to the top, not centred: the results below the search
            // change height while typing, and centring made the page jump.
            ColumnLayout {
                id: column

                Keys.onPressed: (event) => d.handleKey(event)

                anchors.top: parent.top
                anchors.topMargin: d.topMargin
                anchors.horizontalCenter: parent.horizontalCenter
                width: Math.min(d.columnWidth,
                                scroller.availableWidth - 2 * Theme.pageMargin(scroller.availableWidth))
                spacing: d.sectionSpacing

                ColumnLayout {
                    Layout.fillWidth: true
                    spacing: d.greetingToSearch

                    Flow {
                        Layout.fillWidth: true
                        spacing: Theme.spacing.medium

                        LogosText {
                            id: greeting
                            objectName: "welcomePage.greeting"
                            width: Math.min(implicitWidth, parent.width)
                            font.pixelSize: d.greetingSize
                            color: Theme.palette.textSecondary
                            wrapMode: Text.Wrap
                            text: qsTr("Welcome to Basecamp")
                        }

                        Item {
                            width: alphaBadge.width
                            height: greeting.contentHeight / Math.max(1, greeting.lineCount)

                            LogosBadge {
                                id: alphaBadge
                                anchors.verticalCenter: parent.verticalCenter
                                text: qsTr("ALPHA")
                                color: Theme.palette.accentOrange
                                backgroundColor: "transparent"
                                radius: Theme.spacing.radiusPill
                                horizontalPadding: 6
                                verticalPadding: 2

                                Binding {
                                    target: alphaBadge.labelItem
                                    property: "font.pixelSize"
                                    value: Theme.typography.badgeText
                                }
                            }
                        }
                    }

                    RowLayout {
                        objectName: "welcomePage.searchRow"
                        Layout.fillWidth: true
                        spacing: Theme.spacing.xlarge

                        LogosSearchBar {
                            id: searchField

                            objectName: "welcomePage.search"
                            focus: true
                            Layout.fillWidth: true
                            Layout.preferredHeight: d.searchFieldHeight
                            Layout.maximumHeight: d.searchFieldHeight
                            placeholderText: qsTr("Search...")
                            shortcutHint: searchShortcut.nativeText
                        }

                        // Filters narrow the results, so they only show while
                        // there is input; idle, the cards below cover both.
                        FilterChip {
                            objectName: "welcomePage.filterApps"
                            visible: d.searching
                            iconSource: LogosIcons.dashboard
                            filterValue: "app"
                            Accessible.name: qsTr("Filter to applications")
                        }

                        FilterChip {
                            objectName: "welcomePage.filterPackages"
                            visible: d.searching
                            iconSource: LogosIcons.modules
                            filterValue: "package"
                            Accessible.name: qsTr("Filter to packages")
                        }
                    }
                }

                // Side by side while both keep their width, else one above the other.
                LogosCardGrid {
                    objectName: "welcomePage.actions"
                    Layout.fillWidth: true
                    visible: !d.searching
                    minimumCellWidth: 300
                    spacing: d.cardGap

                    ActionCard {
                        objectName: "welcomePage.discoverApplications"
                        scaleFactor: d.cardScale
                        verb: qsTr("Discover")
                        noun: qsTr("Applications")
                        iconSource: LogosIcons.dashboard
                        onClicked: root.home.discoverApps()
                    }

                    ActionCard {
                        objectName: "welcomePage.managePackages"
                        scaleFactor: d.cardScale
                        verb: qsTr("Manage")
                        noun: qsTr("Packages")
                        iconSource: LogosIcons.modules
                        onClicked: root.home.managePackages()
                    }
                }
                ColumnLayout {
                    objectName: "welcomePage.recentlyClosed"
                    Layout.fillWidth: true
                    spacing: d.sectionGap
                    visible: !d.searching && d.recentApps.length > 0

                    LogosText {
                        Layout.fillWidth: true
                        text: qsTr("Recently Closed")
                        font.pixelSize: Theme.typography.panelTitleText
                        color: Theme.palette.textSecondary
                    }

                    Grid {
                        objectName: "welcomePage.recentApps"
                        Layout.fillWidth: true
                        columns: Math.max(1, Math.floor((width + columnSpacing) / d.tilePitch))
                        columnSpacing: d.tilePitch - d.tileSize
                        rowSpacing: Theme.spacing.large

                        Repeater {
                            model: d.recentApps

                            delegate: AppGridDelegate {
                                id: recentDelegate

                                required property var modelData

                                objectName: "welcomePage.recent." + recentDelegate.modelData.name
                                width: d.tileSize
                                height: d.cellHeight
                                tileSize: d.tileSize
                                labelSize: Theme.typography.secondaryText

                                appData: ({
                                    name: recentDelegate.modelData.name,
                                    displayName: recentDelegate.modelData.displayName
                                                 || recentDelegate.modelData.name,
                                    iconUrl: recentDelegate.modelData.iconPath || "",
                                    supportsFullBleedIcon:
                                        recentDelegate.modelData.supportsFullBleedIcon === true,
                                    isInstalled: true,
                                    installStatus: InstallStatus.Installed,
                                    repositoryUrl: "",
                                    installType: ""
                                })

                                onAppClicked: (name) => root.home.reopenApp(name)
                            }
                        }
                    }
                }

                // Results occupy the same slot as Recently Closed — only one is ever
                // visible. With no filter both groups show; a chip narrows to one.
                ColumnLayout {
                    objectName: "welcomePage.searchResults"
                    Layout.fillWidth: true
                    spacing: d.sectionGap
                    visible: d.searching

                    // No heading: each row's leading icon says which kind it is,
                    // which also buys the vertical room for a second row.
                    ResultRow {
                        id: appsRow
                        objectName: "welcomePage.results.apps"
                        iconSource: LogosIcons.dashboard
                        results: d.appResults
                        active: d.typeFilter === "" || d.typeFilter === "app"
                        current: d.current

                        onActivated: (name, repo) => root.home.openApp(name, repo)
                        onShowAll: root.home.showAllResults("app", d.query)
                    }

                    ResultRow {
                        id: packagesRow
                        objectName: "welcomePage.results.packages"
                        iconSource: LogosIcons.modules
                        results: d.packageResults
                        active: d.typeFilter === "" || d.typeFilter === "package"
                        current: d.current - appsRow.stops

                        onActivated: (name, repo, status) =>
                            status === InstallStatus.NotInstalled
                                ? root.home.installPackage(name, repo)
                                : root.home.showPackage(name, repo)
                        onShowAll: root.home.showAllResults("package", d.query)
                    }

                    LogosText {
                        objectName: "welcomePage.noResults"
                        Layout.fillWidth: true
                        visible: d.noMatches && !d.catalogLoading
                        text: qsTr("No results for \u201C%1\u201D").arg(d.query)
                        font.pixelSize: Theme.typography.secondaryText
                        color: Theme.palette.textTertiary
                    }

                    LogosText {
                        objectName: "welcomePage.searchingCatalog"
                        Layout.fillWidth: true
                        visible: d.noMatches && d.catalogLoading
                        text: qsTr("Searching the catalog\u2026")
                        font.pixelSize: Theme.typography.secondaryText
                        color: Theme.palette.textTertiary
                    }
                }
            }
        }
    }

    component FilterChip: LogosAbstractButton {
        id: chip

        property url iconSource
        property string filterValue: ""
        readonly property bool active: d.typeFilter === chip.filterValue

        implicitWidth: d.filterButtonSize
        implicitHeight: d.filterButtonSize

        onClicked: d.typeFilter = chip.active ? "" : chip.filterValue

        background: Rectangle {
            radius: width / 2
            color: chip.active     ? Theme.palette.accentOrange
                 : chip.isActive   ? Theme.palette.surfaceInteractiveHover
                                   : Theme.palette.surface
        }

        contentItem: Item {
            LogosIcon {
                anchors.centerIn: parent
                width: d.filterIconSize
                height: d.filterIconSize
                source: chip.iconSource
                color: chip.active ? Theme.palette.backgroundBlack
                                   : Theme.palette.textTertiary
            }
        }
    }

    component ResultRow: RowLayout {
        id: row

        property url iconSource
        property var results: null
        property bool active: true
        // The stop the keyboard is at, if it is in this row.
        property int current: -1

        signal activated(string moduleName, string repositoryUrl, int installStatus)
        signal showAll()

        readonly property int matches: tiles.count
        readonly property int slots:
            row.matches > d.resultCapacity ? Math.max(1, d.resultCapacity - 1)
                                           : d.resultCapacity
        readonly property int overflow: Math.max(0, row.matches - row.slots)
        // Where the keyboard stops: each tile shown, then "show all".
        readonly property int stops: row.active ? tiles.shown + (row.overflow > 0 ? 1 : 0) : 0
        // The stop held, wherever others move it; -1 for none on screen.
        readonly property int held: heldMore ? (row.overflow > 0 ? tiles.shown : -1)
                                             : heldMatch < tiles.shown ? heldMatch : -1
        property int heldMatch: -1
        property bool heldMore: false

        // `stop` may be the other row's: it holds none here then, nor in a
        // row that isn't shown.
        function hold(stop) {
            const here = stop >= 0 && stop < row.stops
            heldMore = here && stop === tiles.shown
            heldMatch = here && !heldMore ? stop : -1
        }

        function open(stop) {
            tiles.forceLayout()   // the rows may have just changed
            const result = stop < tiles.shown ? tiles.itemAtIndex(stop) : moreChip
            if (result) result.clicked()   // no tile for it until the row is laid out
        }

        Connections {
            target: row.results

            function onRowsInserted(parent, first, last) {
                if (row.heldMatch >= first) row.heldMatch += last - first + 1
            }
            function onRowsRemoved(parent, first, last) {
                if (row.heldMatch > last) row.heldMatch -= last - first + 1
                else if (row.heldMatch >= first) row.heldMatch = -1
            }
            function onLayoutChanged() { row.heldMatch = -1 }
            function onModelReset() { row.heldMatch = -1 }
        }

        Layout.fillWidth: true
        spacing: d.resultGap
        visible: row.active && row.matches > 0

        LogosIcon {
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: (d.resultTileSize - d.rowIconSize) / 2
            width: d.rowIconSize
            height: d.rowIconSize
            source: row.iconSource
            color: Theme.palette.textTertiary
        }

        // A list, not a Repeater: each query is a new model, and a list
        // makes only the tiles that fit, not one per match.
        ListView {
            id: tiles

            readonly property int shown: Math.min(count, row.slots)

            Layout.preferredWidth: shown * d.resultCellWidth
                                   + Math.max(0, shown - 1) * d.resultGap
            Layout.preferredHeight: d.resultCellHeight
            orientation: ListView.Horizontal
            spacing: d.resultGap
            interactive: false
            cacheBuffer: 0
            model: row.results

            delegate: AppGridDelegate {
                width: d.resultCellWidth
                height: d.resultCellHeight
                tileSize: d.resultTileSize
                labelSize: Theme.typography.secondaryText
                appData: model
                highlighted: index === row.current

                onAppClicked:         (name, repo) => row.activated(name, repo,
                                                                     model.installStatus)
            }
        }

        LogosAbstractButton {
            id: moreChip
            objectName: "welcomePage.showAll"

            visible: row.overflow > 0
            implicitWidth: d.resultCellWidth
            implicitHeight: d.resultCellHeight
            Accessible.name: qsTr("Show all results")
            Accessible.selected: row.current === tiles.shown
            onClicked: row.showAll()

            background: Item {
                Rectangle {
                    width: d.resultTileSize
                    height: d.resultTileSize
                    anchors.horizontalCenter: parent.horizontalCenter
                    anchors.top: parent.top
                    radius: Theme.spacing.radiusXlarge
                    color: moreChip.isActive ? Theme.palette.surfaceInteractiveHover
                                             : Theme.palette.surface

                    AppGridDelegate.KeyboardRing { visible: row.current === tiles.shown }

                    ColumnLayout {
                        anchors.centerIn: parent
                        spacing: Theme.spacing.tiny

                        LogosIcon {
                            Layout.alignment: Qt.AlignHCenter
                            width: d.rowIconSize
                            height: d.rowIconSize
                            source: row.iconSource
                            color: Theme.palette.textTertiary
                        }

                        LogosText {
                            Layout.alignment: Qt.AlignHCenter
                            text: qsTr("+%1").arg(row.overflow)
                            font.pixelSize: Theme.typography.secondaryText
                            color: Theme.palette.textSecondary
                        }
                    }
                }
            }
        }

        Item { Layout.fillWidth: true }
    }

    component ActionCard: LogosAbstractButton {
        id: card

        property string verb: ""
        property string noun: ""
        property url iconSource
        property real scaleFactor: 1.0

        readonly property int chipSize: Math.round(90 * card.scaleFactor)
        readonly property int iconSize: Math.round(50 * card.scaleFactor)
        readonly property int labelSize: Math.round(20 * card.scaleFactor)
        readonly property int contentGap: Math.round(33 * card.scaleFactor)

        Accessible.name: card.verb + " " + card.noun

        implicitWidth: Math.round(300 * card.scaleFactor)
        implicitHeight: Math.round(136 * card.scaleFactor)

        leftPadding: Math.round(28 * card.scaleFactor)
        rightPadding: card.leftPadding
        topPadding: Math.round(23 * card.scaleFactor)
        bottomPadding: card.topPadding

        background: Rectangle {
            radius: Math.round(24 * card.scaleFactor)
            color: card.isActive ? Theme.palette.surfaceInteractiveHover
                                 : Theme.palette.backgroundSecondary
        }

        contentItem: RowLayout {
            spacing: card.contentGap

            Rectangle {
                Layout.preferredWidth: card.chipSize
                Layout.preferredHeight: card.chipSize
                Layout.alignment: Qt.AlignVCenter
                radius: width / 2
                // Hover matches the sidebar's circle buttons: accent fill, dark glyph.
                color: card.isActive ? Theme.palette.accentOrange : Theme.palette.surface

                LogosIcon {
                    anchors.centerIn: parent
                    width: card.iconSize
                    height: card.iconSize
                    source: card.iconSource
                    color: card.isActive ? Theme.palette.backgroundBlack
                                         : Theme.palette.textTertiary
                }
            }

            ColumnLayout {
                Layout.fillWidth: true
                spacing: 0

                LogosText {
                    Layout.fillWidth: true
                    text: card.verb
                    font.pixelSize: card.labelSize
                    color: Theme.palette.textTertiary
                    elide: Text.ElideRight
                }

                LogosText {
                    Layout.fillWidth: true
                    text: card.noun
                    font.pixelSize: card.labelSize
                    font.weight: Theme.typography.weightBold
                    color: Theme.palette.text
                    elide: Text.ElideRight
                }
            }
        }
    }
}

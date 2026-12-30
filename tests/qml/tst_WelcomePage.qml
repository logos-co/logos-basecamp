import QtQuick
import QtTest

import Logos.Theme
import Basecamp.Backend
import BasecampTests

import "../../shell-common/Basecamp/Home"
import "FitChecks.js" as FitChecks

// The welcome page from a phone to a desktop: the margins are the page's,
// the two cards sit side by side while both keep their width (LogosCardGrid),
// the greeting steps down with a phone's titles (displayText) and wraps where
// it must, and Recently Closed wraps instead of running off the side. The
// desktop looks as it did. It reads only the home service it is handed, and
// asks that service for everything (home_boundary_test.cpp keeps it so).
TestCase {
    id: testCase
    name: "WelcomePage"
    width: 1280
    height: 800
    visible: true
    when: windowShown

    readonly property string repo: "https://example.test/logos-repo.json"

    function app(name, displayName, type) {
        return { name: name, repositoryUrl: repo, displayName: displayName,
                 description: displayName + " for Logos.", category: "Apps",
                 type: type, versions: [{ version: "1.0.0" }] }
    }

    TestAppsModel { id: apps }

    // Home's part of Basecamp's API, as the page reads it. Its search is the
    // service's (AppsFilterProxy), over the test's catalogue.
    property var home: QtObject {
        property var recentlyClosedApps: [
            { name: "wallet_ui", displayName: "Wallet" }, { name: "chat_ui", displayName: "Chat" },
            { name: "storage_ui", displayName: "Storage" }, { name: "notes_ui", displayName: "Notes" },
            { name: "mail_ui", displayName: "Mail" }]
        property bool catalogAvailable: true
        property bool catalogLoading: false
        property var asked: []
        function search(query, kind) {
            return searchComp.createObject(null, {
                sourceModel: apps, typeFilter: kind === "app" ? "ui_qml" : "core", searchText: query })
        }
        function ask(what) { asked = asked.concat([what]); return true }
        function refreshCatalog() { return ask("refreshCatalog") }
        function openApp(name, repositoryUrl) { return ask("openApp " + name + " " + repositoryUrl) }
        function reopenApp(name) { return ask("reopenApp " + name) }
        function showPackage(name, repositoryUrl) { return ask("showPackage " + name + " " + repositoryUrl) }
        function installPackage(name, repositoryUrl) { return ask("installPackage " + name + " " + repositoryUrl) }
        function discoverApps() { return ask("discoverApps") }
        function managePackages() { return ask("managePackages") }
        function showAllResults(kind, query) { return ask("showAllResults " + kind + " " + query) }
    }

    Component { id: pageComp; WelcomePage { home: testCase.home } }

    // The keys the page leaves to its window.
    QtObject { id: escaped; property int count: 0 }
    Keys.onEscapePressed: ++escaped.count
    Component { id: searchComp; AppsFilterProxy {} }

    function setCatalog(names) {
        const rows = names.map(n => app(n.toLowerCase() + "_ui", n, "ui_qml"))
        rows.push(app("waku_module", "Waku", "core"))
        rows.push(app("mesh_module", "Mesh", "core"))
        apps.setCatalog(rows)
    }
    readonly property var catalogNames: ["Wallet", "Chat", "Storage", "Notes", "Mail", "Swap", "Calendar"]

    function init() {
        failOnWarning(/Binding loop/)
        // Nothing but `home`: no global backend to fall back on.
        failOnWarning(/ReferenceError|TypeError/)
        home.asked = []
        escaped.count = 0
        home.catalogAvailable = true
        apps.uninstallAll()
        setCatalog(catalogNames)
    }

    function cleanup() {
        Theme.viewWidth = 0
        Theme.hasKeyboard = true
    }

    function makePage(w) {
        Theme.viewWidth = w
        const page = createTemporaryObject(pageComp, testCase, { width: w, height: testCase.height })
        verify(page)
        waitForRendering(page)
        return page
    }

    function find(page, name) {
        const item = findChild(page, name)
        verify(item, name)
        return item
    }

    function at(item, page) {
        return item.mapToItem(page, 0, 0)
    }

    // ── Nothing past the sides ──

    // A page taller than its view scrolls to its end: on a phone the cards
    // stack and the recents wrap, and below the first screen was unreachable.
    function test_a_phone_page_scrolls_to_its_end() {
        Theme.viewWidth = 390
        const page = createTemporaryObject(pageComp, testCase, { width: 390, height: 600 })
        waitForRendering(page)
        const scroller = find(page, "welcomePage.scroller")
        const flick = scroller.contentItem
        verify(flick.contentHeight > scroller.height, "content " + flick.contentHeight + " in " + scroller.height)
        flick.contentY = flick.contentHeight - flick.height
        waitForRendering(page)
        const recents = find(page, "welcomePage.recentApps")
        const bottom = recents.mapToItem(scroller, 0, recents.height).y
        verify(bottom <= scroller.height + 0.5, "the recents' end in view, at " + bottom)
    }

    function test_fits_data() {
        const out = []
        for (const w of [360, 390, 600, 700, 900, 1280])
            for (const searching of [false, true])
                out.push({ tag: w + (searching ? " searching" : ""), width: w, searching: searching })
        return out
    }

    function test_fits(data) {
        const page = makePage(data.width)
        if (data.searching) {
            find(page, "welcomePage.search").text = "a"
            waitForRendering(page)
        }
        const over = FitChecks.overflow(page)
        compare(over.map(item => FitChecks.describe(item, page)).join("; "), "", "past the sides")
    }

    // ── Desktop: as it was ──

    function test_desktop() {
        const page = makePage(1280)
        const greeting = find(page, "welcomePage.greeting")
        compare(greeting.font.pixelSize, 40, "as it was")
        compare(greeting.lineCount, 1)
        const discover = find(page, "welcomePage.discoverApplications")
        const manage = find(page, "welcomePage.managePackages")
        compare(at(manage, page).y, at(discover, page).y, "side by side")
        compare(at(manage, page).x - (at(discover, page).x + discover.width), 24, "24 apart")
        const recent = find(page, "welcomePage.recentApps")
        compare(recent.children.length - 1, 5, "five recent apps")
        for (let i = 1; i < 5; ++i)
            compare(recent.children[i].y, recent.children[0].y, "in one row")
        compare(at(recent.children[0], page).x, at(discover, page).x, "the first tile from the column's start")
        compare(discover.height, 136, "the cards as they were")
        launcherTiles(page)
        verify(find(page, "welcomePage.search").shortcutItem.visible, "Ctrl+K, with a keyboard")
    }

    // The recent apps are a launcher's tiles at every width, as Alisher's New
    // tab page has them: 80 px, their names in secondaryText.
    function launcherTiles(page) {
        const wallet = find(page, "welcomePage.recent.wallet_ui")
        compare(wallet.tileSize, 80)
        compare(findChild(wallet, "appGridDelegate.label").font.pixelSize, Theme.typography.secondaryText)
    }

    // ── Phone ──

    // The greeting takes a phone's title size, on one line with its badge;
    // the cards are one above the other.
    function test_phone() {
        const page = makePage(390)
        const greeting = find(page, "welcomePage.greeting")
        compare(greeting.font.pixelSize, 28, "a phone's display size")
        compare(greeting.lineCount, 1)
        const discover = find(page, "welcomePage.discoverApplications")
        const manage = find(page, "welcomePage.managePackages")
        compare(at(manage, page).x, at(discover, page).x, "one above the other")
        verify(at(manage, page).y > at(discover, page).y)
        compare(at(discover, page).x, Theme.pageMargin(390), "the page's margin")
        compare(discover.width, 390 - 2 * Theme.pageMargin(390))
        compare(discover.height, Math.round(136 * Theme.typography.panelTitleText / 24),
                "the cards step down with the titles")
        verify(discover.height < 136)
        verify(at(greeting, page).y <= Theme.spacing.xlarge + 0.5, "near the top, at " + at(greeting, page).y)
        launcherTiles(page)
        const hint = find(page, "welcomePage.search").shortcutItem
        verify(hint.visible, "Ctrl+K in a desktop window as narrow as a phone, which has a keyboard")
        Theme.hasKeyboard = false
        verify(!hint.visible, "none on a phone, which has no keyboard")
    }

    // Recently Closed wraps rather than run off the side.
    function test_phone_recently_closed_wraps() {
        const page = makePage(390)
        const recent = find(page, "welcomePage.recentApps")
        const tiles = []
        for (let i = 0; i < recent.children.length; ++i)
            if (recent.children[i].objectName.startsWith("welcomePage.recent."))
                tiles.push(recent.children[i])
        compare(tiles.length, 5)
        verify(tiles[tiles.length - 1].y > tiles[0].y, "on more than one row")
        for (const t of tiles)
            verify(at(t, page).x + t.width <= 390, t.objectName + " inside")
        compare(at(tiles[0], page).x, Theme.pageMargin(390), "the first tile at the page's margin")
    }

    // ── What the page asks of Home's service ──

    function tile(item, name) {
        if (!item) return null
        if (item.appData && item.appData.name === name) return item
        for (let i = 0; i < item.children.length; ++i) {
            const found = tile(item.children[i], name)
            if (found) return found
        }
        return null
    }

    function search(page, text) {
        find(page, "welcomePage.search").text = text
        waitForRendering(page)
    }

    function test_the_cards_and_recents_ask_home() {
        const page = makePage(1280)
        find(page, "welcomePage.discoverApplications").clicked()
        find(page, "welcomePage.managePackages").clicked()
        find(page, "welcomePage.recent.chat_ui").appClicked("chat_ui", "")
        compare(home.asked, ["discoverApps", "managePackages", "reopenApp chat_ui"])
    }

    // The first query reads the catalogue; the results are home's search,
    // an app's row by kind "app" and a package's by "package".
    function test_a_search_asks_home() {
        const page = makePage(1280)
        search(page, "wal")
        compare(home.asked, ["refreshCatalog"])
        const appsRow = find(page, "welcomePage.results.apps")
        const packagesRow = find(page, "welcomePage.results.packages")
        verify(appsRow.visible, "the apps' row")
        compare(appsRow.matches, 1)
        verify(!packagesRow.visible, "no package is called wal")

        tile(appsRow, "wallet_ui").appClicked("wallet_ui", repo)
        compare(home.asked, ["refreshCatalog", "openApp wallet_ui " + repo])

        search(page, "waku")
        verify(packagesRow.visible, "the packages' row")
        // Not installed: installed through Package Manager, from the tile's
        // repository (two can publish one name).
        tile(packagesRow, "waku_module").appClicked("waku_module", repo)
        compare(home.asked[home.asked.length - 1], "installPackage waku_module " + repo)
        apps.install("waku_module", "1.0.0", "user")
        waitForRendering(page)
        // Installed now, on the row already shown: Package Manager shows it.
        tile(packagesRow, "waku_module").appClicked("waku_module", repo)
        compare(home.asked[home.asked.length - 1], "showPackage waku_module " + repo)
    }

    // A narrow page has room for two tiles: the rest are behind "show all",
    // which home answers.
    function test_show_all_asks_home() {
        const page = makePage(390)
        search(page, "a")
        const appsRow = find(page, "welcomePage.results.apps")
        const more = find(appsRow, "welcomePage.showAll")
        verify(more.visible, "more apps than tiles")
        more.clicked()
        compare(home.asked[home.asked.length - 1], "showAllResults app a")
    }

    // Each query is a new model, so the row makes only the tiles that fit:
    // it made one per match, hid the rest, and did it again on every key.
    function test_a_row_makes_only_the_tiles_that_fit() {
        const page = makePage(390)
        search(page, "a")
        const appsRow = find(page, "welcomePage.results.apps")
        verify(appsRow.matches > appsRow.slots, appsRow.matches + " matches, " + appsRow.slots + " tiles")
        const made = []
        const walk = (item) => {
            if (item.appData) { made.push(item); return }
            for (let i = 0; i < item.children.length; ++i) walk(item.children[i])
        }
        walk(appsRow)
        compare(made.length, appsRow.slots)
        for (const t of made) verify(t.visible, t.appData.name + " shown")
    }

    // The chips narrow the results by kind; clearing ends the search.
    function test_the_chips_narrow_by_kind() {
        const page = makePage(1280)
        search(page, "a")
        const appsRow = find(page, "welcomePage.results.apps")
        verify(appsRow.visible)
        find(page, "welcomePage.filterPackages").clicked()
        verify(!appsRow.visible, "packages only")
        find(page, "welcomePage.filterPackages").clicked()
        verify(appsRow.visible, "both again")
        page.clearSearch()
        waitForRendering(page)
        verify(!find(page, "welcomePage.searchResults").visible)
    }

    // ── The keyboard ──

    // The results with the ring around them, which Enter opens, by name;
    // "+N" for "show all".
    function marked(page) {
        const out = []
        const walk = (item) => {
            if (!item.visible) return
            if (item.appData || item.objectName === "welcomePage.showAll") {
                if (find(item, "keyboardRing").visible) out.push(item.appData ? item.appData.name : "+N")
                return
            }
            for (let i = 0; i < item.children.length; ++i) walk(item.children[i])
        }
        walk(find(page, "welcomePage.searchResults"))
        return out
    }

    // Typed as a person does, so the keys go where the focus is.
    function type(page, text) {
        tryVerify(() => find(page, "welcomePage.search").textInput.activeFocus)
        for (const c of text) keyClick(c)
        waitForRendering(page)
    }

    // Down and Up go through the results as they are read, the apps' row and
    // then the packages', one at a time, and stop at either end. The focus
    // stays in the search, so one can type on.
    function test_down_and_up_go_through_the_results() {
        const page = makePage(1280)
        type(page, "a")
        const names = ["calendar_ui", "chat_ui", "mail_ui", "storage_ui", "swap_ui", "wallet_ui", "waku_module"]
        compare(marked(page), [names[0]], "the best match, before any key")
        for (let i = 1; i < names.length; ++i) {
            keyClick(Qt.Key_Down)
            compare(marked(page), [names[i]])
        }
        keyClick(Qt.Key_Down)
        compare(marked(page), ["waku_module"], "the end")
        for (let i = names.length - 2; i >= 0; --i) {
            keyClick(Qt.Key_Up)
            compare(marked(page), [names[i]])
        }
        keyClick(Qt.Key_Up)
        compare(marked(page), [names[0]], "the start")
        for (const m of [Qt.ControlModifier, Qt.AltModifier, Qt.ShiftModifier]) {
            keyClick(Qt.Key_Down, m)
            compare(marked(page), [names[0]], "a shortcut's Down")
        }
        keyClick(Qt.Key_Down, Qt.KeypadModifier)   // macOS sends the arrows so
        compare(marked(page), [names[1]])
        verify(find(page, "welcomePage.search").textInput.activeFocus)
    }

    // Enter does what a click on the marked result does.
    function test_enter_opens_the_marked_result() {
        const page = makePage(1280)
        type(page, "a")
        keyClick(Qt.Key_Return)
        compare(home.asked, ["refreshCatalog", "openApp calendar_ui " + repo], "the best match")
        keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Enter)
        compare(home.asked[2], "openApp chat_ui " + repo)
        for (let i = 0; i < 5; ++i) keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Return)
        compare(home.asked[3], "installPackage waku_module " + repo, "Basecamp asks first, as for a click")
        compare(home.asked.length, 4)
    }

    function test_enter_without_a_result_asks_nothing() {
        const page = makePage(1280)
        type(page, "")
        keyClick(Qt.Key_Return)
        compare(home.asked, [], "nothing typed")
        type(page, "zzz")
        keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Return)
        compare(home.asked, ["refreshCatalog"], "nothing found")
    }

    // "+N" is a result too, after the tiles that fit.
    function test_the_keyboard_reaches_show_all() {
        const page = makePage(390)
        type(page, "a")
        const shown = find(page, "welcomePage.results.apps").slots
        const more = find(find(page, "welcomePage.results.apps"), "welcomePage.showAll")
        verify(!more.Accessible.selected)
        for (let i = 0; i < shown; ++i) keyClick(Qt.Key_Down)
        compare(marked(page), ["+N"])
        verify(more.Accessible.selected, "a screen reader is told, as for a tile")
        keyClick(Qt.Key_Return)
        compare(home.asked[home.asked.length - 1], "showAllResults app a")
    }

    // A window too short for the results: the page follows the marked one.
    function test_the_marked_result_is_in_view() {
        Theme.viewWidth = 390
        const page = createTemporaryObject(pageComp, testCase, { width: 390, height: 300 })
        waitForRendering(page)
        const flick = find(page, "welcomePage.scroller").contentItem
        type(page, "a")
        const inView = (name) => {
            const row = find(page, "welcomePage.results." + name)
            const y = row.mapToItem(page, 0, 0).y
            return y >= -0.5 && y + row.height <= page.height + 0.5
        }
        for (let i = 0; i < 12 && marked(page)[0] !== "waku_module"; ++i) keyClick(Qt.Key_Down)
        tryVerify(() => inView("packages"), 1000, "the packages' row, at " + flick.contentY)
        keyClick(Qt.Key_Up)
        tryVerify(() => inView("apps"), 1000, "the apps' row, at " + flick.contentY)
        keyClick(Qt.Key_Down)
        type(page, "k")
        compare(flick.contentY, 0, "typing goes back to the search")
    }

    // Another query, or a chip, is another list: its best match again.
    function test_other_results_start_at_their_best_match() {
        const page = makePage(1280)
        type(page, "a")
        keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Down)
        type(page, "l")
        compare(marked(page), ["calendar_ui"])
        keyClick(Qt.Key_Backspace)
        keyClick(Qt.Key_Backspace)
        type(page, "e")
        keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Down)
        find(page, "welcomePage.filterPackages").clicked()
        compare(marked(page), ["mesh_module"])
        keyClick(Qt.Key_Down)
        compare(marked(page), ["waku_module"])
    }

    // The catalog can still be loading: the result chosen stays marked as
    // others come before it. Gone, or behind "+N", it leaves nothing marked
    // for Enter to open, until the next key.
    function test_the_catalog_loads_around_the_chosen_result() {
        const page = makePage(1280)
        type(page, "a")
        keyClick(Qt.Key_Down)
        keyClick(Qt.Key_Down)
        compare(marked(page), ["mail_ui"])
        setCatalog(catalogNames.concat(["Atlas"]))
        home.asked = []
        keyClick(Qt.Key_Return)   // before the row is laid out again
        waitForRendering(page)
        compare(marked(page), ["mail_ui"])
        keyClick(Qt.Key_Return)
        compare(home.asked, ["openApp mail_ui " + repo, "openApp mail_ui " + repo])
        setCatalog(catalogNames.filter(n => n !== "Calendar"))
        waitForRendering(page)
        compare(marked(page), ["mail_ui"], "one before it has gone")

        setCatalog(catalogNames.filter(n => n !== "Mail"))
        waitForRendering(page)
        compare(marked(page), [])
        home.asked = []
        keyClick(Qt.Key_Return)
        compare(home.asked, [])
        keyClick(Qt.Key_Down)
        compare(marked(page), ["calendar_ui"])
        keyClick(Qt.Key_Down)

        const before = marked(page)[0]
        setCatalog(catalogNames.concat(["Atlas", "Amber", "Anchor", "Arena", "Audio", "Aria", "Alarm"]))
        waitForRendering(page)
        compare(before, "chat_ui")
        compare(marked(page), [])
        keyClick(Qt.Key_Return)
        compare(home.asked, [])
    }

    // Nor does it move the mark when its row isn't shown.
    function test_an_app_that_comes_leaves_the_chosen_package() {
        const page = makePage(1280)
        type(page, "e")
        find(page, "welcomePage.filterPackages").clicked()
        keyClick(Qt.Key_Down)
        compare(marked(page), ["waku_module"])
        setCatalog(catalogNames.concat(["Ember"]))
        waitForRendering(page)
        compare(marked(page), ["waku_module"])
    }

    // Results in another order, or other ones: nothing is marked either.
    function test_other_rows_mark_nothing() {
        const page = makePage(1280)
        const results = () => find(page, "welcomePage.results.apps").results
        type(page, "a")
        keyClick(Qt.Key_Down)
        compare(marked(page), ["chat_ui"])
        apps.setCatalog(catalogNames.map(n => app(n.toLowerCase() + "_ui", n === "Wallet" ? "A Wallet" : n, "ui_qml")))
        waitForRendering(page)
        compare(find(page, "welcomePage.results.apps").held, -1, "sorted again")
        keyClick(Qt.Key_Down)
        compare(marked(page), ["wallet_ui"])
        results().sourceModel = null
        results().sourceModel = apps
        waitForRendering(page)
        compare(marked(page), [])
    }

    // Until one is chosen, the best match, also when it comes later.
    function test_the_best_match_is_marked_when_it_comes() {
        setCatalog(["Chat"])
        const page = makePage(1280)
        type(page, "a")
        compare(marked(page), ["chat_ui"])
        setCatalog(["Chat", "Atlas"])
        waitForRendering(page)
        compare(marked(page), ["atlas_ui"])

        // Down with nothing to go through yet chooses nothing.
        apps.setCatalog([])
        waitForRendering(page)
        keyClick(Qt.Key_Down)
        compare(marked(page), [])
        setCatalog(catalogNames)
        waitForRendering(page)
        compare(marked(page), ["calendar_ui"])
    }

    // On "+N" as a result goes and the rest fit: its place is a tile's now,
    // not laid out yet. Enter in that moment opens nothing.
    function test_enter_as_the_last_tile_comes() {
        const names = ["Calendar", "Chat", "Mail", "Storage", "Swap", "Wallet"]
        const page = makePage(390)
        type(page, "a")
        const row = find(page, "welcomePage.results.apps")
        const shown = row.slots
        setCatalog(names.slice(0, shown + 2))
        waitForRendering(page)
        for (let i = 0; i < shown; ++i) keyClick(Qt.Key_Down)
        compare(marked(page), ["+N"])
        home.asked = []
        setCatalog(names.slice(0, shown + 1))
        keyClick(Qt.Key_Return)
        compare(home.asked, [])
        waitForRendering(page)
        compare(row.overflow, 0)
        verify(tile(row, names[shown].toLowerCase() + "_ui"), "all of them are tiles now")
        compare(marked(page), [], "nobody chose it")
    }

    // Held down, Enter asks once.
    function test_enter_held_asks_once() {
        const page = makePage(1280)
        type(page, "a")
        home.asked = []
        keyPress(Qt.Key_Return)
        for (let i = 0; i < 3; ++i) heldKey.repeat(page, Qt.Key_Return)
        keyRelease(Qt.Key_Return)
        compare(home.asked, ["openApp calendar_ui " + repo])
    }

    // The marked tile says what Enter would do, as one under the mouse, and
    // a screen reader has its name.
    function test_the_marked_tile_says_what_it_does() {
        const page = makePage(1280)
        type(page, "a")
        const row = find(page, "welcomePage.results.apps")
        const calendar = tile(row, "calendar_ui"), chat = tile(row, "chat_ui")
        verify(find(calendar, "appGridStateBadge").visible)
        verify(!find(chat, "appGridStateBadge").visible)
        compare(calendar.Accessible.name, "Calendar")
        verify(calendar.Accessible.selected)
        verify(!chat.Accessible.selected)
    }

    // Esc clears the search; with nothing to clear it is the window's.
    function test_esc_clears_the_search() {
        const page = makePage(1280)
        type(page, "a")
        find(page, "welcomePage.filterPackages").clicked()
        keyClick(Qt.Key_Escape)
        compare(find(page, "welcomePage.search").text, "")
        verify(!find(page, "welcomePage.searchResults").visible)
        verify(!escaped.count, "the page's own")
        type(page, "a")
        compare(marked(page), ["calendar_ui"], "the chip is cleared too")
        keyClick(Qt.Key_Escape)
        keyClick(Qt.Key_Escape)
        compare(escaped.count, 1, "the window's")
    }

    // Left and come back to (the shell clears it as it goes), the page starts
    // at its search, not at the card that was pressed.
    function test_a_cleared_page_starts_at_its_search() {
        const page = makePage(1280)
        const card = find(page, "welcomePage.discoverApplications")
        card.forceActiveFocus()
        tryVerify(() => card.activeFocus)
        page.clearSearch()
        verify(find(page, "welcomePage.search").textInput.activeFocus)
    }

    // Wherever the focus is on the page, typing goes into the search. A
    // button keeps its own keys, and a shortcut's letter isn't typing.
    function test_typing_anywhere_searches() {
        const page = makePage(1280)
        const card = find(page, "welcomePage.discoverApplications")
        const field = find(page, "welcomePage.search")
        card.forceActiveFocus()
        tryVerify(() => card.activeFocus)
        keyClick(Qt.Key_Space)
        compare(home.asked, ["discoverApps"], "Space presses the card")
        compare(field.text, "")
        keyClick(Qt.Key_W, Qt.ControlModifier)
        compare(field.text, "")
        verify(card.activeFocus)
        keyClick("w")
        keyClick("A", Qt.ShiftModifier)
        compare(field.text, "wA")
        verify(field.textInput.activeFocus)
        card.forceActiveFocus()
        keyClick("q", Qt.ControlModifier | Qt.AltModifier)
        compare(field.text, "wAq", "AltGr, as Windows sends it")
    }

    // The caret stays where it was left, and what is typed goes in there.
    function test_typing_elsewhere_goes_in_at_the_caret() {
        const page = makePage(1280)
        const field = find(page, "welcomePage.search")
        type(page, "storage")
        field.textInput.cursorPosition = 3
        find(page, "welcomePage.filterApps").forceActiveFocus()
        verify(!field.textInput.activeFocus)
        keyClick("x")
        keyClick("y")
        compare(field.text, "stoxyrage")
        compare(field.textInput.cursorPosition, 5)
    }

    // A result is marked only while Enter would open it: on a chip, Enter is
    // the chip's. Down goes back to the results, where they were left.
    function test_nothing_is_marked_while_a_chip_has_the_focus() {
        const page = makePage(1280)
        type(page, "a")
        keyClick(Qt.Key_Down)
        find(page, "welcomePage.filterApps").forceActiveFocus()
        compare(marked(page), [])
        keyClick(Qt.Key_Down)
        compare(marked(page), ["chat_ui"])
        verify(find(page, "welcomePage.search").textInput.activeFocus)
    }

    // No catalogue: nothing to search or discover.
    function test_without_a_catalogue() {
        home.catalogAvailable = false
        const page = makePage(1280)
        verify(!find(page, "welcomePage.scroller").visible)
    }
}

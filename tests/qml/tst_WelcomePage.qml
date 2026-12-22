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
    Component { id: searchComp; AppsFilterProxy {} }

    function initTestCase() {
        const rows = []
        for (const n of ["Wallet", "Chat", "Storage", "Notes", "Mail", "Swap", "Calendar"])
            rows.push(app(n.toLowerCase() + "_ui", n, "ui_qml"))
        rows.push(app("waku_module", "Waku", "core"))
        apps.setCatalog(rows)
    }

    function init() {
        failOnWarning(/Binding loop/)
        // Nothing but `home`: no global backend to fall back on.
        failOnWarning(/ReferenceError|TypeError/)
        home.asked = []
        home.catalogAvailable = true
        apps.uninstallAll()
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

    // No catalogue: nothing to search or discover.
    function test_without_a_catalogue() {
        home.catalogAvailable = false
        const page = makePage(1280)
        verify(!find(page, "welcomePage.scroller").visible)
    }
}

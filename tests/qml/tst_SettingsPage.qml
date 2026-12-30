import QtQuick
import QtTest

import Logos.Controls
import Logos.Theme

// Directory import: see tst_IntentChooserDialog.qml.
import "../../shell-common/Basecamp/Settings"

// SettingsPage with no shell around it: Settings' part of Basecamp's API is a
// fake with the contract's surface (contracts/basecamp_api_settings.lidl), and
// the theme manager another. What the service holds reaches the screens, each
// request reaches the service, and each answer, read after an event that
// carries nothing, reaches the screen that asked. There is no global `backend`
// here, so a page that read one would fail with a ReferenceError; this harness
// does define `themeManager`, which settings_boundary_test keeps out.
TestCase {
    id: testCase
    name: "SettingsPage"
    when: windowShown
    width: 1200
    height: 700

    ListModel {
        id: appsModel
        ListElement { name: "wallet_ui"; label: "Wallet"; statusText: "Not loaded"; isLoaded: false
                      isMainUi: false; hasMissingDeps: false; cpu: 0; memory: 0; version: "0.4.2"; description: "" }
    }
    ListModel {
        id: modulesModel
        ListElement { name: "storage_module"; label: "Storage"; statusText: "Loaded"; isLoaded: true
                      isMainUi: false; hasMissingDeps: false; cpu: 0; memory: 0; version: "0.4.1"; description: "" }
    }

    QtObject {
        id: service
        property var calls: []
        function record(call) { calls = calls.concat([call]); return true }

        readonly property string buildVersion: "0.5.0"
        readonly property bool portableBuild: false
        readonly property bool devPortableBuild: false
        readonly property bool reservesCatalogNames: true
        readonly property var buildCommits: []
        // main.cpp's: the page keeps a file there.
        property string userDirectory: testUserDirectory
        property bool repositoryManagement: true
        readonly property var protectedModules: ["package_manager"]
        readonly property var apps: appsModel
        readonly property var modules: modulesModel
        property bool loading: false
        property string downloadSource: "any"
        property bool downloadSourceAccepted: true
        property string downloadSourceError: ""
        property var repositories: [{ url: "https://default/", displayName: "Logos", isDefault: true, enabled: true }]
        property bool repositoriesLoading: false
        property string repositoryOperation: ""
        property string repositoryUrl: ""
        property bool repositoryAccepted: true
        property string repositoryError: ""
        property var trustedPublishers: [{ name: "publisher-1", keyName: "publisher-1", did: "did:jwk:other",
                                           displayName: "Other publisher", fingerprint: "AE21 6C2E",
                                           builtIn: false, addedAt: "2026-11-02T10:00:00Z" }]
        property string trustedPublisherChangeError: ""
        property var intentChoices: [{ intent: "test.echo", requester: "*", requesterName: "",
                                       provider: "intent_provider_b", providerName: "Provider B",
                                       createdAt: "2026-12-23T10:00:00Z" }]
        property int intentChoicesUnsaved: 0

        signal downloadSourceAnswered()
        signal repositoryAnswered()
        signal trustedPublisherChangeFailed()

        function openUserDirectory() { return record("openUserDirectory") }
        function loadApp(name) { return record("loadApp " + name) }
        function unloadApp(name) { return record("unloadApp " + name) }
        function refreshApps() { return record("refreshApps") }
        function loadModule(name) { return record("loadModule " + name) }
        function unloadModule(name) { return record("unloadModule " + name) }
        function refreshModules() { return record("refreshModules") }
        function refreshDownloadSource() { return record("refreshDownloadSource") }
        function setDownloadSource(source) { return record("setDownloadSource " + source) }
        function refreshRepositories() { return record("refreshRepositories") }
        function refreshCatalogs() { return record("refreshCatalogs") }
        function addRepository(url) { return record("addRepository " + url) }
        function removeRepository(url) { return record("removeRepository " + url) }
        function setRepositoryEnabled(url, enabled) { return record("setRepositoryEnabled " + url + " " + enabled) }
        function refreshTrustedPublishers() { return record("refreshTrustedPublishers") }
        function removeTrustedPublisher(keyName) { return record("removeTrustedPublisher " + keyName) }
        function revokeIntentChoice(intent, requester) { return record("revokeIntentChoice " + intent + " " + requester) }
        function revokeAllIntentChoices() { return record("revokeAllIntentChoices") }
        function installedFromPublisher(did) {
            record("installedFromPublisher " + did)
            return did === "did:jwk:other" ? ["wallet_ui"] : []
        }
        function moduleMethods(name) {
            record("moduleMethods " + name)
            return JSON.stringify([{ name: "ping", signature: "ping()" }])
        }
        function moduleEvents(name) { record("moduleEvents " + name); return "[]" }
        function callModuleMethod(name, method, parametersJson, argsJson) {
            record("callModuleMethod " + name + " " + method)
            return JSON.stringify({ result: "pong" })
        }
    }

    QtObject {
        id: fakeThemes
        property var calls: []
        property url picture: ""
        // Answered later, as the real one answers from another thread.
        signal checked(url file, var result)
        function startCheck(file) {
            calls = calls.concat(["startCheck " + file])
            Qt.callLater(() => checked(file, { ok: true, id: "dusk", name: "Dusk", author: "Ann", replaces: "",
                                               warnings: [], errors: [] }))
        }
        function install(file, replacing) {
            calls = calls.concat(["install " + file + (replacing ? " replacing " + replacing : "")])
            return { ok: true, id: "dusk", name: "Dusk", warnings: [], errors: [] }
        }
        function select(themeId) { calls = calls.concat(["select " + themeId]) }
        function preview(themeId) { calls = calls.concat(["preview " + themeId]); return true }
        property string saved: "dark"
        property string densityChoice: ""
        readonly property string defaultDensity: "touch"
        function setDensity(density) { calls = calls.concat(["setDensity " + density]); return true }
        function remove(themeId) {
            calls = calls.concat(["remove " + themeId])
            return { ok: true, name: "Dusk", errors: [] }
        }
    }

    Component {
        id: pageComp
        SettingsPage { settings: service; themes: fakeThemes }
    }

    readonly property var defaultRepositories: [{ url: "https://default/", displayName: "Logos",
                                                  isDefault: true, enabled: true }]

    function init() {
        failOnWarning(/ReferenceError|TypeError/)
        service.repositoryManagement = true
        service.repositories = defaultRepositories
        service.repositoryOperation = ""
        service.repositoryUrl = ""
        service.repositoryAccepted = true
        service.repositoryError = ""
        service.downloadSourceAccepted = true
        service.downloadSourceError = ""
        service.trustedPublisherChangeError = ""
        fakeThemes.calls = []
        fakeThemes.densityChoice = ""
        fakeThemes.saved = "dark"
        fakeThemes.picture = ""
        service.userDirectory = testUserDirectory
    }

    // A page whose own first requests are done, with none recorded yet.
    function makePage() {
        const page = createTemporaryObject(pageComp, testCase, { width: testCase.width, height: testCase.height })
        verify(page)
        waitForRendering(page)
        wait(0)
        service.calls = []
        // No theme used yet: the file outlives a page.
        findChild(page, "settingsPage.appearanceStore").usedThemes = "[]"
        return page
    }

    function view(page) { return findChild(page, "settingsPage.view") }

    // The LogosSections inside: the child with the sections' list.
    function sections(page) {
        const v = view(page)
        for (let i = 0; i < v.children.length; ++i)
            if (v.children[i].listItem !== undefined)
                return v.children[i]
        return null
    }

    // Where Basecamp manages no repositories (standalone), neither their
    // section nor Trusted Publishers is offered.
    function test_with_no_repositories_managed_their_sections_are_gone() {
        compare(sections(makePage()).listItem.count, 7)
        service.repositoryManagement = false
        compare(sections(makePage()).listItem.count, 5)
    }

    function test_the_screens_show_what_the_service_holds() {
        const page = makePage()
        const v = view(page)
        verify(v)
        compare(v.repositories, service.repositories)
        compare(v.trustedPublishers, service.trustedPublishers)
        compare(v.uiModulesModel, appsModel)
        compare(v.coreModulesModel, modulesModel)
        compare(v.protectedModules, ["package_manager"])
        compare(v.buildVersion, "0.5.0")
        compare(v.userDirectory, testUserDirectory)
        verify(!!findChild(page, "repositories.remove.https://default/"))

        service.repositories = service.repositories.concat([{ url: "https://added/", displayName: "Added", enabled: true }])
        compare(v.repositories.length, 2, "the list follows the service")
        tryVerify(() => !!findChild(page, "repositories.remove.https://added/"))
    }

    // Settings > Intents lists the service's remembered choices as they
    // change: one remembered or revoked anywhere shows at once.
    function test_intents_follow_the_service() {
        const page = makePage()
        const v = view(page)
        compare(v.intentChoices, service.intentChoices)
        sections(page).currentIndex = 4
        tryVerify(() => !!findChild(page, "intents.choice.test.echo.*"))
        findChild(page, "intents.revoke.test.echo.*").clicked()
        compare(service.calls, ["revokeIntentChoice test.echo *"])
        service.intentChoices = []
        tryVerify(() => !findChild(page, "intents.choice.test.echo.*"))
        compare(findChild(page, "intentsView").choices.length, 0)
        const line = findChild(page, "intents.saveFailed")
        verify(!line.shown)
        service.intentChoicesUnsaved = 1
        verify(line.shown, "how many a restart changes reaches the screen")
        compare(line.message, "Couldn't save. 1 change to remembered choices is lost after a restart.")
    }

    function test_each_request_reaches_the_service() {
        const page = makePage()
        const v = view(page)
        v.repositoryAddRequested("https://added/")
        v.repositoryRemoveRequested("https://added/")
        v.repositoryEnabledRequested("https://default/", false)
        v.repositoryRefreshRequested()
        v.downloadSourceRequested("http")
        v.trustedPublisherRemoveRequested("publisher-1")
        v.appsRefreshRequested()
        v.appLoadRequested("wallet_ui")
        v.appUnloadRequested("wallet_ui")
        v.modulesRefreshRequested()
        v.moduleLoadRequested("storage_module")
        v.moduleUnloadRequested("storage_module")
        v.openUserDirectoryRequested()
        v.intentChoiceRevokeRequested("test.echo", "*")
        v.allIntentChoicesRevokeRequested()
        compare(service.calls, ["addRepository https://added/", "removeRepository https://added/",
                                "setRepositoryEnabled https://default/ false", "refreshCatalogs",
                                "setDownloadSource http", "removeTrustedPublisher publisher-1",
                                "refreshApps", "loadApp wallet_ui", "unloadApp wallet_ui",
                                "refreshModules", "loadModule storage_module", "unloadModule storage_module",
                                "openUserDirectory", "revokeIntentChoice test.echo *",
                                "revokeAllIntentChoices"])

        // A section that shows asks for its lists a turn later.
        service.calls = []
        v.repositoriesBecameVisible()
        v.trustedPublishersRefreshRequested()
        v.appsInspectorBecameVisible()
        v.moduleInspectorBecameVisible()
        tryCompare(service, "calls", ["refreshRepositories", "refreshDownloadSource", "refreshTrustedPublishers",
                                      "refreshApps", "refreshModules"])
    }

    function test_themes_go_to_the_theme_manager_it_is_given() {
        const page = makePage()
        const v = view(page)
        // Chosen in Appearance, checked in the background, then installed once
        // the answer comes (it would replace nothing), and not switched to.
        findChild(page, "settingsView.appearance").chooseFile("file:///tmp/dusk.json")
        compare(fakeThemes.calls, ["startCheck file:///tmp/dusk.json"])
        tryCompare(fakeThemes, "calls", ["startCheck file:///tmp/dusk.json", "install file:///tmp/dusk.json"])
        v.themeInstallRequested("file:///tmp/dusk2.json", "dusk")
        // Its answers reach Appearance, which offers to try it (the page
        // isn't in a window here, so the dialog says it but can't open).
        compare(findChild(page, "themeTrialDialog").title, "Added “Dusk”")
        v.themePreviewRequested("dusk")
        v.themeSelectRequested("light")
        v.themeRemoveRequested("dusk")
        v.densityRequested("touch")
        compare(fakeThemes.calls, ["startCheck file:///tmp/dusk.json", "install file:///tmp/dusk.json",
                                   "install file:///tmp/dusk2.json replacing dusk", "preview dusk",
                                   "select light", "remove dusk", "setDensity touch"])
        // The choice and the device's default reach Appearance.
        const slider = findChild(page, "appearance.densitySlider")
        verify(findChild(page, "appearance.densityMatchSwitch").checked)
        compare(slider.value, 2, "the device's: Touch")
        fakeThemes.densityChoice = "compact"
        verify(!findChild(page, "appearance.densityMatchSwitch").checked)
        compare(slider.value, 0)
    }

    // The added themes used are kept in the user directory: a page made
    // later knows them, and a new version is to try again.
    function test_the_themes_used_are_remembered() {
        const page = makePage()
        const v = view(page)
        const store = findChild(page, "settingsPage.appearanceStore")
        const location = String(store.location)
        verify(location.indexOf("file://") === 0 && location.endsWith("/appearance.ini"), location)
        verify(decodeURIComponent(location).indexOf(testUserDirectory) >= 0, location)
        v.themeUsedRequested("dusk", true)
        v.themeUsedRequested("dawn", true)
        compare(v.usedThemes, ["dusk", "dawn"])
        v.themeInstallRequested("file:///tmp/dusk2.json", "dusk")
        compare(v.usedThemes, ["dawn"])
        page.destroy()
        wait(0)
        const later = createTemporaryObject(pageComp, testCase, { width: testCase.width, height: testCase.height })
        compare(view(later).usedThemes, ["dawn"])
    }

    // An added theme saved counts as used, one saved before Basecamp asked
    // to try themes too; a built-in one isn't listed.
    function test_the_saved_theme_counts_as_used() {
        const page = makePage()
        const v = view(page)
        fakeThemes.saved = "test.sample"
        compare(v.usedThemes, ["test.sample"])
        fakeThemes.saved = "light"
        compare(v.usedThemes, ["test.sample"])
        v.themeUsedRequested("test.sample", false)
        page.destroy()
        wait(0)
        fakeThemes.saved = "test.gradient"
        const later = createTemporaryObject(pageComp, testCase, { width: testCase.width, height: testCase.height })
        compare(view(later).usedThemes, ["test.gradient"])
    }

    // The file's URL keeps the user directory's every character.
    function test_the_store_is_in_the_user_directory_data() {
        return [
            { tag: "posix", dir: "/home/me/Logos", url: "file:///home/me/Logos/appearance.ini" },
            // Qt shows a space as it is; '#', '%' and '?' stay in the path.
            { tag: "odd characters", dir: "/home/me/a b#c%d?e", url: "file:///home/me/a b%23c%25d%3Fe/appearance.ini" },
            { tag: "windows", dir: "C:\\Users\\me\\Logos", url: "file:///C%3A/Users/me/Logos/appearance.ini" },
            { tag: "unc", dir: "\\\\srv\\share\\Logos", url: "file:////srv/share/Logos/appearance.ini" },
        ]
    }
    function test_the_store_is_in_the_user_directory(data) {
        service.userDirectory = data.dir
        // Not makePage(), which writes: nothing is changed, so nothing is written.
        const page = createTemporaryObject(pageComp, testCase, { width: testCase.width, height: testCase.height })
        compare(String(findChild(page, "settingsPage.appearanceStore").location), data.url)
    }

    // What isn't a list of ids, hand-edited or older, counts as none used.
    function test_a_stored_list_that_isnt_one_counts_as_none() {
        const page = makePage()
        const store = findChild(page, "settingsPage.appearanceStore")
        store.usedThemes = "not json"
        compare(view(page).usedThemes, [])
        store.usedThemes = "{\"dusk\": true}"
        compare(view(page).usedThemes, [])
        store.usedThemes = "[1, \"dusk\", null]"
        compare(view(page).usedThemes, ["dusk"])
    }

    // The page shows the current theme's picture; a safe start's theme set
    // aside, and the theme saved, reach Appearance.
    function test_the_picture_and_a_set_aside_theme_reach_the_view() {
        const page = makePage()
        const v = view(page)
        compare(v.picture.toString(), "")
        fakeThemes.picture = "image://logos-theme/dusk/0123456789abcdef"
        compare(v.picture.toString(), "image://logos-theme/dusk/0123456789abcdef")
        page.themeSetAside = { id: "dusk", reason: "asked" }
        compare(findChild(page, "settingsPage.view").themeSetAside.id, "dusk")
        // Offered only while it is the theme saved: `saved` reaches Appearance.
        page.themeSetAside = { id: "test.sample", reason: "asked" }
        const notice = findChild(page, "appearance.setAsideNotice")
        verify(!notice.shown)
        fakeThemes.saved = "test.sample"
        verify(notice.shown)
    }

    function test_each_answer_reaches_the_screen_that_asked() {
        const page = makePage()
        const banner = findChild(page, "repositories.errorBanner")
        verify(banner)

        service.repositoryOperation = "add"
        service.repositoryUrl = "https://bad/"
        service.repositoryAccepted = false
        service.repositoryError = "fetch failed: https://bad/"
        service.repositoryAnswered()
        compare(banner.message, "fetch failed: https://bad/")
        verify(banner.shown)

        service.downloadSourceAccepted = false
        service.downloadSourceError = "no node to download through"
        service.downloadSourceAnswered()
        compare(banner.message, "no node to download through")

        service.repositoryOperation = "remove"
        service.repositoryAccepted = true
        service.repositoryError = ""
        service.repositoryAnswered()
        compare(banner.message, "", "an accepted change clears it")

        const failure = findChild(page, "trustedPublishers.failure")
        verify(failure)
        service.trustedPublisherChangeError = "the key file is read-only"
        service.trustedPublisherChangeFailed()
        compare(failure.message, "the key file is read-only")
        verify(failure.shown)
    }

    // A publisher's delete dialog names the apps installed from it: the view
    // asks, and the page answers from the service.
    function test_the_publisher_dialog_asks_the_service() {
        const page = makePage()
        sections(page).currentIndex = 6
        // Its rows are made once the section is laid out.
        tryVerify(() => !!findChild(page, "trustedPublishers.remove.publisher-1"))
        // The section's own refresh, a turn later, isn't this test's.
        wait(0)
        service.calls = []
        findChild(page, "trustedPublishers.remove.publisher-1").clicked()
        compare(service.calls, ["installedFromPublisher did:jwk:other"])
        const message = findChild(page, "trustedPublishers.removeConfirm.message")
        verify(message.text.indexOf("keep working: wallet_ui.") >= 0, message.text)
        findChild(page, "trustedPublishers.removeConfirm.cancel").clicked()
    }

    // The Module Inspector's Interface screen asks the page's service, not
    // anything global, through the views between.
    function test_the_interface_screen_asks_the_service() {
        const page = makePage()
        findChild(page, "moduleInspectorView").openInterface("storage_module")
        const iface = findChild(page, "pluginInterfaceView")
        verify(iface)
        tryCompare(iface, "pluginName", "storage_module")
        compare(iface.methods.length, 1)
        verify(service.calls.indexOf("moduleMethods storage_module") >= 0, JSON.stringify(service.calls))
        verify(service.calls.indexOf("moduleEvents storage_module") >= 0, JSON.stringify(service.calls))

        const call = findChild(page, "pluginInterface.call.ping")
        verify(call)
        call.clicked()
        verify(service.calls.indexOf("callModuleMethod storage_module ping") >= 0, JSON.stringify(service.calls))
        verify(iface.resultText.indexOf("pong") >= 0, iface.resultText)
    }
}

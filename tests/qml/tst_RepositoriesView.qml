import QtQuick
import QtTest

// Directory import, not `import Basecamp.Settings` — see tst_IntentInstallDialog.
import "../../src/Basecamp/Settings"

TestCase {
    name: "RepositoryContract"
    when: windowShown
    // A TestCase starts hidden; the view takes clicks only if this shows.
    visible: true
    width: 900
    height: 700

    // A row's switch and trash button share its top line. The trash button
    // removes a repository at once, but asks first for the default one.
    function test_a_rows_trash_button() {
        var view = createTemporaryObject(viewComp, testCase, { repositories: [
            { url: "https://default/", displayName: "Logos", isDefault: true, enabled: true },
            { url: "https://added/", displayName: "Added", description: "Someone's packages", enabled: false }] })
        removeSpy.target = view
        removeSpy.clear()
        tryVerify(function() { return !!findChild(view, "repositories.remove.https://added/") })
        waitForRendering(view)

        var toggle = findChild(view, "repositories.enableSwitch.https://added/")
        var trash = findChild(view, "repositories.remove.https://added/")
        compare(trash.parent, toggle.parent, "on the switch's line")
        verify(trash.x > toggle.x, "after the switch")
        mouseClick(trash)
        compare(removeSpy.count, 1)
        compare(removeSpy.signalArguments[0][0], "https://added/")

        mouseClick(findChild(view, "repositories.remove.https://default/"))
        var cancel = findChild(view, "repositories.removeConfirm.cancel")
        tryVerify(function() { return cancel.visible })
        compare(removeSpy.count, 1, "the default is not removed without asking")
        // Until laid out, the dialog's buttons sit on top of each other.
        waitForRendering(testCase)
        mouseClick(cancel)
        compare(removeSpy.count, 1)
    }

    // A read that failed leaves the rows shown and says why; the next read
    // that works clears it, but not a change the downloader refused.
    function test_a_failed_read_keeps_the_rows_and_says_why() {
        var view = createTemporaryObject(viewComp, testCase, { repositories: [
            { url: "https://added/", displayName: "Added", enabled: true }] })
        var banner = findChild(view, "repositories.errorBanner")
        var why = "Couldn't read the repositories: package_downloader did not answer within 30 s."

        view.reportOperationResult("list", "", false, why)
        compare(banner.message, why)
        verify(banner.shown)
        verify(!!findChild(view, "repositories.remove.https://added/"), "the row stays")

        view.reportOperationResult("list", "", true, "")
        compare(banner.message, "")

        view.reportOperationResult("add", "https://bad/", false, "Not a repository")
        view.reportOperationResult("list", "", true, "")
        compare(banner.message, "Not a repository")
    }

    // basecamp#534: Refresh says it is running until it answers, then when it
    // answered, or which repositories failed.
    function test_refresh_says_how_it_went() {
        var view = createTemporaryObject(viewComp, testCase, { repositories: [
            { url: "https://default/", displayName: "Logos", isDefault: true, enabled: true }] })
        refreshSpy.target = view
        refreshSpy.clear()
        var button = findChild(view, "repositories.refreshButton")
        var refreshedAt = findChild(view, "repositories.refreshedAt")
        var banner = findChild(view, "repositories.errorBanner")
        tryVerify(function() { return button.visible })
        waitForRendering(view)
        mouseClick(button)
        compare(refreshSpy.count, 1)

        view.loading = true
        compare(button.text, "Refreshing…")
        compare(button.enabled, false)
        verify(!refreshedAt.visible)

        view.reportOperationResult("refresh", "", true, "")
        view.loading = false
        verify(refreshedAt.visible)
        verify(refreshedAt.text.indexOf("Refreshed at ") === 0, refreshedAt.text)
        verify(!banner.shown)

        view.reportOperationResult("refresh", "", false, "https://added/logos-repo.json: index unavailable")
        verify(banner.shown)
        compare(banner.message.split("\n"), ["Some repositories couldn't be refreshed:",
                                              "https://added/logos-repo.json: index unavailable"])
        // The list read that follows a refresh leaves its error up.
        view.reportOperationResult("list", "", true, "")
        verify(banner.message.indexOf("Some repositories couldn't be refreshed:") === 0, banner.message)
    }

    // The offline catalogue is the one source: what the card says and offers in each state.
    function test_offline_catalogue_card_data() {
        return [
            { tag: "nowhere", catalogue: {}, says: "takes no catalogue from here", add: false, remove: false },
            { tag: "empty", catalogue: { kind: "empty", apps: [], step: "" }, says: "There is no app to install yet. Download",
              add: true, remove: false },
            { tag: "in use", catalogue: { kind: "inUse", apps: ["a_ui 1.0.0", "b_ui 2.0.0"], step: "" },
              says: "in the App Manager: a_ui 1.0.0, b_ui 2.0.0.", add: true, remove: true },
            { tag: "not in use", catalogue: { kind: "notInUse", apps: ["a_ui 1.0.0"], step: "" }, says: "Add it once more.",
              add: true, remove: true },
            { tag: "waiting", catalogue: { kind: "empty", apps: [], step: "waiting" }, says: "Waiting until the install",
              add: false, remove: false },
            { tag: "adding", catalogue: { kind: "inUse", apps: ["a_ui 1.0.0"], step: "adding" }, says: "Adding the catalogue",
              add: false, remove: false }
        ]
    }

    function test_offline_catalogue_card(data) {
        const view = createTemporaryObject(viewComp, testCase, { catalogue: data.catalogue })
        const text = findChild(view, "catalogue.text")
        verify(text.text.indexOf(data.says) >= 0, text.text)
        compare(findChild(view, "catalogue.addButton").enabled, data.add)
        const remove = findChild(view, "catalogue.removeButton")
        compare(remove.visible && remove.enabled, data.remove)
        verify(!findChild(view, "repositories.urlField"), "no field for an address")
    }

    function test_offline_catalogue_buttons() {
        const view = createTemporaryObject(viewComp, testCase, { catalogue: { kind: "inUse", apps: ["a_ui 1.0.0"], step: "" } })
        catalogueAddSpy.target = view
        catalogueRemoveSpy.target = view
        waitForRendering(view)
        mouseClick(findChild(view, "catalogue.addButton"))
        compare(catalogueAddSpy.count, 1)

        mouseClick(findChild(view, "catalogue.removeButton"))
        const confirm = findChild(view, "catalogue.removeConfirm.confirm")
        tryVerify(function() { return confirm.visible })
        compare(catalogueRemoveSpy.count, 0, "not without asking")
        waitForRendering(testCase)
        mouseClick(confirm)
        compare(catalogueRemoveSpy.count, 1)
    }

    SignalSpy { id: catalogueAddSpy; signalName: "catalogueAddRequested" }
    SignalSpy { id: catalogueRemoveSpy; signalName: "catalogueRemoveRequested" }
    Component { id: viewComp; RepositoriesView { width: 760; height: 600 } }
    SignalSpy { id: removeSpy; signalName: "removeRequested" }
    SignalSpy { id: refreshSpy; signalName: "refreshRequested" }

    property var testCase: this
}

import QtQuick
import QtTest

// Directory import, not `import Basecamp.Settings` — see tst_IntentInstallDialog.
import "../../shell-common/Basecamp/Settings"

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

    // Logos's catalogue, off or removed, brings nothing of Logos's and
    // teaches none of its new names: its row says so while it is off, and
    // the dialog before it is removed.
    function test_logoss_catalogue_off_or_removed_says_what_stops() {
        var view = createTemporaryObject(viewComp, testCase, { repositories: [
            { url: "https://default/", displayName: "Logos", isDefault: true, enabled: false },
            { url: "https://added/", displayName: "Added", enabled: false }] })
        var off = findChild(view, "repositories.off.https://default/")
        tryVerify(function() { return !!off && off.visible })
        compare(off.text, "Off: Basecamp gets no apps or updates from Logos, and doesn't learn "
                          + "the names of new Logos packages.")
        verify(!findChild(view, "repositories.off.https://added/").visible, "only Logos's says it")
        view.repositories = [{ url: "https://default/", displayName: "Logos", isDefault: true, enabled: true }]
        tryVerify(function() { return !findChild(view, "repositories.off.https://default/").visible })

        compare(findChild(view, "repositories.removeConfirm").message,
                "The default repository is Logos's catalogue. Without it, Basecamp gets no apps "
                + "or updates from Logos, and doesn't learn the names of new Logos packages, so "
                + "another publisher could use one. The names it has learned stay Logos's. "
                + "Copy the URL first if you want to restore it later — you can re-add it "
                + "by pasting it into the \"Add a repository\" field. If you just want to "
                + "stop it for a while, turn it off with the switch instead.")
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

    Component { id: viewComp; RepositoriesView { width: 760; height: 600 } }
    SignalSpy { id: removeSpy; signalName: "removeRequested" }
    SignalSpy { id: refreshSpy; signalName: "refreshRequested" }

    property var testCase: this
}

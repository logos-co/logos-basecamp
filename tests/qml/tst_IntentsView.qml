import QtQuick
import QtTest

import Logos.Controls
import Logos.Theme

// Directory import: see tst_IntentChooserDialog.qml.
import "../../shell-common/Basecamp/Settings"
import "FitChecks.js" as FitChecks

// Settings > Intents (#612): what the intent chooser was told to remember,
// each with Revoke, and Revoke all, which asks first. The view takes the rows
// and says what the person asked for; SettingsPage hands both on.
TestCase {
    id: testCase
    name: "IntentsView"
    when: windowShown
    width: 1200
    height: 700

    Component {
        id: viewComp
        IntentsView {}
    }

    readonly property var twoChoices: [
        { intent: "test.echo", requester: "intent_requester_demo", requesterName: "Intent Requester",
          provider: "intent_provider_b", providerName: "Provider B", createdAt: "2026-12-23T10:00:00Z" },
        { intent: "wallet.send", requester: "*", requesterName: "",
          provider: "wallet_ui", providerName: "Wallet", createdAt: "2026-12-20T09:00:00Z" }
    ]

    // The longest a real row gets: display names from manifests, and an
    // intent named as specifically as the guide allows.
    readonly property var longChoices: [
        { intent: "ai.session.summarise-the-conversation", requester: "fileverse_documents_ui",
          requesterName: "Fileverse Documents and Collaborative Spreadsheets",
          provider: "ai_gateway_ui", providerName: "AI Gateway with Local and Remote Models",
          createdAt: "2026-12-23T10:00:00Z" },
        { intent: "wallet.send", requester: "*", requesterName: "",
          provider: "wallet_ui", providerName: "Logos Wallet for the Blockchain and Execution Zone",
          createdAt: "2026-12-20T09:00:00Z" }
    ]

    SignalSpy { id: revokeSpy; signalName: "revokeRequested" }
    SignalSpy { id: revokeAllSpy; signalName: "revokeAllRequested" }

    function makeView(w, choices) {
        Theme.viewWidth = w
        const view = createTemporaryObject(viewComp, testCase.Window.window.contentItem,
                                           { width: w, height: testCase.height, choices: choices })
        verify(view)
        revokeSpy.clear()
        revokeAllSpy.clear()
        revokeSpy.target = view
        revokeAllSpy.target = view
        waitForRendering(view)
        return view
    }

    function init() { failOnWarning(/Binding loop/) }
    function cleanup() { Theme.viewWidth = 0 }

    function row(view, intent, requester) {
        return findChild(view, "intents.choice." + intent + "." + requester)
    }

    // Who asks and who answers, by the names the person knows the apps by;
    // "any app" is the view's to word, never a row's.
    function test_each_choice_says_who_asks_and_who_answers() {
        const view = makeView(1200, twoChoices)
        const mine = row(view, "test.echo", "intent_requester_demo")
        verify(mine)
        compare(mine.title, "test.echo")
        compare(mine.subtitle, "When Intent Requester asks, Provider B answers")
        compare(mine.caption, "Since " + new Date("2026-12-23T10:00:00Z").toLocaleDateString(Qt.locale(), "d MMM yyyy"))
        const anyApp = row(view, "wallet.send", "*")
        verify(anyApp)
        compare(anyApp.subtitle, "When any app asks, Wallet answers")
    }

    // A name is the app's own claim: one that reads "%2" stays as it is.
    function test_a_name_is_shown_as_it_reads() {
        const view = makeView(1200, [{ intent: "test.echo", requester: "odd_ui", requesterName: "%2 app",
                                       provider: "p", providerName: "%1", createdAt: "" }])
        const odd = row(view, "test.echo", "odd_ui")
        compare(odd.subtitle, "When %2 app asks, %1 answers")
        compare(odd.caption, "", "no date, no line")
    }

    function test_revoke_asks_for_that_choice_alone() {
        const view = makeView(1200, twoChoices)
        const revoke = findChild(view, "intents.revoke.wallet.send.*")
        verify(revoke)
        // Each names its row: intent and requester are what tell two apart.
        compare(revoke.Accessible.name, "Revoke: wallet.send, when any app asks")
        compare(findChild(view, "intents.revoke.test.echo.intent_requester_demo").Accessible.name,
                "Revoke: test.echo, when Intent Requester asks")
        mouseClick(revoke)
        compare(revokeSpy.count, 1)
        compare(revokeSpy.signalArguments[0][0], "wallet.send")
        compare(revokeSpy.signalArguments[0][1], "*")
        compare(revokeAllSpy.count, 0)
    }

    // A row does nothing itself: its Revoke is its one tab stop.
    function test_a_row_takes_no_focus_its_revoke_does() {
        const view = makeView(1200, twoChoices)
        const mine = row(view, "test.echo", "intent_requester_demo")
        verify(!mine.interactive)
        verify(findChild(view, "intents.revoke.test.echo.intent_requester_demo").activeFocusOnTab)
    }

    // Revoke all can't be undone in one click, so it asks; Cancel keeps all.
    function test_revoke_all_asks_first() {
        const view = makeView(1200, twoChoices)
        const all = findChild(view, "intents.revokeAll")
        verify(all && all.visible)
        const dialog = findChild(view, "intents.revokeAllConfirm")
        verify(dialog)
        mouseClick(all)
        tryVerify(() => dialog.opened)
        compare(revokeAllSpy.count, 0, "nothing goes before the person confirms")

        mouseClick(findChild(view, "intents.revokeAllConfirm.cancel"))
        tryVerify(() => !dialog.visible)
        compare(revokeAllSpy.count, 0)

        mouseClick(all)
        tryVerify(() => dialog.opened)
        mouseClick(findChild(view, "intents.revokeAllConfirm.confirm"))
        tryVerify(() => !dialog.visible)
        compare(revokeAllSpy.count, 1)
        compare(revokeSpy.count, 0)
    }

    // Nothing remembered: the page says how something gets here, and offers
    // nothing to revoke.
    function test_nothing_remembered_says_how() {
        const view = makeView(1200, [])
        const empty = findChild(view, "intents.empty")
        verify(empty && empty.visible)
        compare(empty.title, "Nothing remembered")
        verify(!findChild(view, "intents.revokeAll").visible)
        verify(!findChild(view, "intents.list").visible)
    }

    // The list is the rows it is given, as they change: a choice remembered
    // or revoked shows at once.
    function test_the_list_follows_the_choices() {
        const view = makeView(1200, [])
        view.choices = twoChoices
        tryVerify(() => !!row(view, "wallet.send", "*"))
        verify(!findChild(view, "intents.empty").visible)
        view.choices = [twoChoices[0]]
        tryVerify(() => !row(view, "wallet.send", "*"))
        verify(!!row(view, "test.echo", "intent_requester_demo"))
        view.choices = []
        tryVerify(() => findChild(view, "intents.empty").visible)
    }

    // A revoke the rules file didn't take holds only until a restart: the
    // page says so under the list, for what it revoked, and clears the line
    // once a save works again. Basecamp says only that the save failed.
    function test_a_revoke_that_couldnt_be_saved_says_so() {
        const view = makeView(1200, twoChoices)
        const line = findChild(view, "intents.saveFailed")
        verify(line)
        view.saveFailed = true
        verify(!line.shown, "nothing revoked here: nothing to say")

        view.saveFailed = false
        mouseClick(findChild(view, "intents.revoke.wallet.send.*"))
        view.choices = [twoChoices[0]]
        wait(50)
        verify(!line.shown, "a revoke that was saved says nothing")
        view.saveFailed = true
        tryVerify(() => line.shown)
        compare(line.message, "Couldn't save. This choice comes back after a restart.")
        compare(line.severity, LogosNotice.Error)
        // Under the list, not over it.
        const list = findChild(view, "intents.list")
        tryVerify(() => line.mapToItem(view, 0, 0).y >= list.mapToItem(view, 0, list.height).y)

        view.saveFailed = false
        tryVerify(() => !line.shown, 5000, "the next save that works clears it")
    }

    function test_revoke_all_that_couldnt_be_saved_counts_them() {
        const view = makeView(1200, twoChoices)
        const line = findChild(view, "intents.saveFailed")
        mouseClick(findChild(view, "intents.revokeAll"))
        const dialog = findChild(view, "intents.revokeAllConfirm")
        tryVerify(() => dialog.opened)
        mouseClick(findChild(view, "intents.revokeAllConfirm.confirm"))
        view.choices = []
        view.saveFailed = true
        tryVerify(() => line.shown)
        compare(line.message, "Couldn't save. These 2 choices come back after a restart.")
        verify(findChild(view, "intents.empty").visible)
    }

    // At Settings' narrowest (a 390 px window leaves it about 290), on a
    // tablet and a desktop, with the longest names: nothing past the sides,
    // long names wrap, and each Revoke stays on screen.
    function test_fits_with_long_names_data() {
        return [290, 700, 1280].map(width => ({ tag: String(width), width: width }))
    }

    function test_fits_with_long_names(data) {
        const view = makeView(data.width, longChoices)
        const found = FitChecks.overflow(view)
        verify(found.length === 0, "past the sides: " + found.map(item => FitChecks.describe(item, view)).join("; "))
        for (const name of ["intents.revokeAll", "intents.revoke.wallet.send.*",
                            "intents.revoke.ai.session.summarise-the-conversation.fileverse_documents_ui"]) {
            const item = findChild(view, name)
            verify(item && item.visible, name + " is shown")
            const left = item.mapToItem(view, 0, 0).x
            verify(left >= 0 && left + item.width <= view.width, name + " is inside the view")
        }
        const wide = row(view, "wallet.send", "*")
        verify(wide.subtitleWraps, "a long name wraps rather than lose its end")
    }
}

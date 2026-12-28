import QtQuick
import QtTest

// Directory imports, not `import Basecamp.Shell` — see tst_IntentInstallDialog.
import "../../src/Basecamp/Shell"
import "../../src/Basecamp/Settings"
import Basecamp.Common

// What the person's own access rules (own-changes) do in this run: the sentences, the notice, and the page Permissions.
TestCase {
    id: testCase
    name: "OwnRules"
    when: windowShown
    visible: true   // else no item in it counts as visible
    width: 900
    height: 700

    // The overlay asks for `backend` by this name.
    QtObject {
        id: backend
        signal ownRulesTold(var facts)
        signal appRunsUncovered(string app)
        signal appReachChanged(var lines)
    }

    function app(name, counts) {
        return Object.assign({ app: name, stay: 0, oneVersion: 0, wait: 0, another: 0, several: 0, unknown: 0, former: 0 }, counts)
    }
    function facts(apps, more) {
        return Object.assign({ readable: true, folder: "SESSION", apps: apps, asBefore: 0, refused: 0 }, more || {})
    }

    function test_nothing_to_say() {
        compare(OwnRules.lines(null, 0).length, 0)
        compare(OwnRules.lines({}, 0).length, 0)
        compare(OwnRules.lines(facts([]), 0).length, 0)
    }

    function test_one_app_that_is_gone() {
        const f = facts([app("chess", { stay: 1, wait: 2 })])
        compare(OwnRules.title(f), "One of your apps is not installed, but has rules")
        const lines = OwnRules.lines(f, 3)
        compare(lines.length, 2)
        compare(lines[0], "chess: the rule that forbids something stays in force. The 2 rules that allow something wait until the same app, "
                          + "from the same publisher, is installed again.")
        compare(lines[1], "To change your rules, edit own-changes in SESSION.")
        compare(OwnRules.title(facts([app("a", { wait: 1 }), app("b", { stay: 1 })])), "2 apps are not installed, but have rules")
    }

    function test_an_app_from_somebody_else_is_told_as_that() {
        const f = facts([app("chess", { another: 1 })])
        compare(OwnRules.title(f), "Some of your own rules do less than they say")
        const line = OwnRules.lines(f, 3)[0]
        verify(line.indexOf("signed with another key") > 0, line)
        verify(line.indexOf("if the app comes from somebody else") > 0, line)
        verify(line.indexOf("logs/launcher.log") > 0, line)
    }

    function test_every_case_has_words() {
        for (const [counts, words] of [[{ stay: 3, oneVersion: 1 }, "1 of them for the version that you had."],
                                       [{ stay: 1, oneVersion: 1 }, "It holds for the version that you had."],
                                       [{ former: 1 }, "another version now"],
                                       [{ several: 1 }, "more than one app of this name"],
                                       [{ unknown: 1 }, "nobody knows who signed it"]]) {
            const line = OwnRules.lines(facts([app("chess", counts)]), 0)[0]
            verify(line.startsWith("chess: ") && line.indexOf(words) > 0, line)
        }
        for (const [more, words] of [[{ asBefore: 1 }, "cannot read one of your rules"], [{ asBefore: 2 }, "cannot read 2 of your rules"],
                                     [{ refused: 1 }, "does not take one of your rules"], [{ refused: 2 }, "does not take 2 of your rules"],
                                     [{ taken: 1 }, "It is in own-changes now, and holds."], [{ taken: 2 }, "They are in own-changes now, and hold."],
                                     [{ gone: 1 }, "It does not hold any more."], [{ gone: 2 }, "They do not hold any more."],
                                     [{ unmatched: 1 }, "It holds none of these back."], [{ unmatched: 2 }, "They hold none of these back."],
                                     [{ backAgain: 1 }, "is there again"], [{ backAgain: 2 }, "are there again"]]) {
            const lines = OwnRules.lines(facts([], more), 0)
            compare(lines.length, 2)
            verify(lines[0].indexOf(words) >= 0, lines[0])
            compare(lines.join(" ").indexOf("%1"), -1)
        }
    }

    function test_an_app_that_has_something_new() {
        const f = facts([], { grown: ["chess"] })
        compare(OwnRules.title(f), "Some of your own rules do less than they say")
        const lines = OwnRules.lines(f, 3)
        compare(lines.length, 2)
        verify(lines[0].startsWith("chess: this version has a module or a contract that no version before it had."), lines[0])
        verify(lines[0].indexOf("does not cover it") > 0 && lines[0].indexOf("logs/logosd.log") > 0, lines[0])
        // Beside an app that is gone it is not only about that one.
        compare(OwnRules.title(facts([app("mail", { stay: 1 })], { grown: ["chess"] })), "Some of your own rules do less than they say")
        const many = OwnRules.lines(facts([], { grown: ["a", "b", "c", "d", "e"] }), 3)
        compare(many.length, 5)
        compare(many[3], "And 2 more.")
    }

    function test_the_notice_names_three_apps() {
        const five = ["a", "b", "c", "d", "e"].map(n => app(n, { stay: 1 }))
        const short_ = OwnRules.lines(facts(five), 3)
        compare(short_.length, 5)
        compare(short_[3], "And 2 more.")
        compare(OwnRules.lines(facts(five), 0).length, 6)
    }

    function test_facts_that_cannot_be_read() {
        const f = { readable: false, folder: "SESSION" }
        compare(OwnRules.title(f), "Your own rules")
        compare(OwnRules.lines(f, 3).length, 1)
        verify(OwnRules.lines(f, 3)[0].indexOf("An app that you install now opens after a restart of Basecamp") > 0)
        verify(OwnRules.lines(Object.assign({ allWait: true }, f), 3)[0].indexOf("Your apps open after a restart of Basecamp") > 0)
    }

    Component {
        id: overlayComp
        OverlayDialogs { anchors.fill: parent }
    }

    function test_the_overlay_shows_it() {
        const overlay = overlayComp.createObject(testCase)
        const toast = findChild(overlay, "ownRulesToast")
        verify(toast)
        verify(!toast.shown && !overlay.overlayActive)
        backend.ownRulesTold(facts([app("chess", { stay: 1 })]))
        tryVerify(() => toast.shown)
        compare(toast.title, "One of your apps is not installed, but has rules")
        verify(overlay.overlayActive)
        tryVerify(() => overlay.toastsRect.height > 0)
        // The app that runs without the person's rule comes in its place.
        backend.appRunsUncovered("mail")
        compare(toast.title, "One of your rules does not cover mail yet")
        overlay.destroy()
    }

    Component {
        id: pageComp
        PermissionsView { width: 700; height: 600 }
    }

    function test_the_page_has_it_as_long_as_it_is_so() {
        const page = pageComp.createObject(testCase, { api: { ownRules: facts([app("<b>chess</b>", { stay: 1 })]) } })
        const text = findChild(page, "permissions.ownRules")
        verify(text && text.visible)
        verify(text.text.startsWith("<b>chess</b>: the rule that forbids something"), text.text)
        compare(text.textFormat, Text.PlainText)
        compare(findChild(page, "permissions.ownRulesTitle").text, "One of your apps is not installed, but has rules")
        page.api = ({})
        verify(!text.visible)
        page.destroy()
    }
}

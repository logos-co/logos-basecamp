import QtQuick
import QtQuick.Controls
import QtTest

import Logos.Controls
import Logos.Theme

// Directory import: see tst_IntentChooserDialog.qml.
import "../../shell-common/Basecamp/Settings"

// Settings → Appearance. main.cpp gives the theme store fixtures/themes;
// install results are fed in the way SettingsPage does after the installer runs.
TestCase {
    id: testCase
    name: "AppearanceView"
    when: windowShown
    width: 800
    height: 600

    Component {
        id: viewComp
        AppearanceView {
            width: testCase.width
            height: testCase.height
            savedTheme: themeManager.saved
            // Remembered as SettingsPage does.
            onUsedRequested: (themeId, used) => {
                usedThemes = usedThemes.filter(id => id !== themeId).concat(used ? [themeId] : [])
            }
        }
    }

    Component {
        id: spyComp
        SignalSpy {}
    }

    // themeManager is the host's (main.cpp), as in Basecamp.
    function init() { themeManager.select("dark") }
    function cleanupTestCase() { themeManager.select("dark") }
    function cleanup() { testCase.Window.window.height = testCase.height }

    // In the window, not the (invisible) TestCase, so `visible` means something.
    function makeView() {
        const view = createTemporaryObject(viewComp, testCase.Window.window.contentItem)
        verify(view)
        // The rows are only in place once laid out, which clicks depend on.
        waitForRendering(view)
        return view
    }

    // Density is below a 600 px window's fold, where clicks don't land.
    function makeTallView() {
        testCase.Window.window.height = 1200
        const view = createTemporaryObject(viewComp, testCase.Window.window.contentItem, { height: 1200 })
        verify(view)
        waitForRendering(view)
        const slider = findChild(view, "appearance.densitySlider")
        verify(slider.mapToItem(null, 0, slider.height).y < testCase.Window.window.height, "on screen")
        return view
    }

    function row(view, id) { return findChild(view, "appearance.row." + id) }

    function test_lists_dark_first_then_installed_themes() {
        const view = makeView()
        verify(row(view, "dark"))
        verify(row(view, "test.percent"))
        verify(row(view, "test.sample"))
        verify(row(view, "dark").y < row(view, "test.sample").y, "Dark comes first")
        verify(findChild(view, "appearance.builtin.dark").visible)
        verify(!findChild(view, "appearance.builtin.test.sample").visible)
        verify(findChild(view, "appearance.radio.dark").checked)
        verify(!findChild(view, "appearance.radio.test.sample").checked)
    }

    // A short name like "Dark" was cut to "Da…" when its width was capped at
    // its own (fractional) text width. The author goes on its own line.
    function test_name_is_never_cut_and_author_is_below_it() {
        const view = makeView()
        const ids = ["dark", "test.percent", "test.sample"]
        for (let i = 0; i < ids.length; ++i) {
            const name = findChild(view, "appearance.name." + ids[i])
            const author = findChild(view, "appearance.author." + ids[i])
            verify(!name.truncated, ids[i] + " name is cut")
            verify(!author.truncated, ids[i] + " author is cut")
            const nameBottom = name.mapToItem(view, 0, name.height).y
            verify(author.mapToItem(view, 0, 0).y >= nameBottom, ids[i] + " author not below name")
        }
        compare(findChild(view, "appearance.author.dark").text, "by Logos")
    }

    // The tile shows a theme's own background | accent, Dark's where it sets
    // none (test.sample sets a background but no primary). Checks what is
    // painted: the gradient's two halves.
    function test_swatch_shows_each_themes_colours() {
        const view = makeView()
        const dark = findChild(view, "appearance.swatch.dark").gradient.stops
        compare(dark[0].color, Theme.darkTheme.background)
        compare(dark[3].color, Theme.darkTheme.primary)
        const sample = findChild(view, "appearance.swatch.test.sample").gradient.stops
        compare(sample[0].color.toString(), "#fafafa")
        compare(sample[3].color, Theme.darkTheme.primary)
        // Previews are per row, whichever theme is current.
        verify(themeManager.select("test.sample"))
        compare(findChild(view, "appearance.swatch.dark").gradient.stops[0].color,
                Theme.darkTheme.background)
    }

    // Radio, tile and text are spaced evenly, and the tile is as tall as the
    // two text lines.
    function test_row_spacing_is_even() {
        const view = makeView()
        const radio = findChild(view, "appearance.radio.test.sample")
        const tile = findChild(view, "appearance.swatch.test.sample")
        const name = findChild(view, "appearance.name.test.sample")
        const author = findChild(view, "appearance.author.test.sample")
        const radioRight = radio.mapToItem(view, radio.width, 0).x
        const tileLeft = tile.mapToItem(view, 0, 0).x
        const tileRight = tile.mapToItem(view, tile.width, 0).x
        const textLeft = name.mapToItem(view, 0, 0).x
        fuzzyCompare(tileLeft - radioRight, textLeft - tileRight, 1)
        const textHeight = author.mapToItem(view, 0, author.height).y - name.mapToItem(view, 0, 0).y
        verify(Math.abs(tile.height - textHeight) <= 4,
               "tile " + tile.height + " px vs text " + textHeight + " px")
    }

    // Shown as typed: no "%1"/"%2" filling anywhere near a theme's name.
    function test_name_is_shown_as_typed() {
        compare(findChild(makeView(), "appearance.name.test.percent").text, "Odd %2 name")
    }

    // The view only asks; SettingsPage switches through the theme manager.
    // A theme used before switches at once.
    function test_picking_a_row_asks_to_switch() {
        const view = makeView()
        view.usedThemes = ["test.sample"]
        const spy = createTemporaryObject(spyComp, testCase,
                                          { target: view, signalName: "selectRequested" })
        mouseClick(row(view, "test.sample"))
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "test.sample")
        compare(Theme.currentTheme, "dark")
    }

    // Built-in themes are never tried.
    function test_picking_a_built_in_theme_switches_at_once() {
        verify(themeManager.select("test.sample"))
        const view = makeView()
        const selects = spyOn(view, "selectRequested")
        const previews = spyOn(view, "previewRequested")
        mouseClick(row(view, "dark"))
        compare(selects.count, 1)
        compare(selects.signalArguments[0][0], "dark")
        compare(previews.count, 0)
        verify(!findChild(view, "themeTrialDialog").opened)
    }

    // An added theme not used yet is offered to try, as when it was added;
    // tried, it is shown, not saved.
    function test_picking_an_added_theme_not_used_yet_offers_to_try_it() {
        const view = makeView()
        view.previewRequested.connect(themeManager.preview)
        const selects = spyOn(view, "selectRequested")
        mouseClick(row(view, "test.gradient"))
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        verify(!dialog.trying)
        compare(dialog.title, "Try “Gradient”?")
        compare(dialog.message, "Try it to see Basecamp with it, then choose whether to use it.")
        compare(Theme.currentTheme, "dark")
        findChild(view, "themeTrialDialog.try").clicked()
        compare(Theme.currentTheme, "test.gradient")
        compare(themeManager.saved, "dark")
        compare(selects.count, 0)
        verify(dialog.opened, "the same dialog, now the trial")
        verify(dialog.trying)
        compare(dialog.title, "Use “Gradient”?")
    }

    // Later from the list changes nothing either.
    function test_later_from_the_list_changes_nothing() {
        const view = makeView()
        const previews = spyOn(view, "previewRequested")
        const selects = spyOn(view, "selectRequested")
        mouseClick(row(view, "test.gradient"))
        const dialog = findChild(view, "themeTrialDialog")
        findChild(view, "themeTrialDialog.later").clicked()
        tryCompare(dialog, "visible", false)
        compare(previews.count + selects.count, 0)
        compare(Theme.currentTheme, "dark")
        verify(!findChild(view, "appearance.resultNotice").shown)
    }

    function test_picking_the_radio_asks_to_switch() {
        const view = makeView()
        view.usedThemes = ["test.sample"]
        const spy = createTemporaryObject(spyComp, testCase,
                                          { target: view, signalName: "selectRequested" })
        const radio = findChild(view, "appearance.radio.test.sample")
        mouseClick(radio)
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "test.sample")
        // Until the host switches, the radio still shows the real current theme.
        verify(!radio.checked)
    }

    function test_rows_follow_the_current_theme() {
        const view = makeView()
        verify(themeManager.select("test.sample"))
        verify(findChild(view, "appearance.radio.test.sample").checked)
        verify(!findChild(view, "appearance.radio.dark").checked)
        compare(row(view, "test.sample").border.color, Theme.palette.primary)
    }

    // Installed isn't switched to: a dialog offers to try it, not to use it.
    function test_success_offers_to_try_it() {
        const view = makeView()
        const previews = spyOn(view, "previewRequested")
        const selects = spyOn(view, "selectRequested")
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample",
                                 errors: [], warnings: [] })
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        compare(dialog.title, "Added “Sample”")
        compare(dialog.message, "Try it to see Basecamp with it, then choose whether to use it.")
        compare(shownTexts(dialog.leftActions), ["Later"])
        compare(shownTexts(dialog.rightActions), ["Try it"])
        verify(!findChild(view, "appearance.resultNotice").shown)
        verify(!findChild(view, "appearance.toast").shown)
        compare(previews.count + selects.count, 0)
        compare(Theme.currentTheme, "dark")
        dialog.close()
    }

    // Later leaves it in the list, still to try: picked, it is tried.
    function test_later_leaves_the_theme_to_try() {
        const view = makeView()
        view.previewRequested.connect(themeManager.preview)
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [], warnings: [] })
        const dialog = findChild(view, "themeTrialDialog")
        findChild(view, "themeTrialDialog.later").clicked()
        tryCompare(dialog, "visible", false)
        compare(Theme.currentTheme, "dark")
        mouseClick(row(view, "test.sample"))
        verify(dialog.opened, "offered again")
        compare(dialog.title, "Try “Sample”?")
        compare(Theme.currentTheme, "dark")
        dialog.close()
    }

    // LogosNotice keeps an empty line for an empty message; every result here
    // must say something under its title.
    function test_results_never_leave_an_empty_message() {
        const view = makeView()
        const notice = findChild(view, "appearance.resultNotice")
        const toast = findChild(view, "appearance.toast")
        const results = [
            () => view.showInstallResult({ ok: true, id: "test.sample", name: "Sample",
                                           errors: [], warnings: [] }),
            () => view.showInstallResult({ ok: true, id: "test.sample", name: "Sample",
                                           errors: [], warnings: ["w"] }),
            () => view.showInstallResult({ ok: false, errors: ["e"], warnings: [] }),
            () => view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] }),
            () => view.showRemoveResult({ ok: false, id: "x", errors: ["e"] }),
        ]
        const dialog = findChild(view, "themeTrialDialog")
        for (let i = 0; i < results.length; ++i) {
            toast.shown = false
            dialog.close()
            tryCompare(dialog, "visible", false)
            results[i]()
            const shown = toast.shown ? toast : dialog.opened ? dialog : notice
            verify(shown === dialog || shown.shown, "result " + i + " showed nothing")
            verify(shown.message.length > 0, "result " + i + " has an empty message")
        }
        dialog.close()
    }

    function test_remove_is_offered_only_for_added_themes() {
        const view = makeView()
        verify(!findChild(view, "appearance.remove.dark").visible, "Dark is built in")
        const remove = findChild(view, "appearance.remove.test.sample")
        verify(remove.visible)
        // An icon alone says nothing to a screen reader.
        compare(remove.Accessible.name, "Remove Sample")
    }

    // Two-line rows, so keep them compact: a long list should still fit.
    function test_rows_stay_compact() {
        verify(row(makeView(), "test.sample").height <= 56,
               "row is " + row(makeView(), "test.sample").height + " px")
    }

    // Any added theme can be removed without switching to it first.
    function test_remove_asks_before_removing_any_row() {
        const view = makeView()
        const spy = createTemporaryObject(spyComp, testCase,
                                          { target: view, signalName: "removeRequested" })
        const dialog = findChild(view, "removeThemeDialog")
        findChild(view, "appearance.remove.test.sample").clicked()
        verify(dialog.opened)
        compare(dialog.title, "Remove “Sample”?")
        compare(dialog.message, "You can add it again from its file.")
        compare(spy.count, 0)
        dialog.rightActions[0].clicked()
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "test.sample")
        compare(Theme.currentTheme, "dark")
        verify(!dialog.visible)
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(findChild(view, "appearance.toast").message, "It's no longer in your themes.")
    }

    function test_removing_the_theme_in_use_says_it_switches_to_dark() {
        verify(themeManager.select("test.sample"))
        const view = makeView()
        const dialog = findChild(view, "removeThemeDialog")
        findChild(view, "appearance.remove.test.sample").clicked()
        verify(dialog.message.indexOf("switches back to Dark") >= 0)
        dialog.rightActions[0].clicked()
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(findChild(view, "appearance.toast").message, "Switched back to Dark.")
    }

    function test_remove_failure_stays_on_the_page() {
        const view = makeView()
        view.showRemoveResult({ ok: false, id: "x", errors: ["Can't remove /x"] })
        const notice = findChild(view, "appearance.resultNotice")
        verify(notice.shown)
        compare(notice.severity, LogosNotice.Error)
    }

    function test_warnings_are_shown() {
        const view = makeView()
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample",
                                 errors: [], warnings: ["'radius' isn't supported yet; ignored"] })
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened, "installed all the same")
        compare(dialog.title, "Added “Sample”, but some of it was ignored")
        compare(dialog.message, "'radius' isn't supported yet; ignored\n\nTry it to see Basecamp with it, then choose whether to use it.")
        compare(dialog.messageItem.textFormat, Text.PlainText)
        dialog.close()
    }

    // ----- adding a theme: checked, asked before replacing, tried before kept -----

    function spyOn(target, signalName) {
        return createTemporaryObject(spyComp, testCase, { target: target, signalName: signalName })
    }

    function test_a_picked_file_is_checked_first() {
        const view = makeView()
        const checks = spyOn(view, "checkRequested")
        const installs = spyOn(view, "installRequested")
        findChild(view, "appearance.fileDialog").accepted()
        compare(checks.count, 1)
        compare(installs.count, 0)
    }

    function test_a_file_that_fails_the_check_is_not_installed() {
        const view = makeView()
        const installs = spyOn(view, "installRequested")
        chooseFile(view, "file:///tmp/bad.json")
        view.showCheckResult("file:///tmp/bad.json", { ok: false, id: "", name: "", author: "",
                                                        replaces: "", errors: ["invalid JSON"], warnings: [] })
        compare(installs.count, 0)
        const notice = findChild(view, "appearance.resultNotice")
        verify(notice.shown)
        compare(notice.severity, LogosNotice.Error)
        compare(notice.message, "invalid JSON")
        verify(!findChild(view, "themeTrialDialog").opened)
    }

    function test_a_new_theme_installs_without_asking() {
        const view = makeView()
        const installs = spyOn(view, "installRequested")
        chooseFile(view, "file:///tmp/dusk.json")
        view.showCheckResult("file:///tmp/dusk.json", { ok: true, id: "dusk", name: "Dusk", author: "Ann",
                                                         replaces: "", errors: [], warnings: [] })
        compare(installs.count, 1)
        compare(installs.signalArguments[0][0], "file:///tmp/dusk.json")
        compare(installs.signalArguments[0][1], "")
        verify(!findChild(view, "replaceThemeDialog").opened)
    }

    function test_replacing_an_installed_theme_is_asked() {
        const view = makeView()
        const installs = spyOn(view, "installRequested")
        const dialog = findChild(view, "replaceThemeDialog")
        const check = { ok: true, id: "test.sample", name: "Sample 2", author: "Ann",
                        replaces: "Sample", errors: [], warnings: [] }
        chooseFile(view, "file:///tmp/sample.json")
        view.showCheckResult("file:///tmp/sample.json", check)
        verify(dialog.opened)
        compare(dialog.title, "Replace “Sample”?")
        verify(dialog.message.indexOf("“Sample 2” by Ann") >= 0, dialog.message)
        compare(installs.count, 0)
        dialog.leftActions[0].clicked()
        compare(installs.count, 0, "cancelled")
        chooseFile(view, "file:///tmp/sample.json")
        view.showCheckResult("file:///tmp/sample.json", check)
        dialog.rightActions[0].clicked()
        compare(installs.count, 1)
        compare(installs.signalArguments[0][0], "file:///tmp/sample.json")
        compare(installs.signalArguments[0][1], "test.sample")
    }

    // Names come from theme files: one that reads "%2" stays as it is.
    function test_names_are_filled_in_one_pass() {
        const view = makeView()
        chooseFile(view, "file:///tmp/x.json")
        view.showCheckResult("file:///tmp/x.json", { ok: true, id: "test.sample", name: "50%2 off",
                                                      author: "Ann", replaces: "Sample", errors: [], warnings: [] })
        const dialog = findChild(view, "replaceThemeDialog")
        verify(dialog.message.startsWith("“50%2 off” by Ann is"), dialog.message)
        dialog.leftActions[0].clicked()
    }

    // The view's requests go to the theme manager, as SettingsPage sends them.
    function wire(view) {
        view.previewRequested.connect(themeManager.preview)
        view.selectRequested.connect(themeManager.select)
    }
    // Added, then "Try it" in the dialog, which stays open for the trial.
    function addAndTry(view, id, name) {
        view.showInstallResult({ ok: true, id: id, name: name, errors: [], warnings: [] })
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        verify(!dialog.trying)
        findChild(view, "themeTrialDialog.try").clicked()
        compare(Theme.currentTheme, id)
        verify(dialog.opened)
        verify(dialog.trying)
    }
    // The texts of the buttons shown, in order.
    function shownTexts(actions) {
        const texts = []
        for (let i = 0; i < actions.length; ++i)
            if (actions[i].visible)
                texts.push(actions[i].text)
        return texts
    }
    // The modal scrim is the overlay's while a dialog dims.
    function scrimShown(view) {
        const children = view.Overlay.overlay.children
        for (let i = 0; i < children.length; ++i)
            if (children[i].objectName === "modalScrim" && children[i].visible)
                return true
        return false
    }
    function tryIt(view) {
        wire(view)
        addAndTry(view, "test.sample", "Sample")
    }

    function test_try_shows_the_theme_until_it_is_used() {
        const view = makeView()
        tryIt(view)
        const trial = findChild(view, "themeTrialDialog")
        verify(trial.opened)
        compare(trial.title, "Use “Sample”?")
        compare(trial.message, "Basecamp goes back to “Dark” in 15 s.")
        compare(trial.headerItem.textFormat, Text.PlainText)
        compare(shownTexts(trial.leftActions), ["Remove"])
        compare(shownTexts(trial.rightActions), ["Not now", "Use it"])
        verify(!findChild(view, "appearance.resultNotice").shown)
        verify(findChild(view, "themeTrialDialog.use").activeFocus, "the keyboard is on Use it")
        const selects = spyOn(view, "selectRequested")
        const used = spyOn(view, "usedRequested")
        findChild(view, "themeTrialDialog.use").clicked()
        compare(selects.count, 1)
        compare(selects.signalArguments[0][0], "test.sample")
        compare(used.count, 1)
        compare(used.signalArguments[0][0], "test.sample")
        compare(used.signalArguments[0][1], true)
        verify(!trial.opened)
        compare(Theme.currentTheme, "test.sample")
    }

    // Used once, it is like any other theme: picked again, it switches at once.
    function test_a_theme_used_once_switches_at_once() {
        const view = makeView()
        tryIt(view)
        findChild(view, "themeTrialDialog.use").clicked()
        verify(themeManager.select("dark"))
        const previews = spyOn(view, "previewRequested")
        mouseClick(row(view, "test.sample"))
        compare(themeManager.saved, "test.sample")
        compare(previews.count, 0)
        verify(!findChild(view, "themeTrialDialog").opened)
    }

    // Not now: the theme from before, and the theme still to try.
    function test_not_now_shows_the_theme_from_before() {
        const view = makeView()
        tryIt(view)
        const used = spyOn(view, "usedRequested")
        findChild(view, "themeTrialDialog.notNow").clicked()
        compare(Theme.currentTheme, "dark")
        compare(themeManager.saved, "dark")
        verify(!findChild(view, "themeTrialDialog").opened)
        compare(used.count, 0)
        mouseClick(row(view, "test.sample"))
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened, "offered again")
        dialog.close()
    }

    // Remove: back to the theme from before, and the theme removed, without
    // asking again.
    function test_remove_in_the_trial_goes_back_and_removes_it() {
        const view = makeView()
        tryIt(view)
        const removes = spyOn(view, "removeRequested")
        findChild(view, "themeTrialDialog.remove").clicked()
        compare(Theme.currentTheme, "dark")
        compare(removes.count, 1)
        compare(removes.signalArguments[0][0], "test.sample")
        verify(!findChild(view, "removeThemeDialog").opened)
        verify(!findChild(view, "themeTrialDialog").opened)
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(findChild(view, "appearance.toast").message, "It's no longer in your themes.")
    }

    // A new version of the theme in use is shown as it is: still used.
    function test_a_new_version_of_the_theme_in_use_stays_used() {
        verify(themeManager.select("test.sample"))
        const view = makeView()
        view.usedThemes = ["test.sample"]
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [], warnings: [] })
        compare(view.usedThemes, ["test.sample"])
        verify(themeManager.select("dark"))
        const previews = spyOn(view, "previewRequested")
        view.selectRequested.connect(themeManager.select)
        mouseClick(row(view, "test.sample"))
        compare(themeManager.saved, "test.sample")
        compare(previews.count, 0)
    }

    // The offer dims the page, as a question does; the trial dims nothing,
    // so the theme is judged as it shows. A press outside doesn't end it,
    // and its countdown closes it.
    function test_the_trial_dims_nothing_and_holds() {
        const view = makeView()
        view.trialSeconds = 1
        wire(view)
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [], warnings: [] })
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        verify(scrimShown(view), "the offer dims")
        findChild(view, "themeTrialDialog.try").clicked()
        verify(dialog.trying)
        verify(!scrimShown(view), "the trial dims nothing")
        verify(dialog.modal)
        mouseClick(row(view, "test.gradient"))
        verify(dialog.opened)
        verify(dialog.trying)
        compare(dialog.title, "Use “Sample”?")
        compare(Theme.currentTheme, "test.sample")
        tryCompare(Theme, "currentTheme", "dark", 5000, "the countdown ran out")
        verify(!dialog.opened)
        compare(themeManager.saved, "dark")
    }

    // Escape, or the dialog closed any other way, is Not now.
    function test_escape_is_not_now() {
        const view = makeView()
        tryIt(view)
        const used = spyOn(view, "usedRequested")
        keyClick(Qt.Key_Escape)
        compare(Theme.currentTheme, "dark")
        verify(!findChild(view, "themeTrialDialog").opened)
        compare(used.count, 0)
        compare(themeManager.saved, "dark")
    }

    // Removed, it is forgotten: added again, it is to try.
    function test_a_theme_removed_is_no_longer_used() {
        const view = makeView()
        view.usedThemes = ["test.sample", "test.gradient"]
        view.showRemoveResult({ ok: false, id: "test.sample", errors: ["e"] })
        compare(view.usedThemes, ["test.sample", "test.gradient"])
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(view.usedThemes, ["test.gradient"])
    }

    // A new version of a theme used before is to try again.
    function test_a_new_version_is_tried_again() {
        const view = makeView()
        wire(view)
        view.usedThemes = ["test.sample"]
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [], warnings: [] })
        compare(view.usedThemes, [])
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        findChild(view, "themeTrialDialog.later").clicked()
        tryCompare(dialog, "visible", false)
        mouseClick(row(view, "test.sample"))
        verify(dialog.opened, "offered again")
        dialog.close()
    }

    // The rows can't be picked during a trial (the dialog is modal): the
    // countdown goes on.
    function test_picking_the_theme_being_tried_changes_nothing() {
        const view = makeView()
        tryIt(view)
        const previews = spyOn(view, "previewRequested")
        const selects = spyOn(view, "selectRequested")
        mouseClick(row(view, "test.sample"))
        compare(previews.count + selects.count, 0)
        verify(findChild(view, "themeTrialDialog").opened)
    }

    // Unanswered, as when the theme can't be read: it goes back by itself.
    function test_an_unanswered_trial_goes_back() {
        const view = makeView()
        view.trialSeconds = 2
        tryIt(view)
        const trial = findChild(view, "themeTrialDialog")
        tryCompare(trial, "message", "Basecamp goes back to “Dark” in 1 s.", 1800)
        tryCompare(Theme, "currentTheme", "dark", 3000)
        verify(!trial.opened)
    }

    // Switched elsewhere meanwhile, the trial is over: nothing goes back later.
    function test_a_trial_ends_when_another_theme_is_picked() {
        const view = makeView()
        view.trialSeconds = 1
        tryIt(view)
        verify(themeManager.select("test.gradient"))
        verify(!findChild(view, "themeTrialDialog").opened)
        const previews = spyOn(view, "previewRequested")
        wait(1500)
        compare(previews.count, 0)
        compare(Theme.currentTheme, "test.gradient")
    }

    // Removed while tried, it goes back to the theme from before first, not
    // to whatever the theme manager has saved.
    function test_removing_the_theme_being_tried_goes_back_first() {
        const view = makeView()
        tryIt(view)
        const removes = spyOn(view, "removeRequested")
        const dialog = findChild(view, "removeThemeDialog")
        findChild(view, "appearance.remove.test.sample").clicked()
        compare(dialog.message, "You're trying it, so Basecamp goes back to “Dark”. You can add it again from its file.")
        dialog.rightActions[0].clicked()
        compare(Theme.currentTheme, "dark")
        compare(removes.count, 1)
        verify(!findChild(view, "themeTrialDialog").opened)
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(findChild(view, "appearance.toast").message, "It's no longer in your themes.")
    }

    // A notice closed once still shows the next result (LogosNotice.hide()
    // sets `shown`, so it can't be bound).
    function test_a_closed_notice_shows_the_next_result() {
        const view = makeView()
        const notice = findChild(view, "appearance.resultNotice")
        chooseFile(view, "file:///tmp/bad.json")
        view.showCheckResult("file:///tmp/bad.json", { ok: false, errors: ["bad"], warnings: [] })
        verify(notice.shown)
        notice.hide()
        verify(!notice.shown)
        view.showInstallResult({ ok: false, errors: ["worse"], warnings: [] })
        verify(notice.shown)
        compare(notice.message, "worse")
    }

    // The dialog is for a theme not shown: one shown when it was added (a
    // new version of the shown one) has nothing to try.
    function test_the_dialog_is_only_for_a_theme_not_shown() {
        const view = makeView()
        view.showInstallResult({ ok: true, id: "dark", name: "Dark", errors: [], warnings: [] })
        verify(!findChild(view, "themeTrialDialog").opened)
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [], warnings: [] })
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        dialog.close()
    }

    // Replaced while shown, it is in use as it is now: nothing to try or go
    // back to. Notices are for problems: it went well, so a toast says so.
    function test_a_theme_replaced_while_shown_is_not_offered_to_try() {
        verify(themeManager.select("test.sample"))
        const view = makeView()
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [], warnings: [] })
        const toast = findChild(view, "appearance.toast")
        verify(toast.shown)
        compare(toast.title, "Added “Sample”")
        compare(toast.message, "Basecamp shows it now.")
        verify(!findChild(view, "appearance.resultNotice").shown)
        verify(!findChild(view, "themeTrialDialog").opened)
    }

    // Some of it ignored is a problem with the file: a notice.
    function test_a_theme_replaced_while_shown_with_warnings_says_so() {
        verify(themeManager.select("test.sample"))
        const view = makeView()
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [],
                                 warnings: ["'radius' isn't supported yet; ignored"] })
        const notice = findChild(view, "appearance.resultNotice")
        verify(notice.shown)
        compare(notice.severity, LogosNotice.Warning)
        compare(notice.title, "Added “Sample”, but some of it was ignored")
        compare(notice.message, "'radius' isn't supported yet; ignored")
        verify(!findChild(view, "themeTrialDialog").opened)
    }

    // A theme added during a trial (the file picker doesn't block the page)
    // ends the trial first, as Not now; then the dialog offers it.
    function test_a_theme_added_during_a_trial_ends_it_first_data() {
        return [
            { tag: "another theme", id: "test.gradient", name: "Gradient" },
            { tag: "a new version of the theme tried", id: "test.sample", name: "Sample" },
        ]
    }
    function test_a_theme_added_during_a_trial_ends_it_first(data) {
        const view = makeView()
        tryIt(view)
        const used = spyOn(view, "usedRequested")
        view.showInstallResult({ ok: true, id: data.id, name: data.name, errors: [], warnings: [] })
        compare(Theme.currentTheme, "dark")
        compare(themeManager.saved, "dark")
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        verify(!dialog.trying)
        compare(dialog.title, "Added “" + data.name + "”")
        compare(used.count, 1, "the theme added, as not tried yet")
        compare(used.signalArguments[0][0], data.id)
        compare(used.signalArguments[0][1], false)
        findChild(view, "themeTrialDialog.try").clicked()
        compare(dialog.message, "Basecamp goes back to “Dark” in 15 s.")
        findChild(view, "themeTrialDialog.notNow").clicked()
        compare(Theme.currentTheme, "dark")
    }

    // The theme from before added again during a trial: the trial ends, and
    // it is shown as it is now, so there is nothing to try.
    function test_the_theme_from_before_added_during_a_trial_is_not_offered() {
        verify(themeManager.select("test.gradient"))
        const view = makeView()
        tryIt(view)
        view.showInstallResult({ ok: true, id: "test.gradient", name: "Gradient", errors: [], warnings: [] })
        compare(Theme.currentTheme, "test.gradient")
        verify(!findChild(view, "themeTrialDialog").visible)
        const toast = findChild(view, "appearance.toast")
        verify(toast.shown)
        compare(toast.title, "Added “Gradient”")
    }

    // In a phone-wide page the dialog is a sheet that slides away: it shows
    // the trial until it has gone, and its buttons wait meanwhile.
    function test_a_sheet_shows_the_trial_until_it_has_gone() {
        const view = createTemporaryObject(viewComp, testCase.Window.window.contentItem, { width: 390 })
        waitForRendering(view)
        wire(view)
        view.showInstallResult({ ok: true, id: "test.sample", name: "Sample", errors: [], warnings: [] })
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.sheet)
        tryCompare(dialog, "opened", true)
        findChild(view, "themeTrialDialog.try").clicked()
        verify(dialog.trying)
        findChild(view, "themeTrialDialog.notNow").clicked()
        compare(Theme.currentTheme, "dark")
        verify(dialog.visible && !dialog.opened, "sliding away")
        compare(dialog.title, "Use “Sample”?")
        compare(shownTexts(dialog.rightActions), ["Not now", "Use it"])
        verify(!findChild(view, "themeTrialDialog.use").enabled)
        tryCompare(dialog, "visible", false)
    }

    // The saved theme removed while another is tried: Dark, the trial over.
    function test_removing_the_saved_theme_while_trying_another_says_dark() {
        verify(themeManager.select("test.gradient"))
        const view = makeView()
        tryIt(view)
        const removes = spyOn(view, "removeRequested")
        const dialog = findChild(view, "removeThemeDialog")
        findChild(view, "appearance.remove.test.gradient").clicked()
        verify(dialog.message.indexOf("switches back to Dark") >= 0, dialog.message)
        dialog.rightActions[0].clicked()
        compare(removes.count, 1)
        verify(!findChild(view, "themeTrialDialog").opened)
        view.showRemoveResult({ ok: true, id: "test.gradient", name: "Gradient", errors: [] })
        compare(findChild(view, "appearance.toast").message, "Switched back to Dark.")
    }

    // ----- reading a file chosen (in the background) -----

    // As the file dialog hands a file over: the view then waits for its check.
    function chooseFile(view, file) {
        view.chooseFile(file)
    }

    // Only the answer to the file chosen is acted on: not one nobody here
    // asked for, nor one for another file.
    function test_an_answer_not_asked_for_is_ignored() {
        const view = makeView()
        const installs = spyOn(view, "installRequested")
        const ok = { ok: true, id: "dusk", name: "Dusk", author: "Ann", replaces: "", errors: [], warnings: [] }
        view.showCheckResult("file:///tmp/dusk.json", ok)
        compare(installs.count, 0, "nothing was chosen")
        chooseFile(view, "file:///tmp/mine.json")
        view.showCheckResult("file:///tmp/dusk.json", ok)
        compare(installs.count, 0, "another file")
        verify(!findChild(view, "appearance.resultNotice").shown)
        view.showCheckResult("file:///tmp/mine.json", ok)
        compare(installs.count, 1)
        compare(installs.signalArguments[0][0], "file:///tmp/mine.json")
        view.showCheckResult("file:///tmp/mine.json", ok)
        compare(installs.count, 1, "answered once")
    }

    // Read off the GUI thread: said so on the button once it takes a moment,
    // and back to "Add custom theme…" with the answer.
    function test_a_slow_read_says_so() {
        const view = makeView()
        const asked = spyOn(view, "checkRequested")
        const add = findChild(view, "appearance.addButton")
        const spinner = findChild(view, "appearance.addSpinner")
        chooseFile(view, "file:///tmp/x.json")
        compare(asked.count, 1)
        compare(add.text, "Add custom theme…", "not at once")
        verify(!spinner.visible)
        tryCompare(add, "text", "Reading the theme…", 2000)
        verify(!add.enabled)
        verify(spinner.visible)
        view.showCheckResult("file:///tmp/x.json", { ok: false, id: "", name: "", author: "", replaces: "",
                                                     errors: ["broken"], warnings: [] })
        compare(add.text, "Add custom theme…")
        verify(add.enabled)
        verify(!spinner.visible)
        compare(findChild(view, "appearance.resultNotice").title, "That file isn't a valid theme")
    }

    // A quick answer shows nothing in between.
    function test_a_quick_read_shows_nothing() {
        const view = makeView()
        const add = findChild(view, "appearance.addButton")
        findChild(view, "appearance.fileDialog").accepted()
        chooseFile(view, "file:///tmp/x.json")
        view.showCheckResult("file:///tmp/x.json", { ok: false, id: "", name: "", author: "", replaces: "",
                                                     errors: ["broken"], warnings: [] })
        wait(500)
        compare(add.text, "Add custom theme…")
        verify(add.enabled)
        verify(!findChild(view, "appearance.addSpinner").visible)
    }

    // ----- a safe start in Dark (ThemeSafeStart) -----

    // As a safe start leaves it: Sample saved, Dark shown. The view's
    // requests go to the theme manager, as SettingsPage sends them.
    function startedInDark(reason) {
        verify(themeManager.select("test.sample"))
        verify(themeManager.preview("dark"))
        const view = makeView()
        view.previewRequested.connect(themeManager.preview)
        view.selectRequested.connect(themeManager.select)
        view.setAside = { id: "test.sample", reason: reason }
        return view
    }

    function test_a_theme_set_aside_at_start_is_offered_again_data() {
        return [
            { tag: "asked", reason: "asked",
              says: "It was started with --dark-theme or LOGOS_DARK_THEME=1. “Sample” is still your theme." },
            { tag: "unfinished", reason: "unfinished",
              says: "It didn't finish starting last time, with “Sample”. That is still your theme." },
        ]
    }
    function test_a_theme_set_aside_at_start_is_offered_again(data) {
        const view = startedInDark(data.reason)
        const notice = findChild(view, "appearance.setAsideNotice")
        verify(notice.shown)
        verify(!notice.closable, "answered by its buttons or a pick")
        compare(notice.title, "Basecamp started in Dark")
        compare(notice.message, data.says)
        compare(notice.messageItem.textFormat, Text.PlainText)
        const use = findChild(view, "appearance.setAsideNotice.use")
        compare(use.text, "Use “Sample” again")
        use.clicked()
        compare(Theme.currentTheme, "test.sample")
        verify(!notice.shown)
    }

    // Shown again as a trial, from the notice or its row: unanswered, Dark is
    // back with the notice; the saved theme stays as it was.
    function test_the_theme_set_aside_is_tried_again_data() {
        return [
            { tag: "from the notice", byRow: false },
            { tag: "from its row", byRow: true },
        ]
    }
    function test_the_theme_set_aside_is_tried_again(data) {
        const view = startedInDark("unfinished")
        view.trialSeconds = 1
        const notice = findChild(view, "appearance.setAsideNotice")
        const dialog = findChild(view, "themeTrialDialog")
        if (data.byRow)
            mouseClick(row(view, "test.sample"))
        else
            findChild(view, "appearance.setAsideNotice.use").clicked()
        compare(Theme.currentTheme, "test.sample")
        verify(!notice.shown)
        verify(dialog.opened)
        verify(dialog.trying)
        compare(dialog.title, "Use “Sample”?")
        compare(dialog.message, "Basecamp goes back to “Dark” in 1 s.")
        tryCompare(Theme, "currentTheme", "dark", 5000, "the countdown ran out")
        verify(!dialog.opened)
        verify(notice.shown)
        compare(themeManager.saved, "test.sample")
    }

    function test_the_theme_set_aside_can_be_used_again() {
        const view = startedInDark("asked")
        const used = spyOn(view, "usedRequested")
        findChild(view, "appearance.setAsideNotice.use").clicked()
        const dialog = findChild(view, "themeTrialDialog")
        verify(dialog.opened)
        findChild(view, "themeTrialDialog.use").clicked()
        verify(!dialog.opened)
        compare(Theme.currentTheme, "test.sample")
        compare(themeManager.saved, "test.sample")
        verify(!findChild(view, "appearance.setAsideNotice").shown)
        compare(used.count, 1)
    }

    function test_no_notice_without_a_theme_set_aside() {
        const view = makeView()
        verify(!findChild(view, "appearance.setAsideNotice").shown)
    }

    // While its theme is shown it waits; another theme picked, it's over.
    function test_the_set_aside_notice_goes_once_a_theme_is_picked() {
        const view = startedInDark("unfinished")
        const notice = findChild(view, "appearance.setAsideNotice")
        verify(notice.shown)
        verify(themeManager.preview("test.sample"))
        verify(!notice.shown, "its theme is back")
        verify(themeManager.preview("dark"))
        verify(notice.shown)
        view.usedThemes = ["test.gradient"]
        mouseClick(row(view, "test.gradient"))
        compare(themeManager.saved, "test.gradient")
        verify(!notice.shown, "another theme, picked")
        verify(themeManager.select("dark"))
        verify(!notice.shown, "nor back with Dark: the theme set aside isn't saved now")
    }

    // The saved theme switches at once, unless it is the one set aside at
    // start (above).
    function test_the_saved_theme_switches_at_once() {
        verify(themeManager.select("test.sample"))
        verify(themeManager.preview("test.gradient"))
        const view = makeView()
        view.previewRequested.connect(themeManager.preview)
        view.selectRequested.connect(themeManager.select)
        const previews = spyOn(view, "previewRequested")
        mouseClick(row(view, "test.sample"))
        compare(Theme.currentTheme, "test.sample")
        compare(previews.count, 0)
        verify(!findChild(view, "themeTrialDialog").opened)
    }

    // Dark's row can't be picked while Dark is shown: the notice keeps it.
    function test_the_set_aside_notice_can_keep_dark() {
        const view = startedInDark("asked")
        const notice = findChild(view, "appearance.setAsideNotice")
        findChild(view, "appearance.setAsideNotice.keepDark").clicked()
        compare(themeManager.saved, "dark")
        verify(!notice.shown)
    }

    // A theme tried meanwhile and not kept: Dark again, and the notice with it.
    function test_the_set_aside_notice_comes_back_after_a_trial() {
        const view = startedInDark("unfinished")
        const notice = findChild(view, "appearance.setAsideNotice")
        addAndTry(view, "test.gradient", "Gradient")
        verify(!notice.shown)
        findChild(view, "themeTrialDialog.notNow").clicked()
        compare(Theme.currentTheme, "dark")
        compare(themeManager.saved, "test.sample")
        verify(notice.shown)
    }

    // Removed while set aside: Dark is shown already, so nothing switches.
    function test_removing_the_theme_set_aside_says_nothing_switches() {
        const view = startedInDark("unfinished")
        const dialog = findChild(view, "removeThemeDialog")
        findChild(view, "appearance.remove.test.sample").clicked()
        compare(dialog.message, "You can add it again from its file.")
        dialog.rightActions[0].clicked()
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(findChild(view, "appearance.toast").message, "It's no longer in your themes.")
    }

    // A new version of the theme set aside, tried and removed: Dark stays
    // shown, and the message says Basecamp went back to Dark.
    function test_removing_the_theme_set_aside_from_its_trial_says_dark() {
        const view = startedInDark("unfinished")
        addAndTry(view, "test.sample", "Sample")
        findChild(view, "themeTrialDialog.remove").clicked()
        compare(Theme.currentTheme, "dark")
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(findChild(view, "appearance.toast").message, "Switched back to Dark.")
    }

    // Removed while another is tried after a safe start: the screen goes
    // from that theme to Dark, and the dialog and the message both say so.
    function test_removing_the_theme_set_aside_during_a_trial_says_dark() {
        const view = startedInDark("unfinished")
        addAndTry(view, "test.gradient", "Gradient")
        const dialog = findChild(view, "removeThemeDialog")
        findChild(view, "appearance.remove.test.sample").clicked()
        verify(dialog.message.indexOf("switches back to Dark") >= 0, dialog.message)
        dialog.rightActions[0].clicked()
        view.showRemoveResult({ ok: true, id: "test.sample", name: "Sample", errors: [] })
        compare(findChild(view, "appearance.toast").message, "Switched back to Dark.")
    }

    // Still saved, but no longer installed (its folder deleted by hand):
    // not offered.
    function test_a_set_aside_theme_that_is_gone_is_not_offered() {
        const view = makeView()
        view.savedTheme = "test.nowhere"
        view.setAside = { id: "test.nowhere", reason: "unfinished" }
        verify(!findChild(view, "appearance.setAsideNotice").shown)
    }

    function test_failure_keeps_the_current_theme() {
        const view = makeView()
        view.showInstallResult({ ok: false, errors: ["invalid JSON: unterminated object"],
                                 warnings: [] })
        compare(Theme.currentTheme, "dark")
        const notice = findChild(view, "appearance.resultNotice")
        verify(notice.shown)
        compare(notice.severity, LogosNotice.Error)
    }

    // Errors quote key names straight from the uploaded file.
    function test_result_text_is_plain() {
        const view = makeView()
        view.showInstallResult({ ok: false, errors: ["unknown key '<img src=x>' ignored"],
                                 warnings: [] })
        const notice = findChild(view, "appearance.resultNotice")
        compare(notice.messageItem.textFormat, Text.PlainText)
        compare(notice.titleItem.textFormat, Text.PlainText)
    }

    function test_file_picker_is_non_modal() {
        const dialog = findChild(makeView(), "appearance.fileDialog")
        verify(dialog)
        compare(dialog.modality, Qt.NonModal)
    }

    function test_add_button_is_there() {
        const button = findChild(makeView(), "appearance.addButton")
        verify(button)
        verify(button.enabled)
    }

    // The page fills the width like the other Settings views, with the
    // Built-in badge and Remove at the right edge of each row.
    function test_wide_page_fills_the_width_with_actions_on_the_right() {
        const view = createTemporaryObject(viewComp, testCase.Window.window.contentItem,
                                           { width: 1600 })
        verify(view)
        waitForRendering(view)
        const checks = [["test.sample", "appearance.remove.test.sample"],
                        ["dark", "appearance.builtin.dark"]]
        for (let i = 0; i < checks.length; ++i) {
            const r = row(view, checks[i][0])
            verify(r.width > 1400, checks[i][0] + " row is only " + r.width + " px wide")
            const action = findChild(view, checks[i][1])
            verify(action.visible, checks[i][1])
            const gap = r.width - action.mapToItem(r, action.width, 0).x
            verify(gap >= 0 && gap < 40, checks[i][1] + " is " + gap + " px from the right edge")
        }
    }

    // Legacy's layout help (LegacyFrame::layoutHelp), the only place the
    // docked layout's shortcut is written down.
    function test_docked_layout_section_names_the_platform_shortcut() {
        const view = createTemporaryObject(viewComp, testCase.Window.window.contentItem, {
            layoutHelp: Qt.resolvedUrl("../../shells/legacy/Basecamp/Legacy/DockedLayoutHelp.qml")
        })
        verify(view)
        waitForRendering(view)
        const title = findChild(view, "appearance.dockedLayout.title")
        const text = findChild(view, "appearance.dockedLayout.description")
        verify(title && title.visible)
        verify(text && text.visible)
        compare(title.text, "Docked layout (experimental)")
        const shortcut = Qt.platform.os === "osx" ? "⇧⌘L" : "Ctrl+Shift+L"
        verify(text.text.indexOf(shortcut) >= 0, text.text)
        verify(text.text.indexOf("two or more apps") >= 0, text.text)
        verify(text.text.indexOf("%1") < 0, "shortcut placeholder left unfilled")
        verify(text.lineCount > 1, "description should wrap, not run off the page")
    }

    // A shell without layout help shows none.
    function test_no_layout_help_without_one() {
        const view = makeView()
        verify(!findChild(view, "appearance.dockedLayout.title"))
        verify(!findChild(view, "appearance.layoutHelp").visible)
    }

    // Nothing saved: it matches the device, and the slider shows the
    // device's size. Turning that off keeps the size in use. The view only
    // asks; the page sets it (SettingsPage).
    function test_density_matches_the_device_until_turned_off() {
        const view = makeTallView()
        const match = findChild(view, "appearance.densityMatchSwitch")
        const slider = findChild(view, "appearance.densitySlider")
        verify(match.checked, "nothing saved")
        verify(!slider.enabled, "the device picks")
        compare(slider.value, 1, "Comfortable on a computer")
        view.defaultDensity = "touch"
        compare(slider.value, 2, "Touch on a phone")

        const spy = createTemporaryObject(spyComp, testCase, { target: view, signalName: "densityRequested" })
        mouseClick(findChild(view, "appearance.densityMatchDevice"))
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "touch", "keeps the size in use")
        verify(match.checked, "only the page changes it")

        view.densityChoice = "compact"
        verify(!match.checked)
        verify(slider.enabled)
        compare(slider.value, 0)
        wait(0)
        mouseClick(match)
        compare(spy.count, 2)
        compare(spy.signalArguments[1][0], "", "back to the device's")
        verify(!match.checked, "only the page changes it")
    }

    // A step is asked for once the handle is let go, by mouse or keys; the
    // name under the handle stands out.
    function test_density_slider_asks_for_a_step() {
        const view = makeTallView()
        view.densityChoice = "comfortable"
        const slider = findChild(view, "appearance.densitySlider")
        const label = id => findChild(view, "appearance.densityStep." + id)
        verify(Qt.colorEqual(label("comfortable").color, Theme.palette.text))
        verify(Qt.colorEqual(label("touch").color, Theme.palette.textTertiary))
        const spy = createTemporaryObject(spyComp, testCase, { target: view, signalName: "densityRequested" })

        mousePress(slider, slider.width / 2, slider.height / 2)
        mouseMove(slider, slider.width * 3 / 4, slider.height / 2)
        mouseMove(slider, slider.width - 2, slider.height / 2)
        compare(slider.value, 2)
        compare(spy.count, 0, "not while dragged")
        verify(Qt.colorEqual(label("touch").color, Theme.palette.text), "the step it's on")
        mouseRelease(slider, slider.width - 2, slider.height / 2)
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "touch")
        // Still bound after the drag: a choice made elsewhere moves it.
        view.densityChoice = "compact"
        compare(slider.value, 0)

        view.densityChoice = "touch"
        slider.forceActiveFocus()
        keyClick(Qt.Key_Left)
        compare(spy.count, 2)
        compare(spy.signalArguments[1][0], "comfortable")

        view.densityChoice = "comfortable"
        compare(slider.value, 1)
        wait(0)
        mouseClick(slider, slider.width / 2, slider.height / 2)
        compare(spy.count, 2, "the one in use asks for nothing")
    }

    // A screen reader changes the slider and the switch without the moved or
    // toggled a drag or a click sends (screenReader: main.cpp). The change is
    // asked for all the same, or put back while the slider is off.
    function test_density_asks_for_a_screen_readers_change() {
        const view = makeTallView()
        view.densityChoice = "comfortable"
        const slider = findChild(view, "appearance.densitySlider")
        const match = findChild(view, "appearance.densityMatchSwitch")
        const spy = createTemporaryObject(spyComp, testCase, { target: view, signalName: "densityRequested" })

        // Between steps, nearest the one in use: back on it.
        verify(screenReader.setValue(slider, 1.3))
        compare(spy.count, 0)
        compare(slider.value, 1)
        verify(screenReader.setValue(slider, 2))
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "touch")
        view.densityChoice = "touch"
        verify(screenReader.doAction(slider, "Decrease"))
        compare(spy.count, 2)
        compare(spy.signalArguments[1][0], "comfortable")
        view.densityChoice = "comfortable"

        verify(screenReader.doAction(match, "Toggle"))
        compare(spy.count, 3)
        compare(spy.signalArguments[2][0], "", "back to the device's")
        verify(!match.checked, "only the page changes it")

        // Following the device: the slider asks for nothing and stays on its step.
        view.densityChoice = ""
        verify(match.checked)
        verify(screenReader.setValue(slider, 0))
        compare(spy.count, 3)
        compare(slider.value, 1)

        verify(screenReader.doAction(match, "Toggle"))
        compare(spy.count, 4)
        compare(spy.signalArguments[3][0], "comfortable", "keeps the size in use")
        verify(match.checked, "only the page changes it")
    }

    // The steps are the design system's densities, each name under its
    // step. One Basecamp has no name for yet still gets a step, named by its
    // value.
    function test_density_steps_are_the_design_systems() {
        const view = makeTallView()
        const slider = findChild(view, "appearance.densitySlider")
        const label = id => findChild(view, "appearance.densityStep." + id)
        const centreX = item => item.mapToItem(view, item.width / 2, 0).x
        // Each inner name centred under the handle at its step; the ends
        // kept inside.
        function checkPlaces() {
            const ids = view.densities
            const names = label(ids[0]).parent
            for (let i = 0; i < ids.length; ++i) {
                view.densityChoice = ids[i]
                compare(slider.value, i)
                const name = label(ids[i])
                if (i === 0)
                    compare(name.x, 0)
                else if (i === ids.length - 1)
                    fuzzyCompare(name.x + name.width, names.width, 0.5)
                else
                    fuzzyCompare(centreX(name), centreX(slider.handleItem), 0.5)
            }
        }

        compare(view.densities, Theme.densities)
        compare(slider.to, Theme.densities.length - 1)
        compare(Theme.densities.map(id => label(id).text), ["Compact", "Comfortable", "Touch"])
        checkPlaces()

        view.densities = ["compact", "comfortable", "touch", "spacious"]
        compare(slider.to, 3)
        compare(label("spacious").text, "spacious")
        checkPlaces()

        view.densityChoice = "touch"
        const spy = createTemporaryObject(spyComp, testCase, { target: view, signalName: "densityRequested" })
        slider.forceActiveFocus()
        keyClick(Qt.Key_Right)
        compare(spy.count, 1)
        compare(spy.signalArguments[0][0], "spacious", "the step past Touch")

        // Saved as one Basecamp has no name for: shown on its step.
        view.densityChoice = "compact"
        compare(slider.value, 0)
        view.densityChoice = "spacious"
        compare(slider.value, 3)
        compare(slider.Accessible.description, "spacious")
        verify(Qt.colorEqual(label("spacious").color, Theme.palette.text))
        verify(Qt.colorEqual(label("touch").color, Theme.palette.textTertiary))
    }

    // The preview shows the size; nothing in it is clicked or tabbed to.
    function test_density_preview_takes_no_input() {
        const view = makeTallView()
        const preview = findChild(view, "appearance.densityPreview")
        const sw = findChild(view, "appearance.densityPreviewSwitch")
        verify(preview && sw)
        mouseClick(sw)
        verify(sw.checked, "a click does nothing")
        const cursor = findChild(view, "appearance.densityPreviewCursor")
        verify(cursor && cursor.parent === findChild(view, "appearance.densityPreviewBlocker"))
        compare(cursor.cursorShape, Qt.ArrowCursor, "no pointing hand over it")
        const stops = []
        const walk = item => {
            if (item.activeFocusOnTab)
                stops.push(item)
            for (let i = 0; i < item.children.length; ++i)
                walk(item.children[i])
        }
        walk(preview)
        compare(stops.length, 0, "Tab stops in the preview: " + stops)
        // A screen reader's Toggle would flip its switch: it reads the
        // preview as one picture instead.
        verify(sw.Accessible.ignored, "its switch is hidden from screen readers")
        compare(findChild(view, "appearance.densityPreviewFrame").Accessible.name, "Preview of the size")
    }
}

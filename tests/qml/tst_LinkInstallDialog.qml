import QtQuick
import QtTest
import Logos.Controls
import Logos.Theme

import "../../src/Basecamp/Shell"

// The link dialog (#626), instantiated for
// real: what each phase shows, and what a click reports. The backend's checks
// are unit-tested (link_install_flow_test); here the dialog must not send
// more than the person checked, must say what Basecamp's check said and what
// blocks, and must never offer a button that would install while something
// is unknown (G2).
TestCase {
    id: testCase
    name: "LinkInstallDialog"
    when: windowShown
    width: 640
    height: 900

    readonly property var repo: ({
            url: "https://apps.example.org/logos-repo.json",
            host: "apps.example.org",
            displayName: "Example Apps",
            description: "Apps for the tests.",
            homepage: "https://apps.example.org/",
            added: false,
            enabled: false,
            sameNameAs: "",
            trust: {
                status: "unsigned"
            },
            appCount: 4
        })

    readonly property var appA: ({
            name: "a_ui",
            displayName: "A",
            version: "1.0.0",
            size: 2048,
            downloadSize: 6144,
            description: "The A app.",
            platforms: ["linux-amd64"],
            status: "available",
            checked: true,
            trust: {
                status: "unsigned"
            },
            ownTrust: false,
            packages: [
                {
                    name: "a_module",
                    version: "1.0.0",
                    size: 2048,
                    state: "install"
                },
                {
                    name: "deep_module",
                    version: "2.0.0",
                    size: 2048,
                    state: "install"
                },
                {
                    name: "have_module",
                    version: "3.0.0",
                    state: "have"
                },
                {
                    name: "elsewhere_module",
                    state: "outside"
                }
            ]
        })
    readonly property var appB: ({
            name: "b_ui",
            displayName: "B",
            version: "0.1.0",
            size: 2048,
            downloadSize: 2048,
            status: "available",
            checked: false,
            platforms: [],
            trust: {
                status: "untrusted",
                publisher: "Acme"
            },
            ownTrust: true,
            packages: []
        })
    readonly property var appC: ({
            name: "c_ui",
            displayName: "C",
            version: "0.1.0",
            status: "installed",
            checked: false,
            trust: {
                status: "unsigned"
            },
            packages: []
        })
    readonly property var ghost: ({
            name: "ghost_ui",
            displayName: "ghost_ui",
            status: "not_found",
            checked: false
        })
    readonly property var appD: ({
            name: "d_ui",
            displayName: "D",
            version: "1.0.0",
            status: "blocked",
            checked: false,
            trust: {
                status: "invalid"
            },
            ownTrust: true,
            blockedBy: "d_ui",
            packages: []
        })

    function readyState(apps, single, repoOverride) {
        return {
            phase: "ready",
            single: single,
            message: "",
            judging: false,
            repository: repoOverride || testCase.repo,
            apps: apps
        };
    }

    Component {
        id: dialogComp
        LinkInstallDialog {}
    }

    SignalSpy {
        id: confirmedSpy
        signalName: "confirmed"
    }
    SignalSpy {
        id: dismissedSpy
        signalName: "dismissed"
    }
    SignalSpy {
        id: retrySpy
        signalName: "retryRequested"
    }
    SignalSpy {
        id: openSpy
        signalName: "openRequested"
    }
    SignalSpy {
        id: appsSpy
        signalName: "applicationsRequested"
    }

    function deepFind(node, name) {
        if (!node)
            return null;
        if (node.objectName === name)
            return node;
        var kids = [];
        if (node.children)
            for (var i = 0; i < node.children.length; ++i)
                kids.push(node.children[i]);
        if (node.contentItem && kids.indexOf(node.contentItem) < 0)
            kids.push(node.contentItem);
        for (var j = 0; j < kids.length; ++j) {
            var hit = deepFind(kids[j], name);
            if (hit)
                return hit;
        }
        return null;
    }

    // The visible one: a page pushed and popped leaves none behind, but a
    // repeated delegate can be on its way out.
    function find(dlg, name) {
        return deepFind(dlg.contentItem, name);
    }

    function make() {
        var dlg = dialogComp.createObject(testCase);
        var spies = [confirmedSpy, dismissedSpy, retrySpy, openSpy, appsSpy];
        for (var i = 0; i < spies.length; ++i) {
            spies[i].target = dlg;
            spies[i].clear();
        }
        return dlg;
    }

    function button(dlg, name) {
        var all = [];
        for (var i = 0; i < dlg.leftActions.length; ++i)
            all.push(dlg.leftActions[i]);
        for (var j = 0; j < dlg.rightActions.length; ++j)
            all.push(dlg.rightActions[j]);
        for (var k = 0; k < all.length; ++k)
            if (all[k].objectName === name)
                return all[k];
        return null;
    }

    // The footer's buttons that show, left to right, by text.
    function shownButtons(dlg) {
        var out = [];
        var all = [];
        for (var i = 0; i < dlg.leftActions.length; ++i)
            all.push(dlg.leftActions[i]);
        for (var j = 0; j < dlg.rightActions.length; ++j)
            all.push(dlg.rightActions[j]);
        for (var k = 0; k < all.length; ++k)
            if (all[k].visible)
                out.push(all[k].text);
        return out;
    }

    function openWith(state) {
        var dlg = make();
        dlg.linkState = state;
        tryVerify(function () {
            return dlg.opened;
        }, 3000);
        return dlg;
    }

    function waitFor(dlg, name) {
        tryVerify(function () {
            var x = find(dlg, name);
            return x !== null && x.visible;
        }, 3000, name);
        return find(dlg, name);
    }

    function test_opens_on_loading_and_closes_on_idle() {
        var dlg = openWith({
            phase: "loading",
            repository: {
                url: testCase.repo.url,
                host: testCase.repo.host
            }
        });
        compare(dlg.title, "Opening a link");
        verify(find(dlg, "linkInstallSpinner").visible);
        compare(shownButtons(dlg), ["Cancel"]);
        dlg.linkState = {
            phase: "idle"
        };
        tryVerify(function () {
            return !dlg.visible;
        }, 3000);
        // Closed by the backend: not the person's answer.
        compare(dismissedSpy.count, 0);
        dlg.destroy();
    }

    function test_one_app_says_what_the_click_does() {
        var dlg = openWith(readyState([testCase.appA], true));
        compare(dlg.title, "Install A?");
        // A new repository: adding it alone is always on offer.
        compare(shownButtons(dlg), ["Cancel", "Add repository only", "Add and install (1)"]);
        compare(dlg.checkedNames, ["a_ui"]);
        // G1: where it came from, first.
        verify(find(dlg, "linkInstallProvenance").visible);
        // The source: its name, NEW, its host only, and Basecamp's verdict once.
        compare(find(dlg, "linkInstallSourceName").text, "Example Apps");
        compare(find(dlg, "linkInstallSourceState").label, "New repository");
        compare(find(dlg, "linkInstallSourceHost").text, "apps.example.org");
        compare(find(dlg, "linkInstallSourceTrust").text, "Not signed: nobody vouches for it");
        // Shared with the source: no chip of its own.
        waitFor(dlg, "linkInstallApp_a_ui");
        verify(!find(dlg, "linkInstallAppTrust_a_ui").visible);
        compare(find(dlg, "linkInstallSummary").text, "Adds 1 repository · installs 1 app + 2 packages · 6.0 KB");
        button(dlg, "linkInstallConfirm").clicked();
        compare(confirmedSpy.count, 1);
        compare(confirmedSpy.signalArguments[0][0], ["a_ui"]);
        dlg.destroy();
    }

    function test_add_repository_only_sends_no_apps() {
        var dlg = openWith(readyState([testCase.appA], true));
        button(dlg, "linkInstallRepositoryOnly").clicked();
        compare(confirmedSpy.count, 1);
        compare(confirmedSpy.signalArguments[0][0], []);
        dlg.destroy();
    }

    function test_several_apps_title_and_footer_follow_the_ticks() {
        var dlg = openWith(readyState([testCase.appA, testCase.appB, testCase.appC, testCase.ghost], false));
        compare(dlg.title, "Install A?");
        waitFor(dlg, "linkInstallAppCheck_b_ui").clicked();
        compare(dlg.checkedNames, ["a_ui", "b_ui"]);
        compare(dlg.title, "Install 2 apps from Example Apps?");
        compare(button(dlg, "linkInstallConfirm").text, "Add and install (2)");
        find(dlg, "linkInstallAppCheck_a_ui").clicked();
        find(dlg, "linkInstallAppCheck_b_ui").clicked();
        compare(dlg.checkedNames, []);
        // Nothing ticked: the click adds the repository alone, and says so.
        compare(dlg.title, "Add Example Apps?");
        compare(shownButtons(dlg), ["Cancel", "Add repository"]);
        compare(find(dlg, "linkInstallSummary").text, "Adds 1 repository");
        dlg.destroy();
    }

    function test_blocked_rows_say_why_instead_of_a_checkbox() {
        var dlg = openWith(readyState([testCase.appA, testCase.appC, testCase.ghost, testCase.appD], false));
        waitFor(dlg, "linkInstallApp_d_ui");
        verify(!find(dlg, "linkInstallAppCheck_c_ui").visible);
        compare(find(dlg, "linkInstallAppStatus_c_ui").text, "Installed");
        compare(find(dlg, "linkInstallAppStatus_ghost_ui").text, "Not in this repository");
        verify(!find(dlg, "linkInstallAppCheck_d_ui").visible);
        compare(find(dlg, "linkInstallAppStatus_d_ui").text, "Blocked");
        // What blocks it is on the row, in Basecamp's words.
        compare(find(dlg, "linkInstallAppTrust_d_ui").text, "Damaged, or its signature doesn't hold");
        dlg.destroy();
    }

    function test_a_signer_basecamp_cannot_vouch_for_says_so() {
        var dlg = openWith(readyState([testCase.appA, testCase.appB], false));
        var words = waitFor(dlg, "linkInstallAppTrust_b_ui");
        // G8: the name is what it claims; the check is not passed.
        compare(words.text, "Signed by Acme, not verified");
        dlg.destroy();
    }

    function test_trust_still_checked_blocks_the_button() {
        var pending = Object.assign({}, testCase.appA, {
            trust: {
                pending: true
            }
        });
        var state = readyState([pending], true, Object.assign({}, testCase.repo, {
            trust: {}
        }));
        state.judging = true;
        var dlg = openWith(state);
        compare(find(dlg, "linkInstallSourceTrust").text, "Checking who signed it…");
        verify(!button(dlg, "linkInstallConfirm").enabled);
        verify(!button(dlg, "linkInstallRepositoryOnly").enabled);
        state = readyState([testCase.appA], true);
        dlg.linkState = state;
        verify(button(dlg, "linkInstallConfirm").enabled);
        dlg.destroy();
    }

    function test_repository_added_installs_only() {
        var added = Object.assign({}, testCase.repo, {
            added: true,
            enabled: true
        });
        var dlg = openWith(readyState([testCase.appA], true, added));
        compare(shownButtons(dlg), ["Cancel", "Install (1)"]);
        compare(find(dlg, "linkInstallSourceState").label, "In your repositories");
        compare(find(dlg, "linkInstallSummary").text, "Installs 1 app + 2 packages · 6.0 KB");
        dlg.destroy();
    }

    // The repository row says, before anything else, whether the link brings
    // a repository you never added, one you switched off, or one you have:
    // the same chip as the "What changes" rows, never cut short.
    function test_repository_row_chip_says_its_state() {
        var cases = [
            { added: false, enabled: false, label: "New repository", tone: "warning" },
            { added: true, enabled: false, label: "Switched off", tone: "info" },
            { added: true, enabled: true, label: "In your repositories", tone: "neutral" }
        ];
        for (var i = 0; i < cases.length; ++i) {
            var c = cases[i];
            var repo = Object.assign({}, testCase.repo, {
                added: c.added,
                enabled: c.enabled
            });
            var dlg = openWith(readyState([testCase.appA], true, repo));
            var chip = waitFor(dlg, "linkInstallSourceState");
            compare(chip.label, c.label, c.label);
            compare(chip.tone, c.tone, c.label);
            var words = chip.children[0];
            compare(words.text, c.label, c.label);
            tryVerify(function () {
                return chip.width >= words.implicitWidth;
            }, 3000, c.label + " is cut short");
            // One chip: the old NEW badge is gone.
            compare(find(dlg, "linkInstallSourceNew"), null);
            dlg.destroy();
        }
    }

    function test_everything_installed_offers_open() {
        var added = Object.assign({}, testCase.repo, {
            added: true,
            enabled: true
        });
        var dlg = openWith(readyState([testCase.appC], true, added));
        compare(dlg.title, "C is installed");
        compare(shownButtons(dlg), ["Open C", "Done"]);
        button(dlg, "linkInstallOpenApp").clicked();
        compare(openSpy.count, 1);
        compare(openSpy.signalArguments[0][0], "c_ui");
        button(dlg, "linkInstallDone").clicked();
        compare(dismissedSpy.count, 1);
        dlg.destroy();
    }

    function test_drill_into_an_app_and_back_keeps_the_ticks() {
        var dlg = openWith(readyState([testCase.appA, testCase.appB], false));
        waitFor(dlg, "linkInstallAppDrill_a_ui").clicked();
        var page = waitFor(dlg, "linkInstallDetailsApp");
        compare(dlg.title, "A");
        compare(find(dlg, "linkInstallDetailsUrl").text, testCase.repo.url);
        verify(find(dlg, "linkInstallDetailsCopy").visible);
        compare(find(dlg, "linkInstallDetailsDescription").text, "The A app.");
        compare(find(dlg, "linkInstallDetailsWillInstall").count, 2);
        compare(find(dlg, "linkInstallDetailsHave").count, 1);
        compare(find(dlg, "linkInstallDetailsOutside").count, 1);
        compare(find(dlg, "linkInstallDetailsPlatforms").text, "linux-amd64");
        // The tick lives in the dialog, not the page.
        find(dlg, "linkInstallDetailsCheck").clicked();
        compare(dlg.checkedNames, []);
        find(dlg, "linkInstallBack").clicked();
        waitFor(dlg, "linkInstallApp_a_ui");
        verify(!find(dlg, "linkInstallAppCheck_a_ui").checked);
        compare(dlg.checkedNames, []);
        dlg.destroy();
    }

    function test_drill_into_the_source_shows_its_address() {
        var r = Object.assign({}, testCase.repo, {
            sameNameAs: "Logos Official"
        });
        var dlg = openWith(readyState([testCase.appA], true, r));
        // Never hidden behind the drill.
        verify(find(dlg, "linkInstallSameName").visible);
        find(dlg, "linkInstallSource").clicked();
        waitFor(dlg, "linkInstallDetailsSource");
        compare(dlg.title, "Example Apps");
        compare(find(dlg, "linkInstallDetailsUrl").text, testCase.repo.url);
        compare(find(dlg, "linkInstallDetailsHomepage").text, "https://apps.example.org/");
        dlg.destroy();
    }

    // The LogosFrame drawn under a row or the source card, if there is one.
    function frameBeside(item) {
        var kids = item.parent ? item.parent.children : [];
        for (var i = 0; i < kids.length; ++i)
            if (kids[i] !== item && kids[i].borderColor !== undefined && kids[i].backgroundItem !== undefined)
                return kids[i];
        return null;
    }

    // Each app is a card, as in the intent chooser: a frame, its corners, a
    // gap between cards, and the tick's tint inside the rounded shape.
    function test_rows_are_cards_like_the_intent_chooser() {
        var dlg = openWith(readyState([testCase.appA, testCase.appB, testCase.appD], false));
        compare(waitFor(dlg, "linkInstallApps").spacing, Theme.spacing.small);
        var names = ["a_ui", "b_ui", "d_ui"];
        for (var i = 0; i < names.length; ++i) {
            var row = waitFor(dlg, "linkInstallApp_" + names[i]);
            var frame = frameBeside(row);
            verify(frame !== null, names[i] + " sits on a frame");
            compare(row.radius, Theme.spacing.radiusSmall, names[i] + " has rounded corners");
            compare(row.backgroundItem.radius, frame.radius, names[i] + ": the tint and the frame share their corners");
            compare(frame.width, row.width);
            compare(frame.height, row.height);
        }
        verify(find(dlg, "linkInstallApp_a_ui").highlighted);
        dlg.destroy();
    }

    // The source card leaves as much room under its last line as above its
    // title, and its frame and its row agree on their corners. A signer's
    // long name wraps its line, so the card is taller than a plain row.
    function test_the_source_card_is_balanced() {
        var r = Object.assign({}, testCase.repo, {
            trust: {
                status: "untrusted",
                publisher: "The Example Apps Collective of Independent Developers and Friends, Testing Division, Second Office"
            }
        });
        var dlg = openWith(readyState([testCase.appA, testCase.appB], false, r));
        var source = waitFor(dlg, "linkInstallSource");
        var sourceFrame = frameBeside(source);
        verify(sourceFrame !== null);
        compare(source.backgroundItem.radius, sourceFrame.radius);
        compare(sourceFrame.height, source.height);
        var trust = find(dlg, "linkInstallSourceTrust");
        verify(trust.visible);
        // Measured once laid out and drawn.
        waitForRendering(source);
        var first = find(dlg, "linkInstallSourceName").parent;
        var last = trust.parent;
        var top = first.mapToItem(source, 0, 0).y;
        var bottom = source.height - last.mapToItem(source, 0, last.height).y;
        verify(top > 0);
        verify(bottom >= top, "bottom inset " + bottom + " is at least the top inset " + top);
        dlg.destroy();
    }

    // A row with no tick shows the app's icon where the tick would be, the
    // same size, so the names still line up: the installed copy's icon, or
    // the monogram when there is none. Decoration only: the name, version
    // and trust line say which app it is.
    function test_rows_without_a_tick_show_the_icon_or_a_monogram() {
        var installed = Object.assign({}, testCase.appC, {
            iconSource: "file:///profile/plugins/c_ui/icon.png"
        });
        var dlg = openWith(readyState([testCase.appA, installed, testCase.ghost], false));
        waitFor(dlg, "linkInstallApp_ghost_ui");
        var icon = waitFor(dlg, "linkInstallAppIcon_c_ui");
        verify(icon.showsArtwork);
        compare(icon.source.toString(), "file:///profile/plugins/c_ui/icon.png");
        var fallback = waitFor(dlg, "linkInstallAppIcon_ghost_ui");
        verify(fallback.showsMonogram);
        compare(fallback.monogram, "GH");
        // A row with a tick shows the tick, not an icon.
        verify(find(dlg, "linkInstallAppCheck_a_ui").visible);
        verify(!find(dlg, "linkInstallAppIcon_a_ui").visible);
        // The same slot: the names line up.
        var tick = find(dlg, "linkInstallAppCheck_a_ui");
        compare(icon.parent.width, tick.parent.width);
        compare(fallback.parent.width, tick.parent.width);
        dlg.destroy();
    }

    // What can't be installed from this link says so in the error colour:
    // not in the repository, not an app, no build for this system, blocked.
    // Installed is not a problem and stays quiet.
    function test_statuses_that_block_the_install_are_red() {
        var noBuild = {
            name: "mac_ui",
            displayName: "Mac",
            version: "1.0.0",
            status: "no_build",
            checked: false,
            packages: []
        };
        var notApp = {
            name: "a_module",
            displayName: "a_module",
            status: "not_app",
            checked: false
        };
        var dlg = openWith(readyState([testCase.appC, testCase.ghost, notApp, noBuild, testCase.appD], false));
        waitFor(dlg, "linkInstallApp_d_ui");
        var red = ["ghost_ui", "a_module", "mac_ui", "d_ui"];
        for (var i = 0; i < red.length; ++i)
            compare(find(dlg, "linkInstallAppStatus_" + red[i]).color, Theme.palette.error, red[i]);
        compare(find(dlg, "linkInstallAppStatus_ghost_ui").text, "Not in this repository");
        // A pill, as the install dialog's rows: grey for what is in place.
        compare(find(dlg, "linkInstallAppStatus_c_ui").color, Theme.palette.textTertiary);
        compare(find(dlg, "linkInstallAppStatus_c_ui").radius, Theme.spacing.radiusLarge);
        dlg.destroy();
    }

    // Small titles say what each part is: "Repository" over the card, "App"
    // or "Apps" over the list by how many it names; on the results only where
    // both parts show.
    function test_section_titles_name_each_part() {
        var dlg = openWith(readyState([testCase.appA], true));
        waitFor(dlg, "linkInstallApp_a_ui");
        compare(waitFor(dlg, "linkInstallRepositoryTitle").text, "Repository");
        compare(waitFor(dlg, "linkInstallAppsTitle").text, "App");
        dlg.linkState = readyState([testCase.appA, testCase.appC], false);
        tryCompare(find(dlg, "linkInstallAppsTitle"), "text", "Apps");
        var results = {
            phase: "results",
            repository: testCase.repo,
            apps: [testCase.appA, testCase.appC],
            progress: {
                step: "",
                added: true,
                items: [
                    {
                        name: "a_ui",
                        displayName: "A",
                        state: "installed"
                    }
                ]
            }
        };
        dlg.linkState = results;
        compare(waitFor(dlg, "linkInstallResultRepositoryTitle").text, "Repository");
        compare(waitFor(dlg, "linkInstallResultAppsTitle").text, "App");
        verify(!find(dlg, "linkInstallRepositoryTitle").visible);
        // Only the apps part: no titles.
        dlg.linkState = Object.assign({}, results, {
            progress: Object.assign({}, results.progress, {
                added: false
            })
        });
        tryVerify(function () {
            return !find(dlg, "linkInstallResultAppsTitle").visible;
        }, 2000, "no lone title");
        verify(!find(dlg, "linkInstallResultRepositoryTitle").visible);
        dlg.destroy();
    }

    // WCAG contrast of two Qt colours.
    function contrast(a, b) {
        function lum(c) {
            function ch(v) {
                return v <= 0.03928 ? v / 12.92 : Math.pow((v + 0.055) / 1.055, 2.4);
            }
            return 0.2126 * ch(c.r) + 0.7152 * ch(c.g) + 0.0722 * ch(c.b);
        }
        var x = lum(a), y = lum(b);
        return (Math.max(x, y) + 0.05) / (Math.min(x, y) + 0.05);
    }

    function rightEdge(item) {
        return item.mapToItem(null, item.width, 0).x;
    }

    // Every row state on one screen: each status ends at the same x, and the
    // arrow's slot is the same on every row, with an arrow or without.
    function test_status_labels_end_at_the_same_x() {
        var noBuild = {
            name: "mac_ui",
            displayName: "Mac",
            version: "1.0.0",
            status: "no_build",
            checked: false,
            packages: []
        };
        var notApp = {
            name: "a_module",
            displayName: "a_module",
            status: "not_app",
            checked: false
        };
        var dlg = openWith(readyState([testCase.appA, testCase.appC, testCase.ghost, notApp, noBuild, testCase.appD], false));
        waitFor(dlg, "linkInstallApp_d_ui");
        waitForRendering(testCase);
        var statuses = ["c_ui", "ghost_ui", "a_module", "mac_ui", "d_ui"];
        var edge = rightEdge(find(dlg, "linkInstallAppStatus_c_ui"));
        for (var i = 0; i < statuses.length; ++i)
            compare(rightEdge(find(dlg, "linkInstallAppStatus_" + statuses[i])), edge, statuses[i]);
        var names = ["a_ui"].concat(statuses);
        var slot = find(dlg, "linkInstallAppDrillSlot_a_ui");
        verify(slot && slot.width > 0, "the arrow keeps its slot");
        for (var j = 0; j < names.length; ++j) {
            var s = find(dlg, "linkInstallAppDrillSlot_" + names[j]);
            compare(s.mapToItem(null, 0, 0).x, slot.mapToItem(null, 0, 0).x, names[j]);
            compare(s.width, slot.width, names[j]);
        }
        dlg.destroy();
    }

    // The design system's hover is lighter than the card; a hovered row's
    // words stay readable on it (4.5:1), and go back to their own colours.
    // (A ticked row keeps its tint under the pointer, so it isn't here.)
    function test_hovered_rows_keep_their_words_readable() {
        var dlg = openWith(readyState([testCase.appA, testCase.appC, testCase.ghost], false));
        waitFor(dlg, "linkInstallApp_ghost_ui");
        waitForRendering(testCase);
        // (A status is a pill on its own tint, so it isn't here.)
        var cases = [["linkInstallApp_ghost_ui", ["linkInstallAppSubtitle_ghost_ui"]], ["linkInstallApp_c_ui", ["linkInstallAppSubtitle_c_ui"]], ["linkInstallSource", ["linkInstallSourceHost"]]];
        for (var i = 0; i < cases.length; ++i) {
            var row = find(dlg, cases[i][0]);
            // Desktop pointers hover; the offscreen test platform doesn't say so.
            row.hoverEnabled = true;
            mouseMove(row, row.width / 2, row.height / 2);
            tryVerify(function () {
                return row.hovered;
            }, 2000, cases[i][0] + " hovered");
            for (var j = 0; j < cases[i][1].length; ++j) {
                var t = find(dlg, cases[i][1][j]);
                verify(contrast(t.color, row.hoverColor) >= 4.5, cases[i][1][j] + " " + contrast(t.color, row.hoverColor).toFixed(2) + ":1 on hover");
            }
        }
        mouseMove(testCase, 1, 1);
        tryCompare(find(dlg, "linkInstallAppStatus_ghost_ui"), "color", Theme.palette.error);
        dlg.destroy();
    }

    function test_working_shows_each_app_and_hides_on_request() {
        var dlg = openWith({
            phase: "working",
            repository: testCase.repo,
            apps: [testCase.appA, testCase.appB],
            progress: {
                step: "installing",
                hidden: false,
                items: [
                    {
                        name: "a_ui",
                        displayName: "A",
                        version: "1.0.0",
                        state: "installing",
                        fraction: 0.45,
                        received: 450 * 1024,
                        total: 1000 * 1024
                    },
                    {
                        name: "b_ui",
                        displayName: "B",
                        state: "waiting"
                    }
                ]
            }
        });
        compare(dlg.title, "Installing 2 apps");
        compare(shownButtons(dlg), ["Hide"]);
        // Applications' pills: the bytes while they move, with a bar under
        // them, and "Queued" for the next, both in the warning colour.
        compare(waitFor(dlg, "linkInstallItemState_a_ui").text, "v1.0.0 · a_ui");
        compare(find(dlg, "linkInstallItemPill_a_ui").text, "450.0 / 1000.0 KB");
        compare(find(dlg, "linkInstallItemPill_a_ui").color, Theme.palette.warning);
        verify(find(dlg, "linkInstallItemProgress_a_ui").visible);
        compare(find(dlg, "linkInstallItemProgress_a_ui").value, 450 * 1024);
        compare(find(dlg, "linkInstallItemPill_b_ui").text, "Queued");
        compare(find(dlg, "linkInstallItemPill_b_ui").color, Theme.palette.warning);
        verify(!find(dlg, "linkInstallItemProgress_b_ui").visible);
        button(dlg, "linkInstallHide").clicked();
        compare(dismissedSpy.count, 1);
        compare(confirmedSpy.count, 0);
        dlg.destroy();
    }

    // A second link while this one installs: the dialog says, in plain
    // words, why the new one didn't open, and keeps saying it on the results.
    function test_another_link_while_installing_says_why_it_did_not_open() {
        var working = {
            phase: "working",
            repository: testCase.repo,
            apps: [testCase.appA],
            progress: {
                step: "installing",
                hidden: false,
                items: [
                    {
                        name: "a_ui",
                        displayName: "A",
                        state: "installing",
                        fraction: 0.3
                    }
                ]
            }
        };
        var dlg = openWith(working);
        waitFor(dlg, "linkInstallItemState_a_ui");
        verify(!find(dlg, "linkInstallAnotherLink").visible);
        dlg.linkState = Object.assign({}, working, {
            anotherLink: true
        });
        var notice = waitFor(dlg, "linkInstallAnotherLink");
        compare(notice.message, "Another link was opened. Open it again once this install is done.");
        // Done installing: the link can be opened again now.
        dlg.linkState = Object.assign({}, working, {
            phase: "results",
            anotherLink: true,
            progress: {
                step: "",
                added: true,
                items: [
                    {
                        name: "a_ui",
                        displayName: "A",
                        state: "installed"
                    }
                ]
            }
        });
        tryCompare(find(dlg, "linkInstallAnotherLink"), "message", "Another link was opened while this was installing. Open it again now.");
        verify(find(dlg, "linkInstallAnotherLink").visible);
        compare(dismissedSpy.count, 0);
        dlg.destroy();
    }

    // A second link on the confirm screen replaces the first in the same
    // dialog: it isn't the person's answer to the first.
    function test_a_replacing_link_keeps_the_dialog_open() {
        var dlg = openWith(readyState([testCase.appA], true));
        waitFor(dlg, "linkInstallApp_a_ui");
        var other = Object.assign({}, testCase.repo, {
            url: "https://other.example/logos-repo.json",
            host: "other.example",
            displayName: "Other Apps"
        });
        dlg.linkState = {
            phase: "loading",
            repository: {
                url: other.url,
                host: other.host
            }
        };
        verify(dlg.visible);
        compare(dlg.title, "Opening a link");
        dlg.linkState = readyState([Object.assign({}, testCase.appB, {
                checked: true
            })], true, other);
        compare(dlg.title, "Install B?");
        compare(find(dlg, "linkInstallSourceName").text, "Other Apps");
        compare(dlg.checkedNames, ["b_ui"]);
        compare(dismissedSpy.count, 0);
        compare(confirmedSpy.count, 0);
        dlg.destroy();
    }

    function test_results_open_installed_and_explain_the_rest() {
        var full = "docs_logos v0.1.1 is not signed as you approved it, so nothing was installed. More text here.";
        var dlg = openWith({
            phase: "results",
            repository: testCase.repo,
            apps: [testCase.appA],
            progress: {
                step: "",
                added: true,
                items: [
                    {
                        name: "a_ui",
                        displayName: "A",
                        state: "installed"
                    },
                    {
                        name: "docs_logos",
                        displayName: "Docs",
                        state: "failed",
                        reason: "error",
                        error: full
                    },
                    {
                        name: "ghost_ui",
                        displayName: "ghost_ui",
                        state: "skipped",
                        reason: "not_found"
                    }
                ]
            }
        });
        compare(dlg.title, "Installed 1 of 2");
        compare(shownButtons(dlg), ["Done"]);
        compare(find(dlg, "linkInstallResultHeadline").text, "Example Apps was added to your repositories.");
        waitFor(dlg, "linkInstallItemOpen_a_ui").clicked();
        compare(openSpy.signalArguments[0][0], "a_ui");
        // One line why, the whole message behind Details.
        compare(find(dlg, "linkInstallItemState_docs_logos").text, "Couldn't install");
        verify(!find(dlg, "linkInstallItemError_docs_logos").visible);
        find(dlg, "linkInstallItemDetails_docs_logos").clicked();
        verify(find(dlg, "linkInstallItemError_docs_logos").visible);
        compare(find(dlg, "linkInstallItemError_docs_logos").text, full);
        compare(find(dlg, "linkInstallItemState_ghost_ui").text, "Skipped: not in this repository");
        verify(!find(dlg, "linkInstallItemOpen_docs_logos").visible);
        button(dlg, "linkInstallDone").clicked();
        compare(dismissedSpy.count, 1);
        dlg.destroy();
    }

    // U7: a failed row says what happened in a few plain words, with no
    // package id and no raw message; the raw message is behind Details as it
    // came. A kind it doesn't know gets the generic line, not a guess (G8).
    function test_a_failed_row_says_it_in_plain_words() {
        var raw = "broken_ui: download failed for 'broken_ui' — https download of broken_ui-0.1.0.lgx failed: 404 Not Found";
        var failed = function (name, reason, error) {
            return {
                name: name,
                displayName: name.toUpperCase(),
                state: "failed",
                reason: reason,
                error: error
            };
        };
        var dlg = openWith({
            phase: "results",
            repository: testCase.repo,
            apps: [testCase.appA],
            progress: {
                step: "",
                added: true,
                items: [failed("broken_ui", "error", raw), failed("gate_ui", "error", "gate_ui v0.1.1 is not signed as you approved it, so nothing was installed."), failed("odd_ui", "error", "something nobody planned for"), failed("quiet_ui", "unknown", ""), failed("late_ui", "not_listed", ""), failed("away_ui", "handoff", "Applications is not running.")]
            }
        });
        compare(waitFor(dlg, "linkInstallItemState_broken_ui").text, "Download failed");
        compare(find(dlg, "linkInstallItemState_gate_ui").text, "Couldn't install");
        compare(find(dlg, "linkInstallItemState_odd_ui").text, "Couldn't install");
        compare(find(dlg, "linkInstallItemState_quiet_ui").text, "Couldn't install");
        compare(find(dlg, "linkInstallItemState_away_ui").text, "Couldn't install");
        compare(find(dlg, "linkInstallItemState_late_ui").text, "Repository didn't list it");
        // The raw message, unchanged, behind Details.
        var details = find(dlg, "linkInstallItemDetails_broken_ui");
        verify(details.visible);
        details.clicked();
        compare(find(dlg, "linkInstallItemError_broken_ui").text, raw);
        // Every failure has its longer reason behind Details.
        verify(find(dlg, "linkInstallItemDetails_quiet_ui").visible);
        verify(find(dlg, "linkInstallItemDetails_late_ui").visible);
        dlg.destroy();
    }

    function test_repository_only_result_points_to_applications() {
        var dlg = openWith({
            phase: "results",
            repository: testCase.repo,
            apps: [],
            progress: {
                step: "",
                added: true,
                repositoryOnly: true,
                items: []
            }
        });
        compare(dlg.title, "Example Apps added");
        compare(find(dlg, "linkInstallResultHeadline").text, "Example Apps added. 4 apps available in Applications.");
        compare(shownButtons(dlg), ["Open Applications", "Done"]);
        button(dlg, "linkInstallOpenApplications").clicked();
        compare(appsSpy.count, 1);
        dlg.destroy();
    }

    function test_repository_that_could_not_be_added_installs_nothing() {
        var dlg = openWith({
            phase: "results",
            repository: testCase.repo,
            apps: [testCase.appA],
            progress: {
                step: "",
                added: false,
                repositoryError: "no route",
                items: [
                    {
                        name: "a_ui",
                        displayName: "A",
                        state: "failed",
                        reason: "repository"
                    }
                ]
            }
        });
        compare(dlg.title, "Couldn't add Example Apps");
        compare(find(dlg, "linkInstallResultHeadline").text, "Basecamp couldn't add the repository: No route. Nothing was installed.");
        dlg.destroy();
    }

    function test_dismiss_before_the_click_sends_only_dismissed() {
        var dlg = openWith(readyState([testCase.appA, testCase.appB], false));
        dlg.close();
        tryVerify(function () {
            return !dlg.visible;
        }, 3000);
        compare(dismissedSpy.count, 1);
        compare(confirmedSpy.count, 0);
        dlg.destroy();
    }

    // What the install dialog shows, the link dialog shows too: each package
    // the click installs as a row of its "Dependency changes" (the action's
    // pill, the package, its repository, its version, who signed it), what
    // comes from elsewhere, and its warning in its words.
    function test_what_changes_matches_the_install_dialog() {
        var dlg = openWith(readyState([testCase.appA], true));
        waitFor(dlg, "linkInstallChanges");
        compare(waitFor(dlg, "linkInstallChange_a_ui").text, "a_ui (Example Apps)  v1.0.0");
        compare(waitFor(dlg, "linkInstallChange_a_module").text, "a_module (Example Apps)  v1.0.0");
        compare(waitFor(dlg, "linkInstallChange_deep_module").text, "deep_module (Example Apps)  v2.0.0");
        verify(find(dlg, "linkInstallChange_have_module") === null, "what you have doesn't change");
        verify(find(dlg, "linkInstallChangeTrust_a_ui").visible, "who signed it");
        var outside = find(dlg, "linkInstallOutside");
        verify(outside.visible);
        compare(outside.severity, LogosNotice.Warning);
        verify(outside.message.indexOf("elsewhere_module") >= 0);
        // Nothing ticked: nothing changes, nothing to warn about.
        find(dlg, "linkInstallApp_a_ui").clicked();
        tryVerify(function () {
            return !find(dlg, "linkInstallChanges").visible && !find(dlg, "linkInstallOutside").visible;
        }, 2000, "no changes once unticked");
        dlg.destroy();
    }

    function test_trust_warning_is_the_install_dialogs() {
        var signed = Object.assign({}, testCase.appB, {
            checked: true,
            notice: {
                needsPrompt: true,
                blocked: false,
                packages: [
                    {
                        name: "b_ui",
                        version: "0.1.0",
                        status: "untrusted",
                        fingerprint: "ab12"
                    }
                ],
                publishers: [
                    {
                        did: "did:key:acme",
                        fingerprint: "ab12",
                        name: "Acme",
                        packages: ["b_ui"]
                    }
                ]
            }
        });
        var dlg = openWith(readyState([signed], true));
        var warning = waitFor(dlg, "installTrust.warning");
        compare(warning.severity, LogosNotice.Warning);
        compare(warning.title, "Not everything here is from a publisher you trust.");
        verify(warning.message.indexOf("Install only if you trust its source.") >= 0);
        verify(warning.message.indexOf("“Acme” · key ab12 · b_ui") >= 0);
        // As the install dialog's button says it.
        compare(button(dlg, "linkInstallConfirm").text, "Add and install anyway (1)");
        // Never an offer to trust the publisher from a link.
        verify(warning.message.indexOf("Trusting") < 0);
        dlg.destroy();
    }

    // The success screen: each app a card, as in the intent chooser, with
    // the installed copy's icon, its name and package, a green "Installed"
    // pill, and Open.
    function test_results_show_each_app_as_a_card() {
        var dlg = openWith({
            phase: "results",
            repository: testCase.repo,
            apps: [testCase.appA, testCase.appB],
            progress: {
                step: "",
                added: true,
                items: [
                    {
                        name: "a_ui",
                        displayName: "A",
                        version: "1.0.0",
                        state: "installed",
                        iconSource: "file:///installed/a.png"
                    },
                    {
                        name: "b_ui",
                        displayName: "B",
                        version: "0.1.0",
                        state: "installed"
                    }
                ]
            }
        });
        var card = waitFor(dlg, "linkInstallItem_a_ui");
        verify(card.height >= find(dlg, "linkInstallItemIcon_a_ui").height);
        compare(String(find(dlg, "linkInstallItemIcon_a_ui").source), "file:///installed/a.png");
        compare(find(dlg, "linkInstallItemState_a_ui").text, "v1.0.0 · a_ui");
        compare(find(dlg, "linkInstallItemPill_a_ui").text, "Installed");
        compare(find(dlg, "linkInstallItemPill_a_ui").color, Theme.palette.success);
        var open = find(dlg, "linkInstallItemOpen_a_ui");
        verify(open.visible);
        open.clicked();
        compare(openSpy.count, 1);
        compare(openSpy.signalArguments[0][0], "a_ui");
        // The backend closes it: its phase goes back to idle (see
        // link_install_flow_test openClosesTheDialog), and the dialog goes
        // without a second answer.
        dlg.linkState = {
            phase: "idle"
        };
        tryVerify(function () {
            return !dlg.visible;
        }, 2000, "closed after Open");
        compare(dismissedSpy.count, 0);
        dlg.destroy();
    }

    function resultsWith(items) {
        return {
            phase: "results",
            repository: testCase.repo,
            apps: [testCase.appA, testCase.appB],
            progress: {
                step: "",
                added: true,
                items: items
            }
        };
    }

    // One app asked for and installed: the main button opens it, the way the
    // person is going. Done stays as the second button. A failed or refused
    // install, or several apps, keep Done as the main one: Open only on an
    // app the results show as installed (G2).
    function test_one_app_installed_opens_from_the_main_button() {
        var a = {
            name: "a_ui",
            displayName: "A",
            version: "1.0.0",
            state: "installed"
        };
        var dlg = openWith(resultsWith([a]));
        waitFor(dlg, "linkInstallItem_a_ui");
        compare(shownButtons(dlg), ["Done", "Open A"]);
        var open = button(dlg, "linkInstallResultOpen");
        compare(open.variant, LogosButton.Variant.Primary);
        compare(button(dlg, "linkInstallDone").variant, LogosButton.Variant.Secondary);
        verify(!find(dlg, "linkInstallItemOpen_a_ui").visible, "one Open, not two");
        open.clicked();
        compare(openSpy.count, 1);
        compare(openSpy.signalArguments[0][0], "a_ui");
        compare(dismissedSpy.count, 0);
        dlg.destroy();

        var failed = {
            name: "a_ui",
            displayName: "A",
            version: "1.0.0",
            state: "failed",
            error: "HTTP status 404"
        };
        dlg = openWith(resultsWith([failed]));
        waitFor(dlg, "linkInstallItem_a_ui");
        compare(shownButtons(dlg), ["Done"]);
        compare(button(dlg, "linkInstallDone").variant, LogosButton.Variant.Primary);
        dlg.destroy();

        var skipped = {
            name: "a_ui",
            displayName: "A",
            state: "skipped",
            reason: "not_found"
        };
        dlg = openWith(resultsWith([skipped]));
        waitFor(dlg, "linkInstallItem_a_ui");
        compare(shownButtons(dlg), ["Done"]);
        dlg.destroy();

        var b = {
            name: "b_ui",
            displayName: "B",
            version: "0.1.0",
            state: "installed"
        };
        dlg = openWith(resultsWith([a, b]));
        waitFor(dlg, "linkInstallItem_b_ui");
        compare(shownButtons(dlg), ["Done"]);
        compare(button(dlg, "linkInstallDone").variant, LogosButton.Variant.Primary);
        verify(find(dlg, "linkInstallItemOpen_a_ui").visible);
        verify(find(dlg, "linkInstallItemOpen_b_ui").visible);
        dlg.destroy();
    }

    function test_unreachable_offers_retry_and_no_install() {
        var dlg = openWith({
            phase: "unreachable",
            message: "it timed out",
            repository: {
                url: testCase.repo.url,
                host: testCase.repo.host
            }
        });
        compare(shownButtons(dlg), ["Cancel", "Try again"]);
        var problem = find(dlg, "linkInstallProblem");
        verify(problem.visible);
        // The reason as a sentence: capitalised, with a stop.
        verify(problem.message.indexOf("It timed out.") >= 0);
        compare(problem.severity, LogosNotice.Error);
        button(dlg, "linkInstallRetry").clicked();
        compare(retrySpy.count, 1);
        compare(confirmedSpy.count, 0);
        dlg.destroy();
    }

    function test_more_than_twenty_cannot_be_confirmed() {
        var apps = [];
        for (var i = 0; i < 21; ++i)
            apps.push({
                name: "app_" + i,
                displayName: "App " + i,
                status: "available",
                checked: true,
                trust: {
                    status: "unsigned"
                },
                packages: []
            });
        var dlg = openWith(readyState(apps, false));
        compare(dlg.checkedNames.length, 21);
        verify(!button(dlg, "linkInstallConfirm").enabled);
        verify(find(dlg, "linkInstallTooMany").visible);
        dlg.destroy();
    }
}

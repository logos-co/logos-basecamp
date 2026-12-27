import QtQuick
import QtTest
import Logos.Controls
import Logos.Theme

import "../../shell-common/Basecamp/Shell"
import "FitChecks.js" as FitChecks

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

    // A real repository's name, and app names as long as real ones get.
    readonly property string longRepo: "Zaki Bazaar — The finest (and coarsest) modules from across the lands"

    readonly property var repo: ({
            url: "https://apps.example.org/logos-repo.json",
            host: "apps.example.org",
            displayName: "Example Apps",
            description: "Apps for the tests.",
            homepage: "https://apps.example.org/",
            added: false,
            enabled: false,
            sameNameAs: "",
            appCount: 4,
            unlisted: 0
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
            blockedBy: "d_ui",
            packages: []
        })

    function readyState(apps, single, repoOverride) {
        return {
            phase: "ready",
            single: single,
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

    // The flow's `state`, and its `progress` in the state for brevity.
    function show(dlg, state) {
        dlg.progress = state.progress || ({});
        dlg.linkState = state;
    }

    function openWith(state) {
        var dlg = make();
        show(dlg, state);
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
        show(dlg, {
            phase: "idle"
        });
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
        compare(find(dlg, "linkInstallSourceState").text, "New repository");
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
        show(dlg, state);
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
        compare(find(dlg, "linkInstallSourceState").text, "In your repositories");
        compare(find(dlg, "linkInstallSummary").text, "Installs 1 app + 2 packages · 6.0 KB");
        dlg.destroy();
    }

    // The badges among an item's children (LogosBadge: a label and a
    // background of its own).
    function badgesIn(item) {
        var out = [];
        for (var i = 0; i < item.children.length; ++i) {
            var c = item.children[i];
            if (c.visible && c.labelItem !== undefined && c.backgroundItem !== undefined && c.iconItem !== undefined)
                out.push(c);
        }
        return out;
    }

    // The repository row says, before anything else, whether the link brings
    // a repository you never added, one you switched off, or one you have:
    // the design system's pill, in the colours of the dialog's other states,
    // never cut short, and the only pill on the row.
    function test_repository_row_badge_says_its_state() {
        var cases = [
            { added: false, enabled: false, label: "New repository", color: Theme.palette.warning },
            { added: true, enabled: false, label: "Switched off", color: Theme.palette.info },
            { added: true, enabled: true, label: "In your repositories", color: Theme.palette.textTertiary }
        ];
        for (var i = 0; i < cases.length; ++i) {
            var c = cases[i];
            var repo = Object.assign({}, testCase.repo, {
                added: c.added,
                enabled: c.enabled
            });
            var dlg = openWith(readyState([testCase.appA], true, repo));
            var badge = waitFor(dlg, "linkInstallSourceState");
            compare(badge.text, c.label, c.label);
            compare(badge.color, c.color, c.label);
            tryVerify(function () {
                return badge.labelItem.width >= badge.labelItem.implicitWidth - 0.5;
            }, 3000, c.label + " is cut short");
            // One pill on the row: no NEW badge beside it.
            compare(badgesIn(badge.parent).length, 1, c.label + ": one pill");
            dlg.destroy();
        }
    }

    // A real repository's long name elides, and its pill stays inside the
    // row, at phone width too.
    function test_a_long_repository_name_elides_and_keeps_its_badge_in_the_row() {
        var longRepoState = Object.assign({}, testCase.repo, {
            displayName: testCase.longRepo
        });
        var widths = [390, 700, 1280];
        for (var i = 0; i < widths.length; ++i) {
            testCase.width = widths[i];
            var dlg = openWith(readyState([testCase.appA], true, longRepoState));
            var name = waitFor(dlg, "linkInstallSourceName");
            var badge = find(dlg, "linkInstallSourceState");
            waitForRendering(testCase);
            var row = name.parent;
            verify(badge.x + badge.width <= row.width + 0.5, widths[i] + ": the badge ends at " + (badge.x + badge.width) + " in a row " + row.width + " wide");
            verify(name.width <= name.implicitWidth + 0.5, widths[i] + ": never wider than its text");
            if (widths[i] < 1280)
                verify(name.truncated, widths[i] + ": the name elides");
            // The source page's name and New badge too.
            find(dlg, "linkInstallSource").clicked();
            var pageName = waitFor(dlg, "linkInstallDetailsSourceName");
            var pageBadge = find(dlg, "linkInstallDetailsSourceNew");
            waitForRendering(testCase);
            verify(pageBadge.x + pageBadge.width <= pageName.parent.width + 0.5, widths[i] + ": New stays in the row");
            dlg.destroy();
        }
        testCase.width = 640;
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
        var a = Object.assign({}, testCase.appA, {
            trust: {
                status: "untrusted",
                publisher: "The Example Apps Collective of Independent Developers and Friends, Testing Division, Second Office"
            }
        });
        var dlg = openWith(readyState([a, testCase.appB], false));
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
        show(dlg, readyState([testCase.appA, testCase.appC], false));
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
        show(dlg, results);
        compare(waitFor(dlg, "linkInstallResultRepositoryTitle").text, "Repository");
        compare(waitFor(dlg, "linkInstallResultAppsTitle").text, "App");
        verify(!find(dlg, "linkInstallRepositoryTitle").visible);
        // Only the apps part: no titles.
        show(dlg, Object.assign({}, results, {
            progress: Object.assign({}, results.progress, {
                added: false
            })
        }));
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
    // words stay readable on it (4.5:1), and go back to their own colours
    // once the pointer leaves. (A ticked row keeps its tint under the
    // pointer, so it isn't here.)
    function test_hovered_rows_keep_their_words_readable() {
        var noBuild = {
            name: "mac_ui",
            displayName: "Mac",
            version: "1.0.0",
            status: "no_build",
            checked: false,
            platforms: ["plan9-mips"],
            packages: []
        };
        var dlg = openWith(readyState([testCase.appA, testCase.appC, noBuild], false));
        waitFor(dlg, "linkInstallApp_mac_ui");
        waitForRendering(testCase);
        // [row, its words, their own colour]
        var cases = [["linkInstallApp_mac_ui", "linkInstallAppSubtitle_mac_ui", Theme.palette.textSubtle], ["linkInstallApp_c_ui", "linkInstallAppSubtitle_c_ui", Theme.palette.textSubtle], ["linkInstallSource", "linkInstallSourceHost", Theme.palette.textSecondary]];
        for (var i = 0; i < cases.length; ++i) {
            var row = find(dlg, cases[i][0]);
            var words = find(dlg, cases[i][1]);
            compare(words.color, cases[i][2], cases[i][1] + " before");
            // Desktop pointers hover; the offscreen test platform doesn't say so.
            row.hoverEnabled = true;
            mouseMove(row, row.width / 2, row.height / 2);
            tryVerify(function () {
                return row.hovered;
            }, 2000, cases[i][0] + " hovered");
            verify(contrast(words.color, row.hoverColor) >= 4.5, cases[i][1] + " " + contrast(words.color, row.hoverColor).toFixed(2) + ":1 on hover");
            mouseMove(testCase, 1, 1);
            tryVerify(function () {
                return !row.hovered;
            }, 2000, cases[i][0] + " left");
            tryCompare(words, "color", cases[i][2], 2000, cases[i][1] + " back to its own colour");
        }
        dlg.destroy();
    }

    // A row a click does nothing with (not in the repository, not an app)
    // takes no focus and shows no hover; a tickable row is one tab stop
    // that says its state, its checkbox drawn inside it.
    function test_rows_take_focus_only_where_a_click_does_something() {
        var notApp = {
            name: "a_module",
            displayName: "a_module",
            status: "not_app",
            checked: false
        };
        var dlg = openWith(readyState([testCase.appA, testCase.appC, testCase.ghost, notApp], false));
        waitFor(dlg, "linkInstallApp_a_module");
        var still = ["ghost_ui", "a_module"];
        for (var i = 0; i < still.length; ++i) {
            var r = find(dlg, "linkInstallApp_" + still[i]);
            compare(r.focusPolicy, Qt.NoFocus, still[i] + " takes no focus");
            verify(!r.activeFocusOnTab, still[i] + " is no tab stop");
            verify(!r.hoverEnabled, still[i] + " shows no hover");
        }
        var c = find(dlg, "linkInstallApp_c_ui");
        compare(c.focusPolicy, Qt.StrongFocus, "an installed row opens its details");
        var a = find(dlg, "linkInstallApp_a_ui");
        compare(a.focusPolicy, Qt.StrongFocus);
        compare(a.Accessible.role, Accessible.CheckBox);
        verify(a.Accessible.checked, "says it is ticked");
        var check = find(dlg, "linkInstallAppCheck_a_ui");
        compare(check.focusPolicy, Qt.NoFocus, "one tab stop: the row");
        verify(check.Accessible.ignored, "one name: the row's");
        // Space on the focused row ticks it.
        a.forceActiveFocus();
        keyClick(Qt.Key_Space);
        compare(dlg.checkedNames, []);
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
        show(dlg, Object.assign({}, working, {
            anotherLink: true
        }));
        var notice = waitFor(dlg, "linkInstallAnotherLink");
        compare(notice.message, "Another link was opened. Open it again once this install is done.");
        // Done installing: the link can be opened again now.
        show(dlg, Object.assign({}, working, {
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
        }));
        tryCompare(find(dlg, "linkInstallAnotherLink"), "message", "Another link was opened while this was installing. Open it again now.");
        verify(find(dlg, "linkInstallAnotherLink").visible);
        compare(dismissedSpy.count, 0);
        dlg.destroy();
    }

    // A second link while this one is on the confirm screen (or still
    // loading): it isn't opened, the dialog keeps this repository under the
    // pointer, and says why (G10).
    function test_another_link_on_the_confirm_screen_leaves_it_as_it_is() {
        var ready = readyState([testCase.appA], true);
        var dlg = openWith(ready);
        waitFor(dlg, "linkInstallApp_a_ui");
        verify(!find(dlg, "linkInstallAnotherLink").visible);
        show(dlg, Object.assign({}, ready, {
            anotherLink: true
        }));
        var notice = waitFor(dlg, "linkInstallAnotherLink");
        compare(notice.message, "Another link was opened. Open it again once you've answered this one.");
        compare(find(dlg, "linkInstallSourceName").text, "Example Apps");
        compare(dlg.checkedNames, ["a_ui"]);
        verify(button(dlg, "linkInstallConfirm").enabled);
        dlg.destroy();
        dlg = openWith({
            phase: "loading",
            anotherLink: true,
            repository: {
                url: testCase.repo.url,
                host: testCase.repo.host
            }
        });
        compare(waitFor(dlg, "linkInstallAnotherLink").message, "Another link was opened. Open it again once you've answered this one.");
        dlg.destroy();
    }

    // A new link after a problem screen opens in the same dialog: it isn't
    // the person's answer to the first.
    function test_a_replacing_link_keeps_the_dialog_open() {
        var dlg = openWith({
            phase: "unreachable",
            reason: "timeout",
            repository: {
                url: testCase.repo.url,
                host: testCase.repo.host
            }
        });
        var other = Object.assign({}, testCase.repo, {
            url: "https://other.example/logos-repo.json",
            host: "other.example",
            displayName: "Other Apps"
        });
        show(dlg, {
            phase: "loading",
            repository: {
                url: other.url,
                host: other.host
            }
        });
        verify(dlg.visible);
        compare(dlg.title, "Opening a link");
        show(dlg, readyState([Object.assign({}, testCase.appB, {
                checked: true
            })], true, other));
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
                repositoryError: "failed",
                repositoryErrorDetail: "no route",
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
        compare(find(dlg, "linkInstallResultHeadline").text, "Basecamp couldn't add the repository. No route. Nothing was installed.");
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
        compare(waitFor(dlg, "linkInstall.change.a_ui").text, "a_ui (Example Apps)  v1.0.0");
        compare(waitFor(dlg, "linkInstall.change.a_module").text, "a_module (Example Apps)  v1.0.0");
        compare(waitFor(dlg, "linkInstall.change.deep_module").text, "deep_module (Example Apps)  v2.0.0");
        verify(find(dlg, "linkInstall.change.have_module") === null, "what you have doesn't change");
        verify(find(dlg, "linkInstall.trust.a_ui").visible, "who signed it");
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
        show(dlg, {
            phase: "idle"
        });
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
            reason: "timeout",
            repository: {
                url: testCase.repo.url,
                host: testCase.repo.host
            }
        });
        compare(shownButtons(dlg), ["Cancel", "Try again"]);
        var problem = find(dlg, "linkInstallProblem");
        verify(problem.visible);
        compare(problem.message, "Basecamp couldn't reach " + testCase.repo.url + ". It took too long to answer. Nothing was added or installed.");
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

    // ── Words the backend leaves to the dialog (G11) ───────────────────────

    function test_each_problem_says_why_data() {
        return [
            { tag: "timeout", phase: "unreachable", reason: "timeout", detail: "", says: "It took too long to answer." },
            { tag: "too_large", phase: "unreachable", reason: "too_large", detail: "", says: "larger than a repository's can be" },
            { tag: "http", phase: "unreachable", reason: "http", detail: "404", says: "HTTP status 404" },
            { tag: "redirect", phase: "unreachable", reason: "redirect", detail: "", says: "isn't a secure (https) address" },
            { tag: "network", phase: "unreachable", reason: "network", detail: "host not found", says: "The connection failed. Host not found." },
            { tag: "not_https", phase: "unreachable", reason: "not_https", detail: "", says: "only over https" },
            { tag: "not_repository", phase: "invalid", reason: "not_repository", detail: "", says: "didn't answer with a repository description" },
            { tag: "index_missing", phase: "invalid", reason: "index_missing", detail: "", says: "names no list of packages" },
            { tag: "index_address", phase: "invalid", reason: "index_address", detail: "", says: "list of packages isn't at a secure" },
            { tag: "not_index", phase: "invalid", reason: "not_index", detail: "", says: "isn't one Basecamp can read" },
            { tag: "includes", phase: "invalid", reason: "includes", detail: "", says: "includes other repositories" }
        ];
    }

    function test_each_problem_says_why(data) {
        var dlg = openWith({
            phase: data.phase,
            reason: data.reason,
            detail: data.detail,
            repository: {
                url: testCase.repo.url,
                host: testCase.repo.host
            }
        });
        var problem = waitFor(dlg, "linkInstallProblem");
        verify(problem.message.indexOf(data.says) >= 0, problem.message);
        verify(problem.message.indexOf("Nothing was added or installed.") >= 0);
        dlg.destroy();
    }

    function test_how_hidden_installs_ended_in_words() {
        var dlg = make();
        var w = dlg.endedWords({ ok: true, repository: "Example Apps", chosen: 1, installed: 1, only: "A", notInstalled: [] });
        compare(w.title, "Installed A");
        compare(w.message, "");
        w = dlg.endedWords({ ok: false, repository: "Example Apps", chosen: 1, installed: 0, only: "A", notInstalled: ["A"] });
        compare(w.title, "Couldn't install A");
        compare(w.message, "Not installed: A. Applications says why.");
        w = dlg.endedWords({ ok: true, repository: "Example Apps", chosen: 3, installed: 3, notInstalled: [] });
        compare(w.title, "Installed 3 apps from Example Apps");
        w = dlg.endedWords({ ok: false, repository: "Example Apps", chosen: 3, installed: 1, notInstalled: ["B", "C"] });
        compare(w.title, "Installed 1 of 3 apps from Example Apps");
        compare(w.message, "Not installed: B, C. Applications says why.");
        w = dlg.endedWords({ ok: true, repository: "Example Apps", repositoryOnly: true });
        compare(w.title, "Example Apps added");
        w = dlg.endedWords({ ok: false, repository: "Example Apps", repositoryError: "timeout", repositoryErrorDetail: "" });
        compare(w.title, "Couldn't add Example Apps");
        compare(w.message, "Nothing was installed. It took too long.");
        w = dlg.endedWords({ ok: false, repository: "Example Apps", repositoryError: "failed", repositoryErrorDetail: "no route" });
        compare(w.message, "Nothing was installed. No route.");
        compare(dlg.refusalWords("address"), "Basecamp can't use the repository address in that link.");
        compare(dlg.refusalWords("busy"), "Apps from another link are still installing. Open this link again when they're done.");
        dlg.destroy();
    }

    // More apps than the dialog lists: it says how many it left out.
    function test_apps_left_out_of_the_list_are_counted() {
        var many = Object.assign({}, testCase.repo, {
            appCount: 3000,
            unlisted: 2950
        });
        var dlg = openWith(readyState([testCase.appA], false, many));
        var line = waitFor(dlg, "linkInstallUnlisted");
        verify(line.text.indexOf("2950 more apps") === 0, line.text);
        show(dlg, readyState([testCase.appA], false));
        tryVerify(function () {
            return !find(dlg, "linkInstallUnlisted").visible;
        }, 2000, "none left out, nothing said");
        dlg.destroy();
    }

    // ── The repository's verdict comes from what is ticked (#16) ───────────

    function test_the_repository_line_speaks_for_the_ticked_apps() {
        var signedBy = {
            status: "trusted",
            publisher: "Logos"
        };
        var a = Object.assign({}, testCase.appA, {
            trust: signedBy,
            packages: []
        });
        var b = Object.assign({}, testCase.appB, {
            checked: true,
            trust: signedBy
        });
        var apps = [a, b];
        for (var i = 0; i < 5; ++i)
            apps.push({
                name: "u" + i + "_ui",
                displayName: "U" + i,
                version: "1.0.0",
                status: "available",
                checked: false,
                trust: {
                    status: "unsigned"
                },
                packages: []
            });
        var dlg = openWith(readyState(apps, false));
        var line = waitFor(dlg, "linkInstallSourceTrust");
        // Two signed apps ticked, five unsigned not: the line is theirs.
        compare(line.text, "Signed by Logos");
        verify(!find(dlg, "linkInstallAppTrust_a_ui").visible, "a ticked app shares it");
        verify(waitFor(dlg, "linkInstallAppTrust_u0_ui").visible, "an unticked one that differs says its own");
        // One unsigned ticked too: most still share the line, that one says its own.
        waitFor(dlg, "linkInstallAppCheck_u0_ui").clicked();
        compare(line.text, "Signed by Logos");
        verify(find(dlg, "linkInstallAppTrust_u0_ui").visible);
        // Nothing ticked: no line for the repository; each row its own.
        find(dlg, "linkInstallAppCheck_a_ui").clicked();
        find(dlg, "linkInstallAppCheck_b_ui").clicked();
        find(dlg, "linkInstallAppCheck_u0_ui").clicked();
        compare(dlg.checkedNames, []);
        tryVerify(function () {
            return !line.parent.visible;
        }, 2000, "no repository verdict with nothing ticked");
        verify(find(dlg, "linkInstallAppTrust_a_ui").visible);
        dlg.destroy();
    }

    // Rows are judged a few at a time: one still waiting holds the button
    // only once it is ticked.
    function test_a_row_still_judged_holds_the_button_only_when_ticked() {
        var waiting = Object.assign({}, testCase.appB, {
            trust: {
                pending: true
            }
        });
        var dlg = openWith(readyState([testCase.appA, waiting], false));
        verify(waitFor(dlg, "linkInstallApp_b_ui").visible);
        verify(button(dlg, "linkInstallConfirm").enabled, "an unticked row still judged holds nothing");
        find(dlg, "linkInstallAppCheck_b_ui").clicked();
        verify(!button(dlg, "linkInstallConfirm").enabled, "ticked, it must be judged first");
        compare(find(dlg, "linkInstallSourceTrust").text, "Checking who signed it…");
        dlg.destroy();
    }

    // What changes: the design system's pill, not one of the shell's own.
    function test_what_changes_rows_use_the_design_systems_pill() {
        var dlg = openWith(readyState([testCase.appA], true));
        var pill = waitFor(dlg, "linkInstall.action.a_ui");
        verify(pill.labelItem !== undefined && pill.backgroundItem !== undefined, "a LogosBadge");
        compare(pill.text, "Install");
        compare(pill.color, Theme.palette.success);
        dlg.destroy();
    }

    // ── What must be read before "anyway" is in view (#5, G13) ─────────────

    function signedApp(name, display) {
        return {
            name: name,
            displayName: display,
            version: "12.40.1-rc.3",
            size: 2048,
            downloadSize: 2048,
            status: "available",
            checked: true,
            platforms: [],
            trust: {
                status: "untrusted",
                publisher: "Acme"
            },
            notice: {
                needsPrompt: true,
                blocked: false,
                packages: [
                    {
                        name: name,
                        version: "12.40.1-rc.3",
                        status: "untrusted",
                        fingerprint: "AE21 6C2E F524 7A37"
                    }
                ],
                publishers: [
                    {
                        did: "did:key:acme",
                        fingerprint: "AE21 6C2E F524 7A37",
                        name: "Acme",
                        packages: [name]
                    }
                ]
            },
            packages: []
        };
    }

    function longReady() {
        var longRepoState = Object.assign({}, testCase.repo, {
            displayName: testCase.longRepo,
            host: "modules.zaki-bazaar.example.org"
        });
        var apps = [signedApp("zaki_bazaar_ledger_and_inventory_ui", "Zaki Bazaar Ledger and Inventory Manager"), signedApp("zaki_bazaar_caravan_routes_ui", "Caravan Routes Across the Lands")];
        for (var i = 0; i < 4; ++i)
            apps.push(Object.assign(signedApp("zaki_spare_" + i + "_ui", "Spare Module Number " + i), {
                checked: false
            }));
        return readyState(apps, false, longRepoState);
    }

    function overflowOf(item, root) {
        return FitChecks.overflow(item).map(child => FitChecks.describe(child, root)).join("; ");
    }

    function test_the_warning_is_above_the_list_and_in_view_data() {
        return [390, 700, 1280].map(w => ({ tag: String(w), width: w }));
    }

    function test_the_warning_is_above_the_list_and_in_view(data) {
        testCase.width = data.width;
        testCase.height = 844;
        var dlg = openWith(longReady());
        var warning = waitFor(dlg, "installTrust.warning");
        var list = find(dlg, "linkInstallApps");
        waitForRendering(testCase);
        compare(button(dlg, "linkInstallConfirm").text, "Add and install anyway (2)");
        var w = warning.mapToItem(list.parent.parent, 0, 0).y;
        var l = list.mapToItem(list.parent.parent, 0, 0).y;
        verify(w < l, "the warning (" + w + ") comes before the list (" + l + ")");
        // In view with the body scrolled to the top: no scrolling to find it.
        var view = dlg.scrollViewItem;
        var bottom = warning.mapToItem(view, 0, warning.height).y;
        verify(bottom <= view.height + 0.5, data.width + ": the warning ends at " + bottom + " in a " + view.height + " px body");
        compare(overflowOf(dlg.contentItem, dlg.contentItem), "", "the body fits");
        dlg.destroy();
        testCase.width = 640;
        testCase.height = 900;
    }

    function test_fits_with_real_data_data() {
        var out = [];
        [390, 700, 1280].forEach(function (w) {
            out.push({ tag: "ready-" + w, width: w, phase: "ready" });
            out.push({ tag: "working-" + w, width: w, phase: "working" });
        });
        return out;
    }

    function test_fits_with_real_data(data) {
        testCase.width = data.width;
        testCase.height = 844;
        var state = longReady();
        if (data.phase === "working")
            state = Object.assign({}, state, {
                phase: "working",
                progress: {
                    step: "installing",
                    hidden: false,
                    items: [
                        { name: "zaki_bazaar_ledger_and_inventory_ui", displayName: "Zaki Bazaar Ledger and Inventory Manager", version: "12.40.1-rc.3", state: "installing", received: 734003, total: 104857600 },
                        { name: "zaki_bazaar_caravan_routes_ui", displayName: "Caravan Routes Across the Lands", version: "12.40.1-rc.3", state: "waiting" }
                    ]
                }
            });
        var dlg = openWith(state);
        waitForRendering(testCase);
        compare(overflowOf(dlg.contentItem, dlg.contentItem), "", "the body fits");
        compare(overflowOf(dlg.footer, dlg.footer), "", "the buttons fit");
        dlg.destroy();
        testCase.width = 640;
        testCase.height = 900;
    }
}

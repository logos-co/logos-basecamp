import QtQuick
import QtTest
import Logos.Controls

import "../../shell-common/Basecamp/Shell"

// The shell's toasts over the apps (#612): what an automatic answer says,
// that one toast is up at a time, and that they stay off the navigation.
// Also a link's toasts (#626): the overlay shows them here, so they get the
// same spot, the same one-at-a-time, and ShellCore's clickable rect.
// `shown`, not `visible`: a TestCase isn't on screen, so nothing in it is.
TestCase {
    id: testCase
    name: "ShellToasts"
    when: windowShown
    width: 1280
    height: 720

    // The sidebar's width at every size the window takes.
    readonly property int sidebar: 72

    Component {
        id: toastsComp
        ShellToasts {
            width: testCase.width
            height: testCase.height
            contentArea: Qt.rect(testCase.sidebar, 0, width - testCase.sidebar, height)
        }
    }

    // The overlay (OverlayDialogs), for its wiring: what the backend reports
    // reaches ShellToasts, worded by the link dialog.
    property var backend: QtObject {
        signal linkFailed(string reason)
        property var linkInstall: testCase.linkService
        property var frame: QtObject {
            function sectionApp(section) { return "" }
        }
        function displayNameFor(name) { return name }
        function setOverlayActive(active) {}
    }

    // LinkInstallFlow, as the overlay uses it: what it shows, what it was asked.
    property var linkService: QtObject {
        property var state: ({ phase: "idle" })
        property var progress: ({})
        property var calls: []
        signal ended(var outcome)
        signal refused(string reason)
        function confirm(names) { calls.push("confirm " + names.join(",")) }
        function cancel() { calls.push("cancel") }
        function retry() { calls.push("retry") }
        function openApp(name) { calls.push("open " + name) }
        function showApplications() { calls.push("applications") }
    }

    function init() {
        testCase.linkService.calls = [];
        testCase.linkService.progress = {};
        testCase.linkService.state = { phase: "idle" };
        testCase.backend.linkInstall = testCase.linkService;
    }

    Component {
        id: overlayComp
        OverlayDialogs {
            width: testCase.width
            height: testCase.height
            contentArea: Qt.rect(testCase.sidebar, 0, width - testCase.sidebar, height)
        }
    }

    function test_a_switch_to_an_app_says_so() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showSwitched("Provider B", "test.echo", "Intent Requester", true);
        verify(toasts.switched.shown);
        compare(toasts.switched.title, "Switching to Provider B");
        compare(toasts.switched.message, "To answer test.echo for Intent Requester.");
    }

    // A core module has no screen to switch to: nothing on screen changes, so
    // the toast says where the request went rather than a switch that never
    // happens. Not "answered": the toast comes before any answer does.
    function test_a_provider_with_no_screen_is_said_to_be_sent_it() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showSwitched("Notary", "doc.sign", "Intent Requester", false);
        verify(toasts.switched.shown);
        compare(toasts.switched.title, "Sent to Notary");
        compare(toasts.switched.message, "To answer doc.sign for Intent Requester.");
    }

    // Names are shown as they are: a "%2" in one is not a placeholder.
    function test_a_name_reading_like_a_placeholder_stays_as_it_is() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showSwitched("Provider %2", "test.echo", "App %1", true);
        compare(toasts.switched.title, "Switching to Provider %2");
        compare(toasts.switched.message, "To answer test.echo for App %1.");
    }

    // Both sit in the same spot, and only one is clickable: the newest one
    // replaces the other, so a link error is never hidden under a switch.
    function test_a_link_failure_replaces_a_switch() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showSwitched("Provider B", "test.echo", "Intent Requester", true);
        toasts.showLinkFailed("No app can open this link.");
        verify(toasts.linkFailed.shown);
        verify(!toasts.switched.shown, "the switch toast is still up under the link error");
        compare(toasts.linkFailed.message, "No app can open this link.");
        // The clickable part is the link error's.
        verify(toasts.toastRect.x < toasts.linkFailed.x);
        verify(toasts.toastRect.x + toasts.toastRect.width > toasts.linkFailed.x + toasts.linkFailed.width);
        verify(toasts.toastRect.y < toasts.linkFailed.y);
    }

    function test_a_switch_replaces_a_link_failure() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showLinkFailed("No app can open this link.");
        toasts.showSwitched("Provider B", "test.echo", "Intent Requester", true);
        verify(toasts.switched.shown);
        verify(!toasts.linkFailed.shown, "the link error is still up under the switch toast");
    }

    function test_nothing_up_is_an_empty_rect() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        compare(toasts.toastRect.width, 0);
        toasts.showLinkFailed("No app can open this link.");
        toasts.linkFailed.hide();
        compare(toasts.toastRect.width, 0);
    }

    // How a link's installs ended once its dialog was hidden: the words are
    // the dialog's, the toast is one of these.
    function test_a_link_install_says_how_it_ended() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showLinkInstallEnded("Installed A", "", true);
        verify(toasts.linkInstallEnded.shown);
        compare(toasts.linkInstallEnded.title, "Installed A");
        compare(toasts.linkInstallEnded.severity, LogosNotice.Success);
        toasts.showLinkInstallEnded("Installed 1 of 2 apps from Example Apps",
                                    "Not installed: B. Applications says why.", false);
        compare(toasts.linkInstallEnded.severity, LogosNotice.Warning);
        compare(toasts.linkInstallEnded.message, "Not installed: B. Applications says why.");
        verify(toasts.toastRect.x < toasts.linkInstallEnded.x);
        verify(toasts.toastRect.width > toasts.linkInstallEnded.width);
    }

    // The design system's four seconds are for a line; which apps didn't
    // install takes longer to read, and there is nothing to go back to.
    function test_what_did_not_install_stays_up_long_enough_to_read() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showLinkInstallEnded("Installed A", "", true);
        compare(toasts.linkInstallEnded.duration, toasts.switched.duration);
        toasts.showLinkInstallEnded("Installed 1 of 4 apps from Example Apps",
                                    "Not installed: B, C, D. Applications says why.", false);
        verify(toasts.linkInstallEnded.duration >= 10000,
               toasts.linkInstallEnded.duration + " ms for a list of names");
    }

    function test_a_link_error_has_the_dialogs_words() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showLinkFailed("No app can open this link.");
        compare(toasts.linkFailed.title, "Couldn't open the link");
    }

    // Still one at a time, whichever comes last.
    function test_a_link_install_and_the_others_replace_each_other() {
        var toasts = createTemporaryObject(toastsComp, testCase);
        toasts.showSwitched("Provider B", "test.echo", "Intent Requester", true);
        toasts.showLinkInstallEnded("Installed A", "", true);
        verify(!toasts.switched.shown, "the switch toast is still up under the install toast");
        toasts.showLinkFailed("Basecamp can't use the repository address in that link.");
        verify(!toasts.linkInstallEnded.shown, "the install toast is still up under the link error");
        toasts.showLinkInstallEnded("Installed A", "", true);
        verify(!toasts.linkFailed.shown, "the link error is still up under the install toast");
        toasts.showSwitched("Provider B", "test.echo", "Intent Requester", true);
        verify(!toasts.linkInstallEnded.shown, "the install toast is still up under the switch toast");
    }

    // The overlay's own wiring. ShellCore shows the overlay over the apps only
    // for its toastRect, so a link toast outside ShellToasts was set but never
    // seen there, and the refusal one named a toast the overlay no longer has.
    function test_the_overlay_shows_link_toasts_through_the_shell_toasts() {
        var overlay = createTemporaryObject(overlayComp, testCase);
        verify(overlay);
        compare(overlay.toastRect.width, 0);

        testCase.linkService.ended({ ok: true, repository: "Example Apps", chosen: 1,
                                     installed: 1, only: "A", notInstalled: [] });
        var ended = findChild(overlay, "linkInstallToast");
        verify(ended && ended.shown, "no toast for how the link's installs ended");
        compare(ended.title, "Installed A");
        verify(overlay.toastRect.width > ended.width,
               "the install toast is outside the overlay's toastRect: ShellCore never shows it over the apps");

        testCase.linkService.refused("busy");
        var refused = findChild(overlay, "linkFailedToast");
        verify(refused && refused.shown, "no toast for a refused link");
        compare(refused.message,
                "Apps from another link are still installing. Open this link again when they're done.");
        verify(!ended.shown, "the install toast is still up under the refusal");
        verify(overlay.toastRect.width > refused.width);
    }

    // The link dialog's service: its state and progress in, each answer out.
    function test_the_overlay_wires_the_link_dialog_to_its_service() {
        var overlay = createTemporaryObject(overlayComp, testCase);
        var dlg = findChild(overlay, "linkInstallDialog");
        verify(dlg);
        compare(dlg.phase, "idle");
        testCase.linkService.state = { phase: "loading", repository: { host: "apps.example.org" } };
        compare(dlg.phase, "loading");
        tryVerify(function () { return dlg.opened; });
        testCase.linkService.progress = { hidden: false, items: [{ name: "a_ui", state: "installing" }] };
        compare(dlg.progress.items.length, 1);

        dlg.confirmed(["a_ui", "b_ui"]);
        dlg.retryRequested();
        dlg.openRequested("a_ui");
        dlg.applicationsRequested();
        dlg.dismissed();
        compare(testCase.linkService.calls,
                ["confirm a_ui,b_ui", "retry", "open a_ui", "applications", "cancel"]);
        testCase.linkService.state = { phase: "idle" };
        tryVerify(function () { return !dlg.visible; });
    }

    // A Basecamp without a package catalogue has no link installs.
    function test_the_overlay_without_a_link_service() {
        testCase.backend.linkInstall = null;
        var overlay = createTemporaryObject(overlayComp, testCase);
        verify(overlay);
        compare(findChild(overlay, "linkInstallDialog").phase, "idle");
        compare(overlay.anyDialogOpen, false);
    }

    function test_toasts_stay_in_the_content_area_data() {
        return [ { tag: "phone", width: 390 }, { tag: "tablet", width: 700 },
                 { tag: "desktop", width: 1280 } ];
    }

    // At phone width a toast across the whole window covered the bottom of the
    // sidebar, Settings with it, and took its taps for six seconds.
    function test_toasts_stay_in_the_content_area(data) {
        var toasts = createTemporaryObject(toastsComp, testCase, { width: data.width });
        toasts.showSwitched("Provider B", "test.echo", "Intent Requester", true);
        var shown = [toasts.switched];
        toasts.showLinkFailed("No app can open this link.");
        shown.push(toasts.linkFailed);
        toasts.showLinkInstallEnded("Installed 3 apps from Zaki Bazaar", "", true);
        shown.push(toasts.linkInstallEnded);
        for (var i = 0; i < shown.length; ++i) {
            var toast = shown[i];
            verify(toast.x >= testCase.sidebar,
                   toast.objectName + " starts at " + toast.x + ", over the sidebar");
            verify(toast.x + toast.width <= data.width, toast.objectName + " runs off the window");
            verify(toast.width > 0);
        }
        // The clickable part, the shadow's padding included, stays off it too.
        verify(toasts.toastRect.x >= testCase.sidebar,
               "the clickable part starts at " + toasts.toastRect.x);
    }
}

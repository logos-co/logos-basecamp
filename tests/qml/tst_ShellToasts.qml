import QtQuick
import QtTest

import "../../shell-common/Basecamp/Shell"

// The shell's toasts over the apps (#612): what an automatic answer says,
// that one toast is up at a time, and that they stay off the navigation.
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

import QtQuick

import Logos.Theme
import Logos.Controls

// The shell's toasts over the apps, in the overlay (OverlayDialogs): a link
// that could not be opened, and a request a remembered choice answered
// (#612). ShellCore shows only `toastRect` of the overlay while no dialog
// is up, so the rest of the window takes its own clicks.
//
// One at a time: they sit in the same spot, so the newest replaces the other
// rather than hiding it, and a link error is never left under a switch.
Item {
    id: root

    // The frame's content area, in this item's coordinates (ShellCore sets it):
    // the toasts sit at its bottom right, never over the frame's navigation.
    property rect contentArea: Qt.rect(0, 0, width, height)

    readonly property alias linkFailed: linkFailedToast
    readonly property alias switched: intentSwitchedToast

    // The toast up, padded for its shadow, or an empty rect.
    readonly property rect toastRect: {
        const toast = intentSwitchedToast.shown ? intentSwitchedToast
                    : linkFailedToast.shown ? linkFailedToast : null
        if (!toast) return Qt.rect(0, 0, 0, 0)
        const pad = Theme.spacing.medium
        return Qt.rect(toast.x - pad, toast.y - pad, toast.width + 2 * pad, toast.height + 2 * pad)
    }

    // A remembered choice routed a request without the chooser. A provider
    // with no screen (a core module) answers where nothing on screen changes,
    // so the toast says where the request went rather than a switch; not
    // "answered", which it hasn't yet.
    function showSwitched(providerLabel, intent, requesterLabel, providerShown) {
        linkFailedToast.hide()
        intentSwitchedToast.show(d.fill(providerShown ? qsTr("Switching to %1") : qsTr("Sent to %1"),
                                        [providerLabel]),
                                 d.fill(qsTr("To answer %1 for %2."), [intent, requesterLabel]))
    }

    function showLinkFailed(reason) {
        intentSwitchedToast.hide()
        linkFailedToast.show(undefined, reason)
    }

    QtObject {
        id: d
        // Bottom right of the content area, clear of the content's own
        // controls; its full width less the margins on a phone.
        readonly property real toastWidth: Math.max(0, Math.min(root.contentArea.width
                                                                 - Theme.spacing.large * 2, 400))
        function toastX(width) {
            return root.contentArea.x + root.contentArea.width - Theme.spacing.large - width
        }
        function toastY(height) {
            return root.contentArea.y + root.contentArea.height - Theme.spacing.large - height
        }

        // One pass, unlike chained arg(): a name that reads "%2" stays as it is.
        function fill(template, values) {
            return template.replace(/%([1-9])/g,
                                    (match, n) => n <= values.length ? values[n - 1] : match)
        }
    }

    LogosToast {
        id: linkFailedToast
        objectName: "linkFailedToast"
        x: d.toastX(width)
        y: d.toastY(height)
        width: d.toastWidth
        severity: LogosNotice.Error
        title: qsTr("Link could not be opened")
    }

    // Shown every time: an app switch without a click needs saying.
    LogosToast {
        id: intentSwitchedToast
        objectName: "intentSwitchedToast"
        x: d.toastX(width)
        y: d.toastY(height)
        width: d.toastWidth
        severity: LogosNotice.Info
        duration: 6000
    }
}

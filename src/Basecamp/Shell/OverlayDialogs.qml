import QtQuick
import QtQuick.Controls
import Logos.Theme
import Logos.Controls
import Basecamp.Backend 1.0

// Global non-interactive overlay layer hosted in a transparent top-level QQuickWidget
// (MainContainer::m_overlayWidget).
//
// [G1263, O15, presentation-profile.md §3]: ALL security/decision dialogs (install/upgrade
// gates, uninstall/unload cascades, intents chooser/install offer, grant approvals,
// `consent_prompt` secret prompts, and error notices) are rendered as window-modal C++
// Qt Widgets `QDialog`s (`app/dialogs/`) registered with `lcn_trusted_qt_host_v1()->trust_dialog`.
// This QML overlay holds ONLY non-interactive toasts (`linkFailedToast`, `otherVersionToast`) and tooltips (`sidebarTip`).
Item {
    id: root

    objectName: "overlayDialogs"

    property string sidebarTooltipText: ""
    property real   sidebarTooltipY:    0

    // MainContainer shows this layer while there is a toast or a tooltip, and lets only the toast take clicks.
    readonly property bool overlayActive: linkFailedToast.shown
    readonly property rect toastsRect: overlayActive
        ? Qt.rect(linkFailedToast.x, linkFailedToast.y, linkFailedToast.width, linkFailedToast.height)
        : Qt.rect(0, 0, 0, 0)

    LogosToast {
        id: linkFailedToast
        objectName: "linkFailedToast"
        parent: root
        anchors.horizontalCenter: root.horizontalCenter
        anchors.bottom: root.bottom
        anchors.bottomMargin: Theme.spacing.large
        width: Math.min(root.width - Theme.spacing.large * 2, 480)
        severity: LogosNotice.Error
        title: qsTr("Link could not be opened")
    }

    // This Basecamp was asked for, by the launcher of another one. The person has just started it, so they look here.
    LogosToast {
        id: otherVersionToast
        objectName: "otherVersionToast"
        parent: root
        anchors.horizontalCenter: root.horizontalCenter
        anchors.bottom: linkFailedToast.shown ? linkFailedToast.top : root.bottom
        anchors.bottomMargin: Theme.spacing.large
        width: Math.min(root.width - Theme.spacing.large * 2, 480)
        duration: 20000
        severity: LogosNotice.Info
        title: qsTr("Another version of Logos Basecamp was started")
    }

    LogosToolTip {
        id: sidebarTip
        parent: root
        text: root.sidebarTooltipText
        visible: text !== ""
        delay: 0
        placement: LogosToolTip.Right
        manualX: 68
        manualY: root.sidebarTooltipY - height / 2
    }

    Connections {
        target: backend
        ignoreUnknownSignals: true

        function onLinkFailed(reason) {
            linkFailedToast.show(undefined, reason);
        }

        function onOtherVersionStarted(version) {
            otherVersionToast.show(undefined, qsTr("Quit this one to use it: %1").arg(version));
        }
    }
}

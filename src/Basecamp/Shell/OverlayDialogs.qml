import QtQuick
import QtQuick.Controls
import Logos.Theme
import Logos.Controls
import Basecamp.Backend 1.0
import Basecamp.Common

// Global overlay layer hosted in a transparent top-level QQuickWidget
// (MainContainer::m_overlayWidget).
//
// [G1263, O15, presentation-profile.md §3]: ALL security/decision dialogs (install/upgrade
// gates, uninstall/unload cascades, intents chooser/install offer, grant approvals,
// `consent_prompt` secret prompts, and error notices) are rendered as window-modal C++
// Qt Widgets `QDialog`s (`app/dialogs/`) registered with `lcn_trusted_qt_host_v1()->trust_dialog`.
// This QML overlay holds ONLY toasts (`linkFailedToast`, `launcherToast`, `appReachToast`, `ownRulesToast`), which can be closed, and tooltips
// (`sidebarTip`). It asks for no decision.
Item {
    id: root

    objectName: "overlayDialogs"

    property string sidebarTooltipText: ""
    property real   sidebarTooltipY:    0

    // MainContainer shows this layer while there is a toast or a tooltip, and lets only the toasts take clicks.
    readonly property bool overlayActive: toasts.some(t => t.shown)
    readonly property var toasts: [linkFailedToast, launcherToast, appReachToast, ownRulesToast]
    readonly property rect toastsRect: {
        const shown = toasts.filter(t => t.shown);
        if (shown.length === 0) return Qt.rect(0, 0, 0, 0);
        const top = Math.min(...shown.map(t => t.y));
        return Qt.rect(shown[0].x, top, shown[0].width, Math.max(...shown.map(t => t.y + t.height)) - top);
    }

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

    // What a launcher has to say, just after the person started it.
    LogosToast {
        id: launcherToast
        objectName: "launcherToast"
        parent: root
        anchors.horizontalCenter: root.horizontalCenter
        anchors.bottom: linkFailedToast.shown ? linkFailedToast.top : root.bottom
        anchors.bottomMargin: Theme.spacing.large
        width: Math.min(root.width - Theme.spacing.large * 2, 480)
        duration: 20000
        severity: LogosNotice.Info
    }

    // What an app can no longer ask for after an update, or can again.
    LogosToast {
        id: appReachToast
        objectName: "appReachToast"
        parent: root
        anchors.horizontalCenter: root.horizontalCenter
        anchors.bottom: launcherToast.shown ? launcherToast.top : linkFailedToast.shown ? linkFailedToast.top : root.bottom
        anchors.bottomMargin: Theme.spacing.large
        width: Math.min(root.width - Theme.spacing.large * 2, 480)
        duration: 30000

        function line(news) {
            if (!news.gone)
                return news.kind === "shell" ? qsTr("%1 can ask you for confirmation again.").arg(news.app)
                                             : qsTr("%1 can send requests to other apps again.").arg(news.app);
            return news.kind === "shell"
                ? qsTr("%1 was made for an older Logos Basecamp. It can no longer ask you for confirmation. Update %1.").arg(news.app)
                : qsTr("%1 was made for an older Logos Basecamp. It can no longer send requests to other apps. Update %1.").arg(news.app);
        }
    }

    // What the person's own rules do that the person may not expect.
    LogosToast {
        id: ownRulesToast
        objectName: "ownRulesToast"
        parent: root
        anchors.horizontalCenter: root.horizontalCenter
        anchors.bottom: appReachToast.shown ? appReachToast.top
                                            : launcherToast.shown ? launcherToast.top : linkFailedToast.shown ? linkFailedToast.top : root.bottom
        anchors.bottomMargin: Theme.spacing.large
        width: Math.min(root.width - Theme.spacing.large * 2, 480)
        duration: 30000
        severity: LogosNotice.Warning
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

        function onAppReachChanged(lines) {
            const anyGone = lines.some(l => l.gone);
            appReachToast.severity = anyGone ? LogosNotice.Warning : LogosNotice.Info;
            appReachToast.title = anyGone ? qsTr("Some apps need an update") : qsTr("After the update");
            const shown = lines.slice(0, 4).map(l => appReachToast.line(l));
            if (lines.length > shown.length) shown.push(qsTr("And %1 more.").arg(lines.length - shown.length));
            appReachToast.show(undefined, shown.join("\n"));
        }

        function onOwnRulesTold(facts) {
            ownRulesToast.title = OwnRules.title(facts);
            ownRulesToast.show(undefined, OwnRules.lines(facts, 3).join("\n"));
        }

        function onAppRunsUncovered(app) {
            ownRulesToast.title = qsTr("One of your rules does not cover %1 yet").arg(app);
            ownRulesToast.show(undefined, qsTr("Basecamp did not start this version of it, but it runs. Your rule covers it after a restart of Basecamp."));
        }

        function onOtherVersionStarted(version) {
            launcherToast.title = qsTr("Another version of Logos Basecamp was started");
            launcherToast.show(undefined, qsTr("Quit this one to use it: %1").arg(version));
        }

        function onSessionRenewed(version, parts, leftOut) {
            // Without a renewed part it was no update: only something that the person set has gone.
            launcherToast.title = (parts > 0 ? qsTr("Updated to %1") : qsTr("Logos Basecamp %1")).arg(version);
            launcherToast.show(undefined, [
                parts > 1 ? qsTr("%1 built-in parts were renewed.").arg(parts) : parts === 1 ? qsTr("1 built-in part was renewed.") : "",
                leftOut > 0 ? qsTr("Something that you had set no longer holds: logs/launcher.log in the session's folder names it.") : ""
            ].filter(line => line !== "").join(" "));
        }
    }
}

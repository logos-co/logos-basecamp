import QtQuick
import QtQuick.Controls

import Basecamp.Settings
import Basecamp.Backend

Item {
    id: root

    // Section indices come from ShellSection (app/interfaces/ShellSections.h),
    // shared with ShellCore and the frames.
    readonly property int appManagerSection: ShellSection.AppManager
    readonly property int settingsSection:   ShellSection.Settings
    readonly property int packagesSection:   ShellSection.PackageManager
    // Settings' part of Basecamp's API, for the Settings page.
    readonly property var settings: backend.settings
    // Set by ShellCore when a safe start set the theme aside.
    property var themeSetAside: null
    // The frame's help for its layout (ShellFrame::layoutHelp), set by ShellCore.
    property url layoutHelp: ""

    Connections {
        target: backend
        // Capabilities the shell itself provides *that are pure navigation* —
        // no state, no IPC, answerable on the spot. Adding the next one of
        // those is one more `case`. Anything unrecognised must still be
        // answered, or the requester waits out the full deadline for a reply
        // never coming.
        //
        // NOT EVERY SHELL INTENT REACHES HERE. `basecamp.packages.confirm_*` is
        // intercepted in C++ before this signal is emitted — see
        // kPackageConfirmIntents in MainUIBackend.cpp. Those need the
        // cascade-unload, the dependent caches and a pending dispatch id, and
        // their dialogs live in OverlayDialogs rather than this layer. So the
        // `unavailable` default below is not the whole story: check that list
        // before concluding an intent is unhandled.
        function onShellIntentRequested(requestId, intent, params, requesterName) {
            switch (intent) {
            case "basecamp.repositories.manage":
                backend.setCurrentActiveSectionIndex(root.settingsSection)
                settingsPage.showRepositories()
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            case "basecamp.settings.open":
                backend.setCurrentActiveSectionIndex(root.settingsSection)
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            case "basecamp.apps.open":
                backend.setCurrentActiveSectionIndex(root.appManagerSection)
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            case "basecamp.packages.open":
                backend.setCurrentActiveSectionIndex(root.packagesSection)
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            }
            console.warn("ContentViews: unhandled shell intent", intent,
                         "from", requesterName)
            backend.respondToShellIntent(requestId, false, ({}), "unavailable")
        }
    }

    // Settings, which ShellCore makes for every shell and the frame places.
    // Applications and Package Manager are their own apps.
    SettingsPage {
        id: settingsPage
        anchors.fill: parent
        settings: root.settings
        // themeManager is set on this view only (ShellCore).
        themes: themeManager
        themeSetAside: root.themeSetAside
        layoutHelp: root.layoutHelp
    }
}


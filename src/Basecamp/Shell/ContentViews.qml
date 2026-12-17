import QtQuick
import QtQuick.Controls

import Basecamp.Settings
import Basecamp.Backend

Item {
    id: root

    // Section indices come from ShellSection (src/ShellSections.h), the single
    // source of truth shared with MainContainer's C++ switch and
    // SidebarPanel.qml's viewSections order.
    readonly property int sidebarAppManager: ShellSection.AppManager
    readonly property int sidebarSettings:   ShellSection.Settings
    readonly property int sidebarPackages:   ShellSection.PackageManager
    // Settings' part of Basecamp's API, for the Settings page.
    readonly property var settings: backend.settings
    // Set by MainContainer when a safe start set the theme aside.
    property var themeSetAside: null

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
                backend.setCurrentActiveSectionIndex(root.sidebarSettings)
                settingsPage.showRepositories()
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            case "basecamp.settings.open":
                backend.setCurrentActiveSectionIndex(root.sidebarSettings)
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            case "basecamp.apps.open":
                backend.setCurrentActiveSectionIndex(root.sidebarAppManager)
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            case "basecamp.packages.open":
                backend.setCurrentActiveSectionIndex(root.sidebarPackages)
                backend.respondToShellIntent(requestId, true, ({}), "")
                return
            }
            console.warn("ContentViews: unhandled shell intent", intent,
                         "from", requesterName)
            backend.respondToShellIntent(requestId, false, ({}), "unavailable")
        }
    }

    // Settings, the one content view left here. Apps (backend idx 0) is the
    // C++ WorkspaceArea, and Applications and Package Manager are their apps,
    // sandboxed QQuickWidgets in MainContainer's stack.
    SettingsPage {
        id: settingsPage
        anchors.fill: parent
        settings: root.settings
        // themeManager is set on this view only (MainContainer).
        themes: themeManager
        themeSetAside: root.themeSetAside
    }
}


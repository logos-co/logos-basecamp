import QtQuick
import QtQuick.Controls

import Basecamp.Settings

Item {
    id: root

    // Settings' part of Basecamp's API, for the Settings page.
    readonly property var settings: backend.settings
    // Set by ShellCore when a safe start set the theme aside.
    property var themeSetAside: null
    // The frame's help for its layout (ShellFrame::layoutHelp), set by ShellCore.
    property url layoutHelp: ""

    // The shell's navigation intents, answered once shown.
    NavigationIntents {
        onRepositoriesAsked: settingsPage.showRepositories()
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


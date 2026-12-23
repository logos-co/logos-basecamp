import QtCore
import QtQuick

import Logos.Theme

// Settings, wired to Settings' part of Basecamp's API (`settings`: SettingsService,
// the contract basecamp.api.settings.v1) and to the theme manager. Each shell
// places one and hands it both. Only this file holds them: the views below take
// data, emit requests and are answered through their show/report functions.
// Nothing in Basecamp.Settings reads the shell or the global `backend`
// (tests/settings_boundary_test.cpp).
Item {
    id: root

    // backend.settings in Basecamp; a test gives its own.
    required property var settings
    // Logos::ThemeManager: check, install, select, preview, remove and
    // setDensity, and the current theme's picture.
    property var themes: null
    // The theme a safe start set aside, shown as Dark this time:
    // { id, reason: "asked" | "unfinished" }, or null.
    property var themeSetAside: null
    // Help for the shell's layout, under Appearance; empty for none.
    property url layoutHelp: ""

    // Where the shell's intents land.
    function showRepositories() { view.showRepositories() }

    // The added themes used before (Appearance): Basecamp's to remember, not
    // the theme manager's. In the user directory, as the theme choice is, so
    // another (--user-dir) has its own. JSON, as QSettings reads a one-item
    // list back as a string.
    Settings {
        id: appearanceStore
        objectName: "settingsPage.appearanceStore"
        location: root.settings && root.settings.userDirectory
                  ? d.fileUrl(root.settings.userDirectory + "/appearance.ini") : ""
        property string usedThemes: "[]"
    }
    QtObject {
        id: d
        // A local path as a file: URL, every character kept ('#', '%').
        function fileUrl(path) {
            const parts = path.replace(/\\/g, "/").split("/").map(encodeURIComponent)
            return "file://" + (parts[0] === "" ? "" : "/") + parts.join("/")
        }
        readonly property var usedThemes: {
            try {
                const list = JSON.parse(appearanceStore.usedThemes)
                return Array.isArray(list) ? list.filter(id => typeof id === "string") : []
            } catch (e) {
                return []
            }
        }
        function setUsed(themeId, used) {
            const list = usedThemes.filter(id => id !== themeId)
            if (used)
                list.push(themeId)
            appearanceStore.usedThemes = JSON.stringify(list)
        }
        // An added theme saved has been used, one kept before Basecamp asked
        // to try themes too: picked again later, it switches at once.
        function markSaved() {
            const id = root.themes ? root.themes.saved : ""
            const info = Theme.themeInfo[id]
            if (info && !info.builtin && usedThemes.indexOf(id) < 0)
                setUsed(id, true)
        }
    }

    Connections {
        target: root.themes
        function onSavedChanged() { d.markSaved() }
        function onChecked(file, result) { view.showThemeCheckResult(file, result) }
    }
    Component.onCompleted: d.markSaved()

    // Each answer is read after an event that carries nothing.
    Connections {
        target: root.settings
        function onDownloadSourceAnswered() {
            view.reportRepositoryResult("setDownloadSource", "",
                                        root.settings.downloadSourceAccepted,
                                        root.settings.downloadSourceError)
        }
        function onRepositoryAnswered() {
            view.reportRepositoryResult(root.settings.repositoryOperation,
                                        root.settings.repositoryUrl,
                                        root.settings.repositoryAccepted,
                                        root.settings.repositoryError)
        }
        function onTrustedPublisherChangeFailed() {
            view.reportPublisherFailure(root.settings.trustedPublisherChangeError)
        }
    }

    SettingsView {
        id: view
        objectName: "settingsPage.view"
        anchors.fill: parent

        repositories:          root.settings.repositories
        repositoriesLoading:   root.settings.repositoriesLoading
        downloadSource:        root.settings.downloadSource
        uiModulesModel:        root.settings.apps
        coreModulesModel:      root.settings.modules
        protectedModules:      root.settings.protectedModules
        modulesLoading:        root.settings.loading
        repositoriesAvailable: root.settings.repositoryManagement
        trustedPublishers:     root.settings.trustedPublishers
        buildVersion:          root.settings.buildVersion
        portableBuild:         root.settings.portableBuild
        devPortableBuild:      root.settings.devPortableBuild
        reservesCatalogNames:  root.settings.reservesCatalogNames
        buildCommits:          root.settings.buildCommits
        userDirectory:         root.settings.userDirectory
        densityChoice:         root.themes ? root.themes.densityChoice : ""
        defaultDensity:        root.themes ? root.themes.defaultDensity : "comfortable"
        themeSetAside:         root.themeSetAside
        layoutHelp:            root.layoutHelp
        savedTheme:            root.themes ? root.themes.saved : "dark"
        picture:               root.themes ? root.themes.picture : ""
        intentChoices:         root.settings.intentChoices
        intentChoicesSaveFailed: root.settings.intentChoicesSaveFailed

        onOpenUserDirectoryRequested: if (!root.settings.openUserDirectory())
                                          view.reportOpenUserDirectoryFailed()

        onRepositoryRefreshRequested: root.settings.refreshCatalogs()
        onRepositoryAddRequested:     url => root.settings.addRepository(url)
        onRepositoryRemoveRequested:  url => root.settings.removeRepository(url)
        onRepositoryEnabledRequested: (url, enabled) => root.settings.setRepositoryEnabled(url, enabled)
        onDownloadSourceRequested:    source => root.settings.setDownloadSource(source)
        onRepositoriesBecameVisible: {
            Qt.callLater(root.settings.refreshRepositories)
            Qt.callLater(root.settings.refreshDownloadSource)
        }

        onTrustedPublisherRemoveRequested:   keyName => root.settings.removeTrustedPublisher(keyName)
        onTrustedPublishersRefreshRequested: Qt.callLater(root.settings.refreshTrustedPublishers)
        onAppsFromPublisherRequested: did =>
            view.showAppsFromPublisher(did, root.settings.installedFromPublisher(did))

        // The list follows: Basecamp says intentChoicesChanged.
        onIntentChoiceRevokeRequested: (intent, requester) => root.settings.revokeIntentChoice(intent, requester)
        onAllIntentChoicesRevokeRequested: root.settings.revokeAllIntentChoices()

        // Apps Inspector (UI plugins). View-only — uninstall lives in PMUI.
        onAppsRefreshRequested:       root.settings.refreshApps()
        onAppLoadRequested:           name => root.settings.loadApp(name)
        onAppUnloadRequested:         name => root.settings.unloadApp(name)
        onAppsInspectorBecameVisible: Qt.callLater(root.settings.refreshApps)

        // Installing doesn't switch: the view offers to try it first. Read
        // off the GUI thread; install() then writes what was read.
        onThemeCheckRequested: file => {
            if (root.themes) root.themes.startCheck(file)
        }
        onThemeInstallRequested: (file, replacing) => {
            if (root.themes) view.showThemeInstallResult(root.themes.install(file, replacing))
        }
        onThemeSelectRequested:  themeId => { if (root.themes) root.themes.select(themeId) }
        onThemePreviewRequested: themeId => { if (root.themes) root.themes.preview(themeId) }
        onThemeRemoveRequested: themeId => {
            if (root.themes) view.showThemeRemoveResult(root.themes.remove(themeId))
        }
        usedThemes: d.usedThemes
        onThemeUsedRequested: (themeId, used) => d.setUsed(themeId, used)
        onDensityRequested: density => { if (root.themes) root.themes.setDensity(density) }

        // Module Inspector (core modules). View-only — uninstall lives in PMUI.
        onModulesRefreshRequested:      root.settings.refreshModules()
        onModuleLoadRequested:          name => root.settings.loadModule(name)
        onModuleUnloadRequested:        name => root.settings.unloadModule(name)
        onModuleInspectorBecameVisible: Qt.callLater(root.settings.refreshModules)
        onModuleInterfaceRequested: name =>
            view.showModuleInterface(name, root.settings.moduleMethods(name), root.settings.moduleEvents(name))
        onModuleCallRequested: (name, method, parametersJson, argsJson) =>
            view.showModuleCallResult(name, root.settings.callModuleMethod(name, method, parametersJson, argsJson))
    }
}

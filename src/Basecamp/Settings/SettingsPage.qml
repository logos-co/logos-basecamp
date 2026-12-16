import QtQuick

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
    // Logos::ThemeManager: install, select, remove and setDensity.
    property var themes: null

    // Where the shell's intents land.
    function showRepositories() { view.showRepositories() }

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
        // ?? for a theme manager older than the density choice.
        densityChoice:         root.themes ? root.themes.densityChoice ?? "" : ""
        defaultDensity:        root.themes ? root.themes.defaultDensity ?? "comfortable" : "comfortable"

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

        // Apps Inspector (UI plugins). View-only — uninstall lives in PMUI.
        onAppsRefreshRequested:       root.settings.refreshApps()
        onAppLoadRequested:           name => root.settings.loadApp(name)
        onAppUnloadRequested:         name => root.settings.unloadApp(name)
        onAppsInspectorBecameVisible: Qt.callLater(root.settings.refreshApps)

        onThemeInstallRequested: file => {
            if (!root.themes) return
            const result = root.themes.install(file)
            if (result.ok)
                root.themes.select(result.id)
            view.showThemeInstallResult(result)
        }
        onThemeSelectRequested: themeId => { if (root.themes) root.themes.select(themeId) }
        onThemeRemoveRequested: themeId => {
            if (root.themes) view.showThemeRemoveResult(root.themes.remove(themeId))
        }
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

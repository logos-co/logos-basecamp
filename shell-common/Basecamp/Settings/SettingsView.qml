import QtQuick
import QtQuick.Controls
import QtQuick.Layouts

import Logos.Controls
import Logos.Layouts
import Logos.Theme

// The page: the theme's background, gradient and picture (`picture`, from
// SettingsPage).
LogosSurface {
    id: root

    property var    repositories:        []
    property bool   repositoriesLoading: false
    property string downloadSource:      ""
    // Real Qt models (ModuleInstanceModel), backend.settings' apps and modules.
    property var    uiModulesModel:      null
    property var    coreModulesModel:    null
    property var    protectedModules:    []
    property bool   modulesLoading:      false
    // False where the host manages no package repositories.
    property bool   repositoriesAvailable: true
    property var    trustedPublishers:   []
    // The build, for the Dashboard.
    property string buildVersion:        ""
    property bool   portableBuild:       false
    property bool   devPortableBuild:    false
    property bool   reservesCatalogNames: true
    property var    buildCommits:        []
    property string userDirectory:       ""
    // The theme manager's density choice ("" for Automatic) and its default.
    property string densityChoice:       ""
    property string defaultDensity:      "comfortable"
    // The theme a safe start set aside: { id, reason }, or null.
    property var    themeSetAside:       null
    // Help for the shell's layout, or empty (AppearanceView).
    property url    layoutHelp:          ""
    // The theme kept, whatever is being tried.
    property string savedTheme:          "dark"
    // Added themes used before, which switch at once (AppearanceView).
    property var    usedThemes:          []
    // What the intent chooser was told to remember (IntentsView).
    property var    intentChoices:       []
    // The last change to them didn't reach the profile.
    property bool   intentChoicesSaveFailed: false

    signal repositoryRefreshRequested()
    signal repositoryAddRequested(string url)
    signal repositoryRemoveRequested(string url)
    signal repositoryEnabledRequested(string url, bool enabled)
    signal downloadSourceRequested(string source)
    signal repositoriesBecameVisible()
    signal openUserDirectoryRequested()

    signal trustedPublisherRemoveRequested(string keyName)
    signal trustedPublishersRefreshRequested()
    // Answered by showAppsFromPublisher().
    signal appsFromPublisherRequested(string did)

    signal appsRefreshRequested()
    signal appLoadRequested(string name)
    signal appUnloadRequested(string name)
    signal appsInspectorBecameVisible()

    signal modulesRefreshRequested()
    signal moduleLoadRequested(string name)
    signal moduleUnloadRequested(string name)
    signal moduleInspectorBecameVisible()
    // Answered by showModuleInterface() and showModuleCallResult().
    signal moduleInterfaceRequested(string name)
    signal moduleCallRequested(string name, string method, string parametersJson, string argsJson)

    signal themeCheckRequested(url file)
    signal themeInstallRequested(url file, string replacing)
    signal themeSelectRequested(string themeId)
    signal themePreviewRequested(string themeId)
    signal themeRemoveRequested(string themeId)
    signal themeUsedRequested(string themeId, bool used)
    signal densityRequested(string density)

    signal intentChoiceRevokeRequested(string intent, string requester)
    signal allIntentChoicesRevokeRequested()

    function reportRepositoryResult(operation, url, success, error) {
        repositoriesView.reportOperationResult(operation, url, success, error)
    }

    function showThemeCheckResult(file, result) { appearanceView.showCheckResult(file, result) }
    function showThemeInstallResult(result) { appearanceView.showInstallResult(result) }
    function showThemeRemoveResult(result)  { appearanceView.showRemoveResult(result) }
    function reportOpenUserDirectoryFailed() { dashboardView.reportOpenUserDirectoryFailed() }
    function reportPublisherFailure(message) {
        trustedPublishersView.reportFailure(message)
    }
    function showAppsFromPublisher(did, apps) { trustedPublishersView.showAppsFromPublisher(did, apps) }
    function showModuleInterface(name, methodsJson, eventsJson) {
        moduleInspector.showModuleInterface(name, methodsJson, eventsJson)
    }
    function showModuleCallResult(name, text) { moduleInspector.showModuleCallResult(name, text) }

    function showRepositories() { if (root.repositoriesAvailable) settingsSections.currentIndex = d.sectionRepositories }

    QtObject {
        id: d

        // Sub-views in the right pane. Order maps 1:1 to the StackLayout below.
        readonly property int sectionDashboard:       0
        readonly property int sectionAppsInspector:   1
        readonly property int sectionModuleInspector: 2
        readonly property int sectionAppearance:      3
        readonly property int sectionIntents:         4
        readonly property int sectionRepositories:    5

        readonly property var sections: [
            { title: qsTr("Dashboard") },
            { title: qsTr("Apps Inspector") },
            { title: qsTr("Module Inspector") },
            { title: qsTr("Appearance") },
            { title: qsTr("Intents") },
            { title: qsTr("Package Repositories") },
            { title: qsTr("Trusted Publishers") }
        ].slice(0, root.repositoriesAvailable ? 7 : 5)   // Repositories and Trusted Publishers must stay last

        readonly property int selectedIndex: settingsSections.currentIndex

        // The open inspector, whose levels (a row's detail on a phone, a
        // module's Interface) Settings' one back row goes up through.
        readonly property Item openInspector: selectedIndex === sectionAppsInspector ? appsInspector
                                            : selectedIndex === sectionModuleInspector ? moduleInspector
                                            : null

        // The inspectors' table, not over a level of theirs.
        readonly property bool searchable: !!openInspector && !openInspector.canGoBack
    }

    slot: "background"
    color: Theme.palette.background

    LogosSections {
        id: settingsSections

        anchors.fill: parent
        title: qsTr("Settings")
        subtitle: qsTr("Manage modules, apps and dashboards.")
        listTitle: qsTr("Sections")
        sections: d.sections
        canGoBack: !!d.openInspector && d.openInspector.canGoBack
        backTitle: d.openInspector ? d.openInspector.backTitle : ""
        onBackRequested: d.openInspector.goBack()
        backRowItem.objectName: "settings.back"
        sectionBackRowItem.objectName: "settings.sectionBack"
        searchEnabled: d.searchable
        searchPlaceholder: d.selectedIndex === d.sectionAppsInspector
                           ? qsTr("Search apps…")
                           : qsTr("Search modules…")
        searchShortcutHint: searchShortcut.nativeText
        searchWidth: 605
        searchItem.objectName: "settings.searchField"
        onCurrentIndexChanged: closeSearch()

        Shortcut {
            id: searchShortcut
            objectName: "settings.searchShortcut"
            sequence: "Ctrl+K"
            context: Qt.WindowShortcut
            enabled: root.visible && d.searchable
            onActivated: settingsSections.openSearch()
        }

        StackLayout {
            anchors.fill: parent
            currentIndex: d.selectedIndex

            // 0 — Dashboard.
            DashboardView {
                id: dashboardView
                buildVersion:  root.buildVersion
                portableBuild: root.portableBuild
                devPortableBuild: root.devPortableBuild
                reservesCatalogNames: root.reservesCatalogNames
                buildCommits:  root.buildCommits
                userDirectory: root.userDirectory

                onOpenUserDirectoryRequested: root.openUserDirectoryRequested()
            }

            // 1 — Apps Inspector (UI plugins).
            AppsInspectorView {
                id: appsInspector
                sourceModel: root.uiModulesModel
                loading:     root.modulesLoading
                searchText:  settingsSections.searchText

                onReloadRequested: root.appsRefreshRequested()
                onLoadRequested:   name => root.appLoadRequested(name)
                onUnloadRequested: name => root.appUnloadRequested(name)
                onVisibleChanged:  if (visible) root.appsInspectorBecameVisible()
            }

            // 2 — Module Inspector (core modules).
            ModuleInspectorView {
                id: moduleInspector
                sourceModel: root.coreModulesModel
                protectedModules: root.protectedModules
                loading:     root.modulesLoading
                searchText:  settingsSections.searchText

                onReloadRequested: root.modulesRefreshRequested()
                onLoadRequested:   name => root.moduleLoadRequested(name)
                onUnloadRequested: name => root.moduleUnloadRequested(name)
                onVisibleChanged:  if (visible) root.moduleInspectorBecameVisible()
                onModuleInterfaceRequested: name => root.moduleInterfaceRequested(name)
                onModuleCallRequested: (name, method, parametersJson, argsJson) =>
                    root.moduleCallRequested(name, method, parametersJson, argsJson)
            }

            // 3 — Appearance (themes).
            AppearanceView {
                id: appearanceView
                objectName: "settingsView.appearance"
                setAside: root.themeSetAside
                layoutHelp: root.layoutHelp
                savedTheme: root.savedTheme
                usedThemes: root.usedThemes
                onCheckRequested:   file => root.themeCheckRequested(file)
                onInstallRequested: (file, replacing) => root.themeInstallRequested(file, replacing)
                onSelectRequested:  themeId => root.themeSelectRequested(themeId)
                onPreviewRequested: themeId => root.themePreviewRequested(themeId)
                onRemoveRequested:  themeId => root.themeRemoveRequested(themeId)
                onUsedRequested:    (themeId, used) => root.themeUsedRequested(themeId, used)
                densityChoice: root.densityChoice
                defaultDensity: root.defaultDensity
                onDensityRequested: density => root.densityRequested(density)
            }

            // 4 — Intents: the chooser's remembered choices.
            IntentsView {
                choices: root.intentChoices || []
                saveFailed: root.intentChoicesSaveFailed
                onRevokeRequested: (intent, requester) => root.intentChoiceRevokeRequested(intent, requester)
                onRevokeAllRequested: root.allIntentChoicesRevokeRequested()
            }

            // 5 — Package Repositories.
            RepositoriesView {
                id: repositoriesView

                repositories:   root.repositories
                loading:        root.repositoriesLoading
                downloadSource: root.downloadSource

                onRefreshRequested:    root.repositoryRefreshRequested()
                onAddRequested:        url => root.repositoryAddRequested(url)
                onRemoveRequested:     url => root.repositoryRemoveRequested(url)
                onSetEnabledRequested: (url, enabled) =>
                                           root.repositoryEnabledRequested(url, enabled)
                onDownloadSourceRequested: source => root.downloadSourceRequested(source)
                onVisibleChanged:      if (visible)
                                           root.repositoriesBecameVisible()
            }

            // 6 — Trusted Publishers.
            TrustedPublishersView {
                id: trustedPublishersView
                publishers:    root.trustedPublishers || []

                onRemoveRequested:  keyName => root.trustedPublisherRemoveRequested(keyName)
                onAppsFromPublisherRequested: did => root.appsFromPublisherRequested(did)
                onVisibleChanged:   if (visible) root.trustedPublishersRefreshRequested()
            }
        }
    }
}

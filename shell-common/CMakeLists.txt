# ─────────────────────────────────────────────────────────────────────────────
# shell-common — what every shell shares, as a static library each shell's
# plugin links (add_subdirectory from the shell's own CMakeLists.txt, as
# shells/legacy/ does): the shell core (ShellCore: dialogs, onboarding, the
# offline notice, a stopped app's panel, the theme, shortcuts, Settings), the
# frame interface a shell implements (ShellFrame, over FrameClient), and
# Basecamp's shared QML modules (Settings, Home, the dialogs, icons).
#
# Links Qt and the design system and NOTHING ELSE from this workspace: no logos
# runtime, no logos-qt-host, no liblogos, no generated module wrappers.
# nix/symbol-gate.nix enforces this, failing if a runtime type is defined in
# more than one image loaded into the app's process.
#
# The host is reached only through IShellHost, and the only host headers on the
# include path are the contract ones in app/interfaces/, so including
# MainUIBackend.h or logos_api.h from here does not compile. Nothing here names
# a shell (tests/shell_core_boundary_test.cpp).
# ─────────────────────────────────────────────────────────────────────────────

set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 REQUIRED)

# The design system ships Logos.Theme / .Icons / .Controls as STATIC
# qt_add_qml_module targets behind the Logos::DesignSystem umbrella.
find_package(LogosDesignSystem CONFIG REQUIRED)

# The ONLY host directory a shell may see. Widening this to app/ would put
# MainUIBackend.h, logos_api.h and token_manager.h one #include away.
set(BASECAMP_INTERFACES ${CMAKE_CURRENT_SOURCE_DIR}/../app/interfaces)

# Global, not per-target: each qt_add_qml_module below creates its OWN target,
# which does not inherit shell_common's include directories — without this
# basecamp_backend_qml fails to find BasecampModelRoles.h.
include_directories(${BASECAMP_INTERFACES})

add_library(shell_common STATIC
    ShellCore.h
    ShellCore.cpp
    FrameClient.h
    FrameClient.cpp
    ShellFrame.h
    ShellFrame.cpp
    ShellViews.h
    ShortcutBridge.h
    ShortcutBridge.cpp
    ShellDevQml.h
    ShellDevQml.cpp
    OverlayTooltip.h
    ShellPicture.h
    ShellPicture.cpp
    ThemeColours.h
    ViewPlacement.h
    ${BASECAMP_INTERFACES}/IShellHost.h
    ${BASECAMP_INTERFACES}/IShellView.h
    ${BASECAMP_INTERFACES}/BasecampModelRoles.h
)
# Linked into a shell's SHARED plugin.
set_target_properties(shell_common PROPERTIES POSITION_INDEPENDENT_CODE ON)

# ── QML modules ─────────────────────────────────────────────────────────────
# QML_FILES/RESOURCES resolve against CMAKE_CURRENT_SOURCE_DIR, and a `../`
# prefix changes where each file lands in the resource tree — so Basecamp/ must
# stay beside this file.
set_source_files_properties(Basecamp/Icons/BasecampIcons.qml
    PROPERTIES QT_QML_SINGLETON_TYPE TRUE)

qt_add_qml_module(basecamp_backend_qml
    URI Basecamp.Backend
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Backend
    SOURCES
        ../app/interfaces/ShellSections.h
        ../app/interfaces/InstallEnums.h
        InstallEnums.cpp
        ModulesFilterProxy.h
        ModulesFilterProxy.cpp
)

qt_add_qml_module(basecamp_common_qml
    URI Basecamp.Common
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Common
    QML_FILES
        Basecamp/Common/LoadingOverlay.qml
        Basecamp/Common/EmptyView.qml
        Basecamp/Common/InstallTrustNotice.qml
        Basecamp/Common/OutsideDependencyNotice.qml
        Basecamp/Common/InstallTrustLine.qml
        Basecamp/Common/InstallTrustMark.qml
        Basecamp/Common/PackageChangeRow.qml
)

# The words and rules both installer apps share, from basecamp-installer-common:
# a copy the flake's shared-installer-words check holds to the pinned revision
# (scripts/sync-installer-common.sh refreshes it).
qt_add_qml_module(basecamp_installer_qml
    URI Basecamp.Installer
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Installer
    QML_FILES
        Basecamp/Installer/Availability.js
        Basecamp/Installer/Downloads.js
        Basecamp/Installer/Stages.js
        Basecamp/Installer/Trust.js
        Basecamp/Installer/Types.js
)

qt_add_qml_module(basecamp_settings_qml
    URI Basecamp.Settings
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Settings
    QML_FILES
        Basecamp/Settings/SettingsPage.qml
        Basecamp/Settings/SettingsView.qml
        Basecamp/Settings/DashboardView.qml
        Basecamp/Settings/AppsInspectorView.qml
        Basecamp/Settings/ModuleInspectorView.qml
        Basecamp/Settings/ModuleDetail.qml
        Basecamp/Settings/InspectorPanelHeader.qml
        Basecamp/Settings/ModuleStatusBadge.qml
        Basecamp/Settings/ModuleRowActions.qml
        Basecamp/Settings/ModuleRowMenu.qml
        Basecamp/Settings/PluginInterfaceView.qml
        Basecamp/Settings/RepositoriesView.qml
        Basecamp/Settings/AppearanceView.qml
        Basecamp/Settings/ThemeListDelegate.qml
        Basecamp/Settings/ThemeTrialDialog.qml
        Basecamp/Settings/ReplaceThemeDialog.qml
        Basecamp/Settings/RemoveThemeDialog.qml
        Basecamp/Settings/TrustedPublishersView.qml
)

# Home's page and its tiles, on Home's part of Basecamp's API (HomeService),
# which a shell hands it: tests/home_boundary_test.cpp keeps it apart from
# the shell.
qt_add_qml_module(basecamp_home_qml
    URI Basecamp.Home
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Home
    QML_FILES
        Basecamp/Home/WelcomePage.qml
        Basecamp/Home/AppGridDelegate.qml
)

# The core's QML: what every shell shows the same way.
qt_add_qml_module(basecamp_shell_qml
    URI Basecamp.Shell
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Shell
    QML_FILES
        Basecamp/Shell/ContentViews.qml
        Basecamp/Shell/NavigationIntents.qml
        Basecamp/Shell/OverlayDialogs.qml
        Basecamp/Shell/ConfirmationDialog.qml
        Basecamp/Shell/IntentDialog.qml
        Basecamp/Shell/IntentChooserDialog.qml
        Basecamp/Shell/IntentInstallDialog.qml
        Basecamp/Shell/LinkInstallAddressRow.qml
        Basecamp/Shell/LinkInstallAppPage.qml
        Basecamp/Shell/LinkInstallAppRow.qml
        Basecamp/Shell/LinkInstallBackRow.qml
        Basecamp/Shell/LinkInstallDialog.qml
        Basecamp/Shell/LinkInstallResultCard.qml
        Basecamp/Shell/LinkInstallSourcePage.qml
        Basecamp/Shell/LinkInstallWords.js
        Basecamp/Shell/UninstallDialog.qml
        Basecamp/Shell/OnboardingShell.qml
        Basecamp/Shell/OfflineToast.qml
        Basecamp/Shell/ShellToasts.qml
        Basecamp/Shell/OnboardingView.qml
        Basecamp/Shell/OnboardingWelcome.qml
        Basecamp/Shell/OnboardingChoiceCard.qml
        Basecamp/Shell/OnboardingDownloadsStep.qml
        Basecamp/Shell/OnboardingStorageStep.qml
        Basecamp/Shell/OnboardingStepPage.qml
        Basecamp/Shell/AppStoppedPanel.qml
        Basecamp/Shell/PackageRowDelegate.qml
)

qt_add_qml_module(basecamp_icons_qml
    URI Basecamp.Icons
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Icons
    QML_FILES
        Basecamp/Icons/BasecampIcons.qml
    RESOURCES
        Basecamp/Icons/logos-lambda.svg
        Basecamp/Icons/tent.png
)

target_include_directories(shell_common PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${BASECAMP_INTERFACES}
)

# PUBLIC, so a shell's plugin links them by linking shell_common. The
# WHOLE_ARCHIVE entries must not be trimmed: a STATIC qt_add_qml_module
# registers its types from a static initializer inside the *_qmlplugin archive,
# so dropping one lets the linker collect it — no build error, blank pane.
target_link_libraries(shell_common
    PUBLIC
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Quick
        Qt6::Qml
        Qt6::QuickWidgets
        Qt6::QuickControls2
        Logos::DesignSystem
        basecamp_backend_qml
        basecamp_common_qml
        basecamp_installer_qml
        basecamp_settings_qml
        basecamp_home_qml
        basecamp_shell_qml
        basecamp_icons_qml
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_backend_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_common_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_installer_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_settings_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_home_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_shell_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_icons_qmlplugin>
)

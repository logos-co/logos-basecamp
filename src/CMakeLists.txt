cmake_minimum_required(VERSION 3.21)

project(main_ui LANGUAGES CXX)

# ─────────────────────────────────────────────────────────────────────────────
# main_ui — Basecamp's UI shell, as a Qt plugin.
#
# Links Qt and NOTHING ELSE from this workspace: no logos runtime, no
# logos-qt-host, no liblogos, no generated module wrappers. nix/symbol-gate.nix
# enforces this, failing if a runtime type is defined in more than one image
# loaded into the app's process.
#
# The host is reached only through IShellHost, and the only host headers on the
# include path are the contract ones in app/interfaces/ — IShellHost.h,
# IShellView.h, InstallEnums.h, BasecampModelRoles.h — so including
# MainUIBackend.h or logos_api.h from here does not compile.
# ─────────────────────────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 REQUIRED)
qt_standard_project_setup(REQUIRES 6.5)

# The design system ships Logos.Theme / .Icons / .Controls as STATIC
# qt_add_qml_module targets behind the Logos::DesignSystem umbrella.
# [B2-C2] When loaded into `lcn-qt-host` (which already links `Logos::DesignSystem`
# with `WHOLE_ARCHIVE` and `ENABLE_EXPORTS ON`), set `-DBASECAMP_LINK_DESIGN_SYSTEM=OFF`
# so only one image of `Logos::DesignSystem` exists in the process!
option(BASECAMP_LINK_DESIGN_SYSTEM "Link Logos::DesignSystem statically into main_ui" ON)
find_package(LogosDesignSystem CONFIG REQUIRED)
# [G1162] The six-module refusal on the shell's own engines (A4): logos-qt-host's header-only target, no
# code of the library's in this plugin (it is loaded into LogosBasecamp, which links the library).
find_package(LcnQtGuard CONFIG REQUIRED)

# The ONLY host directory this target may see. Widening this to app/ would put
# MainUIBackend.h, logos_api.h and token_manager.h one #include away.
set(BASECAMP_INTERFACES ${CMAKE_CURRENT_SOURCE_DIR}/../app/interfaces)

# Global, not per-target: each qt_add_qml_module below creates its OWN target,
# which does not inherit main_ui's include directories — without this
# basecamp_backend_qml fails to find BasecampModelRoles.h.
include_directories(${BASECAMP_INTERFACES})

set(SOURCES
    MainShellView.h
    MainShellView.cpp
    MainContainer.h
    MainContainer.cpp
    WorkspaceArea.h
    WorkspaceArea.cpp
    ShortcutBridge.h
    ShortcutBridge.cpp
    WindowParts.h
    WindowParts.cpp
    ShellDevQml.h
    ShellDevQml.cpp
    ThemeColours.h
    ${BASECAMP_INTERFACES}/IShellHost.h
    ${BASECAMP_INTERFACES}/IShellView.h
    ${BASECAMP_INTERFACES}/BasecampModelRoles.h
)

# SHARED, not MODULE: QPluginLoader is happy with either, and with the
# PREFIX/SUFFIX block below SHARED produces exactly the artefact names
# app/window.cpp and the bundler look for.
add_library(main_ui SHARED ${SOURCES})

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
        AppsFilterProxy.h
        AppsFilterProxy.cpp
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
        Basecamp/Common/OwnRules.js
)

qt_add_qml_module(basecamp_sidebar_qml
    URI Basecamp.Sidebar
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Sidebar
    QML_FILES
        Basecamp/Sidebar/SidebarPanel.qml
        Basecamp/Sidebar/SidebarIconButton.qml
        Basecamp/Sidebar/SidebarCircleButton.qml
        Basecamp/Sidebar/SidebarAppDelegate.qml
        Basecamp/Sidebar/BrokenAppMarker.qml
        Basecamp/Sidebar/WaitingMark.qml
        Basecamp/Sidebar/KeyboardMark.qml
        Basecamp/Sidebar/BuildLabel.qml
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
        Basecamp/Settings/PermissionsView.qml
        Basecamp/Settings/NodeConnectionView.qml
        Basecamp/Settings/TrustedPublishersView.qml
)

qt_add_qml_module(basecamp_shell_qml
    URI Basecamp.Shell
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Shell
    QML_FILES
        Basecamp/Shell/ContentViews.qml
        Basecamp/Shell/OverlayDialogs.qml
        Basecamp/Shell/ConfirmationDialog.qml
        Basecamp/Shell/IntentDialog.qml
        Basecamp/Shell/IntentChooserDialog.qml
        Basecamp/Shell/IntentInstallDialog.qml
        Basecamp/Shell/UninstallDialog.qml
        Basecamp/Shell/WelcomePage.qml
        Basecamp/Shell/OnboardingShell.qml
        Basecamp/Shell/OfflineToast.qml
        Basecamp/Shell/OnboardingView.qml
        Basecamp/Shell/OnboardingWelcome.qml
        Basecamp/Shell/OnboardingChoiceCard.qml
        Basecamp/Shell/OnboardingDownloadsStep.qml
        Basecamp/Shell/OnboardingStorageStep.qml
        Basecamp/Shell/OnboardingStepPage.qml
        Basecamp/Shell/AppStoppedPanel.qml
        Basecamp/Shell/AppGridDelegate.qml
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
        Basecamp/Icons/dashboard.svg
        Basecamp/Icons/filter.svg
        Basecamp/Icons/module.svg
        Basecamp/Icons/settings.svg
        Basecamp/Icons/tent.png
        Basecamp/Icons/workspace.svg
)

# Qt compiles a module's QML while it builds, against the modules that it finds in the build folder, and does not wait for
# the ones that it imports. Without this order the library's bytes depend on what the machine happens to build first.
string(ASCII 1 _end)   # stands for the end of a block comment: one character, so that the pattern finds the nearest one
string(ASCII 239 187 191 _mark)   # the byte-order mark that some editors write first in a file
get_property(_targets DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(_module IN LISTS _targets)
    get_target_property(_uri ${_module} QT_QML_MODULE_URI)
    if(NOT _uri)
        continue()
    endif()
    qt_query_qml_module(${_module} QML_FILES _files)
    foreach(_file IN LISTS _files)
        file(READ "${_file}" _text)
        string(REPLACE "${_mark}" "" _text "${_text}")
        string(REPLACE "*/" "${_end}" _text "\n${_text}")
        # Strings and comments in one pass, whichever begins first: an address in a string has two slashes, and a comment has quotes.
        string(REGEX REPLACE "\"([^\"\\\n]|\\\\.)*\"|'([^'\\\n]|\\\\.)*'|//[^\n]*|/[*][^${_end}]*${_end}" "" _text "${_text}")
        string(REGEX REPLACE "[;\r]" "\n" _text "${_text}")
        string(REGEX MATCHALL "\n[^\n]*import[ \t]+Basecamp[.][^\n]*" _imports "${_text}")
        foreach(_import IN LISTS _imports)
            string(STRIP "${_import}" _import)
            if(NOT _import MATCHES "^[.]?import[ \t]+Basecamp[.]([A-Za-z0-9_]+)([ \t].*)?$")
                message(FATAL_ERROR "${_file}: write `import Basecamp.Name` on a line of its own, since its module's order is read from it: ${_import}")
            endif()
            string(TOLOWER "basecamp_${CMAKE_MATCH_1}_qml" _imported)
            if(NOT _imported STREQUAL _module)
                add_dependencies(${_module} ${_imported})
            endif()
        endforeach()
    endforeach()
endforeach()

# Registers the STATIC qml module plugins with this target. Without it the
# resource roots exist but nothing imports them.
qt_import_qml_plugins(main_ui)

# The one list of QML modules a view may load (F10) is the view runtime's header-only, Qt-free
# logos/qt/view/qml_imports.hpp; the shell's own engines refuse its six modules too (A4).
set(LOGOS_VIEW_SDK_INCLUDE "" CACHE PATH "The view runtime's include dir (logos/qt/view/qml_imports.hpp)")
if(NOT LOGOS_VIEW_SDK_INCLUDE)
    find_package(LogosViewModuleRuntime CONFIG REQUIRED)
    set(LOGOS_VIEW_SDK_INCLUDE "${LOGOS_VIEW_MODULE_RUNTIME_INCLUDE_DIR}")
endif()

target_include_directories(main_ui PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${BASECAMP_INTERFACES}
    ${LOGOS_VIEW_SDK_INCLUDE}
)

# The WHOLE_ARCHIVE entries must not be trimmed: a STATIC qt_add_qml_module
# registers its types from a static initializer inside the *_qmlplugin archive,
target_include_directories(main_ui PRIVATE
    $<$<NOT:$<BOOL:${BASECAMP_LINK_DESIGN_SYSTEM}>>:$<TARGET_PROPERTY:Logos::DesignSystem,INTERFACE_INCLUDE_DIRECTORIES>>
)
if(APPLE AND NOT BASECAMP_LINK_DESIGN_SYSTEM)
    target_link_options(main_ui PRIVATE "-Wl,-undefined,dynamic_lookup")
endif()
set(BASECAMP_QT_HOST_IMPORT_LIB "" CACHE FILEPATH
    "Windows PE import library (liblcn-qt-host.dll.a) for resolving single-image Logos::DesignSystem from lcn-qt-host.exe")

# so dropping one lets the linker collect it — no build error, blank pane.
target_link_libraries(main_ui
    PRIVATE
        LcnQt::guard_headers
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Quick
        Qt6::Qml
        Qt6::QuickWidgets
        Qt6::QuickControls2
        $<$<BOOL:${BASECAMP_LINK_DESIGN_SYSTEM}>:Logos::DesignSystem>
        $<$<AND:$<BOOL:${WIN32}>,$<NOT:$<BOOL:${BASECAMP_LINK_DESIGN_SYSTEM}>>,$<BOOL:${BASECAMP_QT_HOST_IMPORT_LIB}>>:${BASECAMP_QT_HOST_IMPORT_LIB}>
        basecamp_backend_qml
        basecamp_common_qml
        basecamp_sidebar_qml
        basecamp_installer_qml
        basecamp_settings_qml
        basecamp_shell_qml
        basecamp_icons_qml
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_backend_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_common_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_sidebar_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_installer_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_settings_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_shell_qmlplugin>
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_icons_qmlplugin>
)

if(APPLE)
    set_target_properties(main_ui PROPERTIES
        BUNDLE FALSE
        FRAMEWORK FALSE
        PREFIX ""
        SUFFIX ".dylib"
    )
elseif(WIN32)
    # MUST be tested before the else-branch, or the plugin is emitted as
    # main_ui.so -- a genuine PE carrying a Unix extension. app/window.cpp
    # looks for ".dll" on Q_OS_WIN, so it never finds it and the app reports
    # "No main UI" with nothing obviously wrong.
    set_target_properties(main_ui PROPERTIES
        PREFIX ""
        SUFFIX ".dll"
    )
else()
    set_target_properties(main_ui PROPERTIES
        PREFIX ""
        SUFFIX ".so"
    )
endif()

install(TARGETS main_ui LIBRARY DESTINATION lib RUNTIME DESTINATION lib)

cmake_minimum_required(VERSION 3.21)

project(main_ui LANGUAGES CXX)

# ─────────────────────────────────────────────────────────────────────────────
# Legacy — Basecamp's sidebar shell, as the main_ui Qt plugin: its frame
# (LegacyFrame: the sidebar, the page stack, the docked workspace), its QML
# (Basecamp.Legacy) and the plugin entry (LegacyShellView), on shell-common.
#
# It sees shell-common and app/interfaces/ and nothing else of Basecamp's: a
# shell builds from the shell API alone.
# ─────────────────────────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 REQUIRED)
qt_standard_project_setup(REQUIRES 6.5)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../shell-common
                 ${CMAKE_CURRENT_BINARY_DIR}/shell-common)

# SHARED, not MODULE: QPluginLoader is happy with either, and with the
# PREFIX/SUFFIX block below SHARED produces exactly the artefact names
# app/utils/ShellPlugin.cpp and the bundler look for.
add_library(main_ui SHARED
    LegacyShellView.h
    LegacyShellView.cpp
    LegacyFrame.h
    LegacyFrame.cpp
    WorkspaceArea.h
    WorkspaceArea.cpp
)

# Legacy's QML: the sidebar, the Welcome tab, the help for its layout.
# QML_FILES resolve against CMAKE_CURRENT_SOURCE_DIR, so Basecamp/ must stay
# beside this file (ShellDevQml maps the resource paths back to it).
# IMPORT_PATH: shell-common's modules are built under its own binary
# directory, where the QML compiler must find them (Basecamp.Home, .Icons).
qt_add_qml_module(basecamp_legacy_qml
    URI Basecamp.Legacy
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Legacy
    IMPORT_PATH ${CMAKE_CURRENT_BINARY_DIR}/shell-common
    QML_FILES
        Basecamp/Legacy/SidebarPanel.qml
        Basecamp/Legacy/SidebarIconButton.qml
        Basecamp/Legacy/SidebarCircleButton.qml
        Basecamp/Legacy/SidebarAppDelegate.qml
        Basecamp/Legacy/BrokenAppMarker.qml
        Basecamp/Legacy/WelcomeTab.qml
        Basecamp/Legacy/DockedLayoutHelp.qml
)

# Registers the STATIC qml module plugins with this target. Without it the
# resource roots exist but nothing imports them.
qt_import_qml_plugins(main_ui)

target_include_directories(main_ui PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# shell_common brings Qt, the design system and the shared QML modules. As
# there, the WHOLE_ARCHIVE entry must not be trimmed.
target_link_libraries(main_ui
    PRIVATE
        shell_common
        basecamp_legacy_qml
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecamp_legacy_qmlplugin>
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
    # main_ui.so -- a genuine PE carrying a Unix extension. Basecamp
    # (app/utils/ShellPlugin.cpp) looks for ".dll" on Q_OS_WIN, so it never
    # finds it and the app reports no shell with nothing obviously wrong.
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

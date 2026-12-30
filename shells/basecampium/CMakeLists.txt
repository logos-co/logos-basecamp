cmake_minimum_required(VERSION 3.21)

project(basecampium LANGUAGES CXX)

# ─────────────────────────────────────────────────────────────────────────────
# Basecampium — Basecamp's tabbed shell, as a Qt plugin: its frame
# (BasecampiumFrame: the tab bar over the pages), its QML (Basecamp.Basecampium)
# and the plugin entry (BasecampiumShellView), on shell-common.
#
# It sees shell-common and app/interfaces/ and nothing else of Basecamp's: a
# shell builds from the shell API alone (docs/making-a-shell.md).
# ─────────────────────────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 REQUIRED)
qt_standard_project_setup(REQUIRES 6.5)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../shell-common
                 ${CMAKE_CURRENT_BINARY_DIR}/shell-common)

add_library(basecampium SHARED
    BasecampiumShellView.h
    BasecampiumShellView.cpp
    BasecampiumFrame.h
    BasecampiumFrame.cpp
)

# QML_FILES resolve against CMAKE_CURRENT_SOURCE_DIR, so Basecamp/ must stay
# beside this file (ShellDevQml maps the resource paths back to it).
# IMPORT_PATH: where shell-common's modules are built, for the QML compiler.
qt_add_qml_module(basecampium_qml
    URI Basecamp.Basecampium
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/Basecampium
    IMPORT_PATH ${CMAKE_CURRENT_BINARY_DIR}/shell-common
    QML_FILES
        Basecamp/Basecampium/TabStrip.qml
        Basecamp/Basecampium/NewTab.qml
)

# Registers the STATIC QML modules' plugins with this target.
qt_import_qml_plugins(basecampium)

target_include_directories(basecampium PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# shell_common brings Qt, the design system and the shared QML modules. The
# WHOLE_ARCHIVE entry must not be trimmed.
target_link_libraries(basecampium
    PRIVATE
        shell_common
        basecampium_qml
        $<LINK_LIBRARY:WHOLE_ARCHIVE,basecampium_qmlplugin>
)

# The names app/utils/ShellPlugin.cpp looks for: basecampium.{so,dylib,dll}.
if(APPLE)
    set_target_properties(basecampium PROPERTIES
        BUNDLE FALSE
        FRAMEWORK FALSE
        PREFIX ""
        SUFFIX ".dylib"
    )
elseif(WIN32)
    # Before the else-branch, or the PE gets a .so name ShellPlugin never finds.
    set_target_properties(basecampium PROPERTIES
        PREFIX ""
        SUFFIX ".dll"
    )
else()
    set_target_properties(basecampium PROPERTIES
        PREFIX ""
        SUFFIX ".so"
    )
endif()

install(TARGETS basecampium LIBRARY DESTINATION lib RUNTIME DESTINATION lib)

cmake_minimum_required(VERSION 3.21)

project(test_shell LANGUAGES CXX)

# ─────────────────────────────────────────────────────────────────────────────
# The test shell's plugin, laid out as a shell in shells/<name>/ is: its frame
# (TestShellFrame), its QML (Basecamp.TestShell) and the plugin entry
# (TestShellView), on shell-common. It sees shell-common and app/interfaces/
# and nothing else of Basecamp's: it builds from the shell API alone.
# ─────────────────────────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 REQUIRED)
qt_standard_project_setup(REQUIRES 6.5)

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../../shell-common
                 ${CMAKE_CURRENT_BINARY_DIR}/shell-common)

add_library(test_shell SHARED
    TestShellView.h
    TestShellView.cpp
    TestShellFrame.h
    TestShellFrame.cpp
)

# IMPORT_PATH: where shell-common's modules are built, for the QML compiler.
qt_add_qml_module(test_shell_qml
    URI Basecamp.TestShell
    VERSION 1.0
    STATIC
    RESOURCE_PREFIX /qt/qml
    OUTPUT_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/Basecamp/TestShell
    IMPORT_PATH ${CMAKE_CURRENT_BINARY_DIR}/shell-common
    QML_FILES
        Basecamp/TestShell/TestBar.qml
)

# Registers the STATIC QML modules' plugins with this target.
qt_import_qml_plugins(test_shell)

target_include_directories(test_shell PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})

# shell_common brings Qt, the design system and the shared QML modules.
target_link_libraries(test_shell
    PRIVATE
        shell_common
        test_shell_qml
        $<LINK_LIBRARY:WHOLE_ARCHIVE,test_shell_qmlplugin>
)

set_target_properties(test_shell PROPERTIES PREFIX "")

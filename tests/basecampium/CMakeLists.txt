cmake_minimum_required(VERSION 3.21)

project(basecamp_basecampium_tests LANGUAGES CXX)

# ─────────────────────────────────────────────────────────────────────────────
# Basecampium's tests, as the test shell's (tests/test-shell/): the shell
# (shells/basecampium/) loaded as Basecamp loads a shell, on shell-preview's
# fixture host, and its frame over Basecamp's real frame service.
# nix/basecampium-test.nix builds and runs them.
# ─────────────────────────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Qml Quick QuickWidgets Test)
enable_testing()

add_subdirectory(${CMAKE_CURRENT_SOURCE_DIR}/../../shells/basecampium
                 ${CMAKE_CURRENT_BINARY_DIR}/basecampium)

# The host: shell-preview's, which links Qt and app/interfaces/ alone.
set(PREVIEW ${CMAKE_CURRENT_SOURCE_DIR}/../../shell-preview)
set(PREVIEW_SOURCES
    ${PREVIEW}/src/FixtureBackend.cpp
    ${PREVIEW}/src/FixtureBackend.h
    ${PREVIEW}/src/FixtureModels.cpp
    ${PREVIEW}/src/FixtureModels.h
)
add_executable(basecampium_shell_test
    basecampium_shell_test.cpp
    ${PREVIEW_SOURCES}
    ${PREVIEW}/src/FixtureShellHost.cpp
    ${PREVIEW}/src/FixtureShellHost.h
)
target_include_directories(basecampium_shell_test PRIVATE
    ${PREVIEW}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../../app/interfaces
)
target_link_libraries(basecampium_shell_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Qml Qt6::Quick Qt6::QuickWidgets Qt6::Test)
target_compile_definitions(basecampium_shell_test PRIVATE
    BASECAMPIUM_PLUGIN="$<TARGET_FILE:basecampium>"
    PREVIEW_FIXTURE="${PREVIEW}/fixtures/shell-fixture.json"
)
add_dependencies(basecampium_shell_test basecampium)
add_test(NAME basecampium_shell_test COMMAND basecampium_shell_test)

# The frame on its own, over Basecamp's real frame service on a fake host, as
# legacy_frame_test drives Legacy's. Its QML contexts carry shell-preview's
# fixture backend, for the New tab's `backend.home`. Only the shell is held
# to the shell API; its tests may use the host.
set(BASECAMP_APP ${CMAKE_CURRENT_SOURCE_DIR}/../../app)
set(SHELL ${CMAKE_CURRENT_SOURCE_DIR}/../../shells/basecampium)
add_executable(basecampium_frame_test
    basecampium_frame_test.cpp
    ${SHELL}/BasecampiumFrame.cpp
    ${SHELL}/BasecampiumFrame.h
    ${BASECAMP_APP}/FrameService.cpp
    ${BASECAMP_APP}/FrameService.h
    ${BASECAMP_APP}/OpenAppsStore.cpp
    ${PREVIEW_SOURCES}
)
target_include_directories(basecampium_frame_test PRIVATE
    ${SHELL}
    ${BASECAMP_APP}
    ${PREVIEW}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)
target_compile_definitions(basecampium_frame_test PRIVATE
    PREVIEW_FIXTURE="${PREVIEW}/fixtures/shell-fixture.json"
)
target_link_libraries(basecampium_frame_test PRIVATE
    shell_common
    Qt6::Test
    basecampium_qml
    $<LINK_LIBRARY:WHOLE_ARCHIVE,basecampium_qmlplugin>
)
qt_import_qml_plugins(basecampium_frame_test)
add_test(NAME basecampium_frame_test COMMAND basecampium_frame_test)

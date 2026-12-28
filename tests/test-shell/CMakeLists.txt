cmake_minimum_required(VERSION 3.21)

project(basecamp_test_shell LANGUAGES CXX)

# ─────────────────────────────────────────────────────────────────────────────
# The test shell: a shell built from the shell API alone (shell/, laid out as
# shells/<name>/ is), the test that loads it as Basecamp loads a shell, on
# shell-preview's fixture host, and its frame's own test. It never ships.
# nix/test-shell.nix builds and runs them; docs/making-a-shell.md walks
# through it.
# ─────────────────────────────────────────────────────────────────────────────

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Qml Quick QuickWidgets Test)
enable_testing()

add_subdirectory(shell)

# The host: shell-preview's, which links Qt and app/interfaces/ alone.
set(PREVIEW ${CMAKE_CURRENT_SOURCE_DIR}/../../shell-preview)
add_executable(test_shell_test
    test_shell_test.cpp
    ${PREVIEW}/src/FixtureBackend.cpp
    ${PREVIEW}/src/FixtureBackend.h
    ${PREVIEW}/src/FixtureModels.cpp
    ${PREVIEW}/src/FixtureModels.h
    ${PREVIEW}/src/FixtureShellHost.cpp
    ${PREVIEW}/src/FixtureShellHost.h
)
target_include_directories(test_shell_test PRIVATE
    ${PREVIEW}/src
    ${CMAKE_CURRENT_SOURCE_DIR}/../../app/interfaces
)
target_link_libraries(test_shell_test PRIVATE
    Qt6::Core Qt6::Gui Qt6::Widgets Qt6::Qml Qt6::Quick Qt6::QuickWidgets Qt6::Test)
target_compile_definitions(test_shell_test PRIVATE
    TEST_SHELL_PLUGIN="$<TARGET_FILE:test_shell>"
    PREVIEW_FIXTURE="${PREVIEW}/fixtures/shell-fixture.json"
    TEST_THEME="${CMAKE_CURRENT_SOURCE_DIR}/fixtures/test.navy/theme.json"
)
add_dependencies(test_shell_test test_shell)
add_test(NAME test_shell_test COMMAND test_shell_test)

# The test shell's frame on its own, over Basecamp's real frame service on a
# fake host, as legacy_frame_test drives Legacy's. Only the shell is held to
# the shell API; its tests may use the host.
set(BASECAMP_APP ${CMAKE_CURRENT_SOURCE_DIR}/../../app)
add_executable(test_frame_test
    test_frame_test.cpp
    shell/TestShellFrame.cpp
    shell/TestShellFrame.h
    ${BASECAMP_APP}/FrameService.cpp
    ${BASECAMP_APP}/FrameService.h
    ${BASECAMP_APP}/OpenAppsStore.cpp
)
target_include_directories(test_frame_test PRIVATE
    shell
    ${BASECAMP_APP}
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)
target_link_libraries(test_frame_test PRIVATE
    shell_common
    Qt6::Test
    test_shell_qml
    $<LINK_LIBRARY:WHOLE_ARCHIVE,test_shell_qmlplugin>
)
qt_import_qml_plugins(test_frame_test)
add_test(NAME test_frame_test COMMAND test_frame_test)

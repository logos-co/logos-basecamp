cmake_minimum_required(VERSION 3.24)
project(LogosBasecampWaylandIsolationTest LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Network Qml Quick QuickWidgets QuickControls2 WaylandCompositor Test)
# GuiPrivate: lcn/qt/TrustedDialog.h, which the prompt includes, uses Qt's shortcut map.
find_package(Qt6 REQUIRED COMPONENTS QmlPrivate GuiPrivate)
find_package(PkgConfig REQUIRED)
pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
# [G1159] The QML sandbox and the window guard: logos-qt-host's guard library.
find_package(LcnQtGuard CONFIG REQUIRED)

enable_testing()

set(BASECAMP_APP "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
include(${BASECAMP_APP}/ViewHostSandbox.cmake)

# Build the real `basecamp-qml-host` child binary alongside the test harness, and the gate's
# unconfined control host (view-host confinement plan §5.2), which only this test builds.
set(BASECAMP_QML_HOST_UNCONFINED_CONTROL_TARGET ON CACHE BOOL "" FORCE)
add_subdirectory(${BASECAMP_APP}/qml_host ${CMAKE_CURRENT_BINARY_DIR}/qml_host)

add_executable(wayland_isolation_test
    wayland_isolation_test.cpp
    ${BASECAMP_APP}/views/IViewSurfaceHost.h
    ${BASECAMP_APP}/views/WaylandProcessQmlSurface.h
    ${BASECAMP_APP}/views/WaylandProcessQmlSurface.cpp
    ${BASECAMP_APP}/lcn/ViewConnection.cpp
    ${BASECAMP_APP}/lcn/DaemonCtlClient.cpp
    ${BASECAMP_APP}/views/ShellViewHost.h
    ${BASECAMP_APP}/views/ShellViewHost.cpp
    ${BASECAMP_APP}/views/ShellFileFrames.cpp
    ${BASECAMP_APP}/views/ShellPromptDialog.h
    ${BASECAMP_APP}/views/ShellPromptDialog.cpp
    ${BASECAMP_APP}/views/HostControlFrames.cpp
    ${BASECAMP_APP}/views/ViewHostConfinement.h
    ${BASECAMP_APP}/views/ViewHostConfinement.cpp
    ${BASECAMP_APP}/views/ViewHostEnvironment.cpp
)

# BASECAMP_VIEW_HOST_TESTING: the surface's test-only hooks, and the shell taking the control host's
# UNCONFINED-CONTROL report, compiled here only.
target_compile_definitions(wayland_isolation_test PRIVATE LOGOS_HAS_WAYLAND_COMPOSITOR=1
    BASECAMP_VIEW_HOST_TESTING=1
    EVIL_APP_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../sandbox/evil_app"
    HOST_RESOURCES_FILE="${CMAKE_CURRENT_SOURCE_DIR}/host_resources.txt")

target_include_directories(wayland_isolation_test PRIVATE
    ${BASECAMP_APP}
    ${BASECAMP_APP}/views
    # tests/fake_view_instance.h (subtest L)
    ${CMAKE_CURRENT_SOURCE_DIR}/..
)

target_link_libraries(wayland_isolation_test PRIVATE
    LcnQt::guard_widgets
    Qt6::Core
    Qt6::Gui
    Qt6::GuiPrivate
    Qt6::Widgets
    Qt6::Network
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickWidgets
    Qt6::WaylandCompositor
    Qt6::Test
    PkgConfig::WAYLAND_SERVER
    LogosViewModuleRuntime::runtime
    LogosSdkQt::qt
    LogosSdk::sdk
)

basecamp_use_view_host_sandbox(wayland_isolation_test)

add_test(NAME wayland_isolation_test COMMAND wayland_isolation_test)

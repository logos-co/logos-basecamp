cmake_minimum_required(VERSION 3.24)
project(LogosBasecampLiveDaemonTest LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# GuiPrivate: lcn/qt/TrustedDialog.h, which the prompt includes, uses Qt's shortcut map.
find_package(Qt6 REQUIRED COMPONENTS Core Gui GuiPrivate Widgets Network Qml QmlPrivate Quick QuickWidgets Test)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
# [G1159] The QML sandbox and the window guard: logos-qt-host's guard library.
find_package(LcnQtGuard CONFIG REQUIRED)

enable_testing()

set(BASECAMP_APP "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
include(${BASECAMP_APP}/ViewHostSandbox.cmake)

set(LCN_STUBCHECK_DIR "" CACHE PATH "Prefix holding liblcn_stubcheck.a, liblcn_viewstub.a, liblcn_blake3.a")
set(LCN_VIEW_KIT_DIR "" CACHE PATH "Prefix holding liblcn_view_kit_core.a and include/lcn/view_kit/")
find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEW_KIT_CORE_LIB NAMES lcn_view_kit_core PATHS "${LCN_VIEW_KIT_DIR}/lib" NO_DEFAULT_PATH REQUIRED)

add_executable(live_daemon_test
    live_daemon_test.cpp
    ${BASECAMP_APP}/lcn/ShortSocketDir.cpp
    ${BASECAMP_APP}/lcn/DaemonCtlClient.cpp
    ${BASECAMP_APP}/lcn/LcnCallClient.cpp
    ${BASECAMP_APP}/lcn/ShellClient.cpp
    ${BASECAMP_APP}/lcn/ViewConnection.cpp
    ${BASECAMP_APP}/lcn/ViewPairs.cpp
    ${BASECAMP_APP}/lcn/BuiltInPairs.cpp
    ${BASECAMP_APP}/lcn/StoreOrder.cpp
    ${BASECAMP_APP}/lcn/ModuleList.cpp
    ${BASECAMP_APP}/lcn/UninstallOrder.cpp
    ${BASECAMP_APP}/lcn/WorkerThreads.cpp
    ${BASECAMP_APP}/utils/BasecampAppMeta.cpp
    ${BASECAMP_APP}/lcn/GrantBuilder.cpp
    ${BASECAMP_APP}/lcn/ViewPackageVerifier.cpp
    ${BASECAMP_APP}/lcn/LcnCoreRuntime.cpp
    ${BASECAMP_APP}/views/IViewSurfaceHost.h
    ${BASECAMP_APP}/views/InProcessQmlSurface.h
    ${BASECAMP_APP}/views/InProcessQmlSurface.cpp
    ${BASECAMP_APP}/views/ViewHostConfinement.h
    ${BASECAMP_APP}/views/ViewHostConfinement.cpp
    # Basecamp's Host services for Logos.View (QML step 1): InProcessQmlSurface holds a ShellViewHost.
    ${BASECAMP_APP}/views/ShellViewHost.h
    ${BASECAMP_APP}/views/ShellViewHost.cpp
    ${BASECAMP_APP}/views/ShellPromptDialog.h
    ${BASECAMP_APP}/views/ShellPromptDialog.cpp
    ${BASECAMP_APP}/views/HostControlFrames.h
    ${BASECAMP_APP}/views/HostControlFrames.cpp
    ${BASECAMP_APP}/QmlHotReload.cpp
)

target_include_directories(live_daemon_test PRIVATE
    ${BASECAMP_APP}
    ${BASECAMP_APP}/interfaces
    ${BASECAMP_APP}/utils
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)

target_link_libraries(live_daemon_test PRIVATE
    LcnQt::guard_widgets
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    Qt6::Qml
    Qt6::QmlPrivate
    Qt6::GuiPrivate
    Qt6::Quick
    Qt6::QuickWidgets
    Qt6::Test
    LogosViewModuleRuntime::runtime
    LogosSdkQt::qt
    BasecampInstaller::qt
    BasecampInstaller::core
    "${LCN_VIEW_KIT_CORE_LIB}"
    "${LCN_STUBCHECK_LIB}"
    "${LCN_VIEWSTUB_LIB}"
    "${LCN_BLAKE3_LIB}"
    LogosSdk::sdk
)

basecamp_use_view_host_sandbox(live_daemon_test)

add_test(NAME live_daemon_test COMMAND live_daemon_test)

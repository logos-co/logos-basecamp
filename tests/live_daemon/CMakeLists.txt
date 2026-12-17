cmake_minimum_required(VERSION 3.24)
project(LogosBasecampLiveDaemonTest LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# GuiPrivate: views/PromptKeys.h, which the prompt includes, uses Qt's shortcut map.
find_package(Qt6 REQUIRED COMPONENTS Core Gui GuiPrivate Widgets Network Qml QmlPrivate Quick QuickWidgets Test)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)

enable_testing()

set(BASECAMP_APP "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
include(${BASECAMP_APP}/ViewHostSandbox.cmake)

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
    ${BASECAMP_APP}/restricted/QmlSandbox.cpp
    ${BASECAMP_APP}/restricted/ViewConsoleFrames.cpp
    ${BASECAMP_APP}/restricted/ViewLog.cpp
    ${BASECAMP_APP}/restricted/DenyAllNAMFactory.cpp
    ${BASECAMP_APP}/restricted/DenyAllNetworkAccessManager.cpp
    ${BASECAMP_APP}/restricted/DenyAllReply.cpp
    ${BASECAMP_APP}/restricted/RestrictedUrlInterceptor.cpp
    ${BASECAMP_APP}/restricted/SandboxImages.cpp
    ${BASECAMP_APP}/restricted/SandboxLogging.cpp
)

target_include_directories(live_daemon_test PRIVATE
    ${BASECAMP_APP}
    ${BASECAMP_APP}/interfaces
    ${BASECAMP_APP}/utils
)

target_link_libraries(live_daemon_test PRIVATE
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
    LogosSdk::sdk
)

basecamp_use_view_host_sandbox(live_daemon_test)

add_test(NAME live_daemon_test COMMAND live_daemon_test)

cmake_minimum_required(VERSION 3.24)

# Standalone or subproject CMake for `basecamp-qml-host` (Linux out-of-process QML view host, §1B.2).
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_CURRENT_SOURCE_DIR)
    project(basecamp-qml-host LANGUAGES CXX)
    set(CMAKE_CXX_STANDARD 20)
    set(CMAKE_CXX_STANDARD_REQUIRED ON)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_INCLUDE_CURRENT_DIR ON)
    set(CMAKE_SKIP_BUILD_RPATH FALSE)
    set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
    set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
    set(CMAKE_INSTALL_RPATH "\$ORIGIN/../lib:\$ORIGIN/lib")

    find_package(Qt6 COMPONENTS Gui Quick Qml QuickControls2 Network REQUIRED)
    find_package(Qt6 COMPONENTS QmlPrivate REQUIRED)
    find_package(LogosSdk CONFIG REQUIRED)
    find_package(LogosViewModule CONFIG REQUIRED)
    find_package(LogosViewModuleRuntime CONFIG REQUIRED)
endif()

set(BASECAMP_APP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/..")
include(${BASECAMP_APP_ROOT}/ViewHostSandbox.cmake)

# The shared Logos QML modules (Logos.Theme, .Controls, .Icons, .Layouts) a view imports: the design
# system is static QML plugins only, so the view host carries them in its own resources, as the shell's
# main_ui does. No file of theirs is read at run time.
find_package(LogosDesignSystem CONFIG REQUIRED)

set(BASECAMP_QML_HOST_SOURCES
    main.cpp
    ControlHostServices.h
    ControlHostServices.cpp
    ${BASECAMP_APP_ROOT}/views/HostControlFrames.h
    ${BASECAMP_APP_ROOT}/views/HostControlFrames.cpp
    ${BASECAMP_APP_ROOT}/restricted/DenyAllReply.cpp
    ${BASECAMP_APP_ROOT}/restricted/DenyAllNetworkAccessManager.cpp
    ${BASECAMP_APP_ROOT}/restricted/DenyAllNAMFactory.cpp
    ${BASECAMP_APP_ROOT}/restricted/RestrictedUrlInterceptor.cpp
    ${BASECAMP_APP_ROOT}/restricted/QmlSandbox.cpp
    ${BASECAMP_APP_ROOT}/restricted/ViewConsoleFrames.cpp
    ${BASECAMP_APP_ROOT}/restricted/ViewLog.cpp
    ${BASECAMP_APP_ROOT}/restricted/SandboxImages.cpp
    ${BASECAMP_APP_ROOT}/restricted/SandboxImages.h
    ${BASECAMP_APP_ROOT}/restricted/SandboxLogging.cpp
    ${BASECAMP_APP_ROOT}/restricted/QmlOpenUrlRefusal.cpp
)

# The view host confines itself through core's entry before Qt starts (G1060-G1069).
function(basecamp_qml_host_target name)
    add_executable(${name} ${BASECAMP_QML_HOST_SOURCES})

    target_include_directories(${name} PRIVATE
        ${BASECAMP_APP_ROOT}
        ${BASECAMP_APP_ROOT}/lcn
        ${BASECAMP_APP_ROOT}/restricted
    )

    target_link_libraries(${name} PRIVATE
        Qt6::QmlPrivate
        Qt6::Gui
        Qt6::Quick
        Qt6::Qml
        Qt6::QuickControls2
        Qt6::Network
        LogosViewModuleRuntime::runtime
        LogosSdkQt::qt
        LogosViewModule::view_cbor
        LogosSdk::sdk
        Logos::DesignSystem
    )
    qt_import_qml_plugins(${name})
    basecamp_use_view_host_sandbox(${name})
endfunction()

basecamp_qml_host_target(basecamp-qml-host)

# The gate's control (view-host confinement plan §5.2): the same host with lcn_view_host_confine not
# called, which reports UNCONFINED-CONTROL instead of CONFINED. Only wayland_isolation_test builds it;
# it is never installed, and the app's build checks that no shipped binary carries that marker.
option(BASECAMP_QML_HOST_UNCONFINED_CONTROL_TARGET "Build the gate's unconfined control host" OFF)
if(BASECAMP_QML_HOST_UNCONFINED_CONTROL_TARGET)
    basecamp_qml_host_target(basecamp-qml-host-unconfined-control)
    target_compile_definitions(basecamp-qml-host-unconfined-control PRIVATE BASECAMP_QML_HOST_UNCONFINED_CONTROL=1)
    # Fable's row (qml-surface-design-review.md, "Addendum: the worker probes, and the opener"): the
    # confined host with Qt Quick's own GUI provider kept, so the test sees what confinement alone does
    # to Qt.openUrlExternally. It says QT-OPENER-KEPT at its start; no shipped binary carries that.
    basecamp_qml_host_target(basecamp-qml-host-qt-opener)
    target_compile_definitions(basecamp-qml-host-qt-opener PRIVATE BASECAMP_QML_HOST_KEEP_QT_OPENER=1)
    # Fable's covering-windows note §4: the confined host without its window guard, so a view's own
    # `Window` reaches the shell's compositor as a second toplevel, and the test sees the compositor's
    # rule (the first toplevel only) on its own. It says NO-WINDOW-GUARD at its start; no shipped binary
    # carries that.
    basecamp_qml_host_target(basecamp-qml-host-no-window-guard)
    target_compile_definitions(basecamp-qml-host-no-window-guard PRIVATE BASECAMP_QML_HOST_NO_WINDOW_GUARD=1)
endif()

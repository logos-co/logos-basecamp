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

add_executable(basecamp-qml-host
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
    ${BASECAMP_APP_ROOT}/restricted/SandboxImages.cpp
    ${BASECAMP_APP_ROOT}/restricted/SandboxImages.h
    ${BASECAMP_APP_ROOT}/restricted/SandboxLogging.cpp
    ${BASECAMP_APP_ROOT}/restricted/QmlOpenUrlRefusal.cpp
)

target_include_directories(basecamp-qml-host PRIVATE
    ${BASECAMP_APP_ROOT}
    ${BASECAMP_APP_ROOT}/lcn
    ${BASECAMP_APP_ROOT}/restricted
)

target_link_libraries(basecamp-qml-host PRIVATE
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
)

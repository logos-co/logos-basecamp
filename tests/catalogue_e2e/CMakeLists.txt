cmake_minimum_required(VERSION 3.24)
project(basecamp_catalogue_e2e LANGUAGES C CXX)

# [G1479] The window's own part of the settings' "Offline catalogue", on a session that runs: the shell's objects as they are in
# `libbasecamp_shell`, from its static archive, and a program that presses the buttons.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 Network REQUIRED)
find_package(LcnQtGuard CONFIG REQUIRED)
find_package(LcnQtEmbed CONFIG REQUIRED)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
find_package(ICU REQUIRED COMPONENTS uc i18n)

find_library(BASECAMP_SHELL_STATIC_LIB NAMES basecamp_shell_static PATHS "${LCN_BASECAMP_SHELL_STATIC_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEW_KIT_CORE_LIB NAMES lcn_view_kit_core PATHS "${LCN_VIEW_KIT_DIR}/lib" NO_DEFAULT_PATH REQUIRED)

add_executable(catalogue_driver catalogue_driver.cpp)
target_compile_definitions(catalogue_driver PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
target_include_directories(catalogue_driver PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app/interfaces"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app/utils"
    "${LCN_QT_HOST_INCLUDE_DIR}"
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)
target_link_libraries(catalogue_driver PRIVATE
    "${BASECAMP_SHELL_STATIC_LIB}"
    LcnQt::guard_widgets
    LcnQt::embed
    LogosSdkQt::qt
    LogosViewModule::view_cbor
    LogosViewModuleRuntime::runtime
    BasecampInstaller::qt
    BasecampInstaller::core
    LogosSdk::sdk
    "${LCN_VIEW_KIT_CORE_LIB}"
    "${LCN_STUBCHECK_LIB}"
    "${LCN_VIEWSTUB_LIB}"
    "${LCN_BLAKE3_LIB}"
    ICU::i18n
    ICU::uc
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Quick
    Qt6::Qml
    Qt6::QuickWidgets
    Qt6::QuickControls2
    Qt6::Network
)

cmake_minimum_required(VERSION 3.24)
project(basecamp_direct_static_check LANGUAGES C CXX)

# [WS6-5, P6-C8, G1320] Desktop `direct_static` multi-module C++20 co-link & live realization check:
# Statically co-links TWO distinct `logos-cpp-gen`-generated C++20 modules (`basecamp_shell_static`
# + `b1_probe_backend`) PLUS a direct-static consumer view (`direct_static_view`) into ONE single
# executable linked against `-d:lcnDirectStaticOnly` `liblogos_runtime`.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

enable_testing()

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 Network REQUIRED)
find_package(LcnQtGuard CONFIG REQUIRED)
find_package(LcnQtEmbed CONFIG REQUIRED)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
find_package(ICU REQUIRED COMPONENTS uc i18n)

set(LCN_RUNTIME_DIR "" CACHE PATH "Prefix holding -d:lcnDirectStaticOnly liblogos_runtime + logos_runtime.h")
set(LCN_BASECAMP_SHELL_STATIC_DIR "" CACHE PATH "Prefix holding lib/libbasecamp_shell_static.a")
set(LCN_STUBCHECK_DIR "" CACHE PATH "Prefix holding liblcn_stubcheck.a, liblcn_viewstub.a, liblcn_blake3.a")
set(LCN_VIEW_KIT_DIR "" CACHE PATH "Prefix holding liblcn_view_kit_core.a")
set(LCN_QT_HOST_INCLUDE_DIR "" CACHE PATH "Prefix holding include/lcn/trusted_qt_host.h")
set(B1_PROBE_GEN_DIR "" CACHE PATH "Directory holding generated b1_probe_backend.{hpp,cpp} + b1_probe_backend_module.cpp")

find_library(LCN_RUNTIME_LIB NAMES logos_runtime PATHS "${LCN_RUNTIME_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(BASECAMP_SHELL_STATIC_LIB NAMES basecamp_shell_static PATHS "${LCN_BASECAMP_SHELL_STATIC_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEW_KIT_CORE_LIB NAMES lcn_view_kit_core PATHS "${LCN_VIEW_KIT_DIR}/lib" NO_DEFAULT_PATH REQUIRED)

# The symbols that `basecamp_shell` is bound with: those of the generated export list, as `shell/CMakeLists.txt` reads it.
file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../../contracts/generated/basecamp_shell.map" _map_lines)
set(_shell_symbols "")
foreach(_line IN LISTS _map_lines)
    string(STRIP "${_line}" _trimmed)
    if(_trimmed MATCHES "^(logos_basecamp_shell_[A-Za-z0-9_]+);$")
        string(APPEND _shell_symbols "LCN_SHELL_SYMBOL(${CMAKE_MATCH_1})\n")
    endif()
endforeach()
file(WRITE "${CMAKE_CURRENT_BINARY_DIR}/shell_symbols.inc" "${_shell_symbols}")

add_executable(tst_direct_static_modules
    tst_direct_static_modules.cpp
    "${B1_PROBE_GEN_DIR}/b1_probe_backend_module.cpp"
    ../b1/e2e_fixture/B1ProbeBackend.cpp
)

target_include_directories(tst_direct_static_modules PRIVATE
    "${CMAKE_CURRENT_BINARY_DIR}"
    "${LCN_RUNTIME_DIR}/include"
    "${LCN_QT_HOST_INCLUDE_DIR}"
    "${B1_PROBE_GEN_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../contracts/generated"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher"
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)

target_link_libraries(tst_direct_static_modules PRIVATE
    "${BASECAMP_SHELL_STATIC_LIB}"
    "${LCN_RUNTIME_LIB}"
    LcnQt::guard_widgets
    LcnQt::embed
    LogosSdk::sdk
    LogosSdkQt::qt
    LogosViewModule::view_cbor
    LogosViewModuleRuntime::runtime
    BasecampInstaller::qt
    BasecampInstaller::core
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

add_test(NAME tst_direct_static_modules COMMAND tst_direct_static_modules)

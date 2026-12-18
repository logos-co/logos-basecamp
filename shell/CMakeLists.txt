cmake_minimum_required(VERSION 3.24)
project(basecamp_shell LANGUAGES C CXX)

# `libbasecamp_shell.{so,dylib}`: Logos Basecamp shell module running inside `lcn-qt-host`
# (`G1260`, `G1261`, `G1264`, `G1265`, `B1-C1`, `B1-C2`, `B2-C2`).
#
# CRITICAL SINGLE-IMAGE INVARIANTS (enforced by `shell-single-image-gate`):
#   1. NEVER link `LcnQt::guard` or `LcnQt::guard_widgets`! Link ONLY header-only
#      `LcnQt::guard_headers` and route all guard/dialog operations through `lcn_trusted_qt_host_v1()`.
#   2. NEVER link `Logos::DesignSystem`! `lcn-qt-host` already links the process's ONE
#      `Logos::DesignSystem` image (`B2-C2`).

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

set(QT_QML_NO_QML_PREVIEW ON CACHE BOOL "" FORCE)
add_compile_definitions(QT_NO_QML_DEBUGGER)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 Network REQUIRED)
find_package(LcnQtGuard CONFIG REQUIRED)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)

set(LCN_STUBCHECK_DIR "" CACHE PATH "Prefix holding liblcn_stubcheck.a, liblcn_viewstub.a, liblcn_blake3.a")
set(LCN_VIEW_KIT_DIR "" CACHE PATH "Prefix holding liblcn_view_kit_core.a and include/lcn/view_kit/")

if(NOT EXISTS "${LCN_STUBCHECK_DIR}/include/lcn/stubcheck.h")
    message(FATAL_ERROR "LCN_STUBCHECK_DIR must contain include/lcn/stubcheck.h")
endif()
if(NOT EXISTS "${LCN_VIEW_KIT_DIR}/include/lcn/view_kit/QmlChecker.hpp")
    message(FATAL_ERROR "LCN_VIEW_KIT_DIR must contain include/lcn/view_kit/QmlChecker.hpp")
endif()

find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEW_KIT_CORE_LIB NAMES lcn_view_kit_core PATHS "${LCN_VIEW_KIT_DIR}/lib" NO_DEFAULT_PATH REQUIRED)

set(SHELL_EXTRA_SOURCES "")
set(SHELL_EXTRA_LIBS "")
if(UNIX AND NOT APPLE)
    find_package(LcnQtEmbed CONFIG REQUIRED)
    list(APPEND SHELL_EXTRA_SOURCES
        ../app/views/FormAViewManager.h
        ../app/views/FormAViewManager.cpp
    )
    list(APPEND SHELL_EXTRA_LIBS LcnQt::embed)
endif()

add_library(basecamp_shell SHARED
    ../contracts/generated/basecamp_shell_module.cpp
    BasecampShellModule.h
    BasecampShellModule.cpp
    ShellRuntimeAdapter.h
    ShellRuntimeAdapter.cpp
    ../app/lcn/DaemonCtlClient.h
    ../app/lcn/DaemonCtlClient.cpp
    ../app/lcn/WorkerThreads.h
    ../app/lcn/WorkerThreads.cpp
    ../app/lcn/ConsentPromptService.h
    ../app/lcn/ConsentPromptService.cpp
    ../app/lcn/ViewPackageVerifier.h
    ../app/lcn/ViewPackageVerifier.cpp
    ../app/links/LinkUrl.h
    ../app/links/LinkUrl.cpp
    ../app/dialogs/TrustedDialogUtil.h
    ../app/dialogs/TrustedDialogUtil.cpp
    ../app/dialogs/SecretInputWidget.h
    ../app/dialogs/SecretInputWidget.cpp
    ../app/dialogs/ConsentPromptDialog.h
    ../app/dialogs/ConsentPromptDialog.cpp
    ../app/dialogs/TrustedInstallDialog.h
    ../app/dialogs/TrustedInstallDialog.cpp
    ../app/dialogs/TrustedUninstallDialog.h
    ../app/dialogs/TrustedUninstallDialog.cpp
    ../app/dialogs/TrustedIntentChooserDialog.h
    ../app/dialogs/TrustedIntentChooserDialog.cpp
    ../app/dialogs/TrustedApprovalDialog.h
    ../app/dialogs/TrustedApprovalDialog.cpp
    ../app/dialogs/TrustedNoticeDialog.h
    ../app/dialogs/TrustedNoticeDialog.cpp
    ${SHELL_EXTRA_SOURCES}
)

set_target_properties(basecamp_shell PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "basecamp_shell"
)

target_include_directories(basecamp_shell PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated"
    "${CMAKE_CURRENT_SOURCE_DIR}/../app"
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)

# NOTE: Link LcnQt::guard_headers ONLY (zero LcnQt::guard / LcnQt::guard_widgets / Logos::DesignSystem)!
target_link_libraries(basecamp_shell PRIVATE
    LcnQt::guard_headers
    LogosSdk::sdk
    LogosViewModule::view_cbor
    LogosViewModuleRuntime::runtime
    BasecampInstaller::core
    "${LCN_VIEW_KIT_CORE_LIB}"
    "${LCN_STUBCHECK_LIB}"
    "${LCN_VIEWSTUB_LIB}"
    "${LCN_BLAKE3_LIB}"
    ${SHELL_EXTRA_LIBS}
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Quick
    Qt6::Qml
    Qt6::QuickWidgets
    Qt6::QuickControls2
    Qt6::Network
)

if(UNIX AND NOT APPLE)
    target_link_options(basecamp_shell PRIVATE
        "-Wl,--version-script=${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell.map"
    )
    set_target_properties(basecamp_shell PROPERTIES
        INSTALL_RPATH "\$ORIGIN/..:\$ORIGIN"
    )
elseif(APPLE)
    target_link_options(basecamp_shell PRIVATE
        "-Wl,-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell.exp"
        "-Wl,-undefined,dynamic_lookup"
    )
endif()

include(GNUInstallDirs)
install(TARGETS basecamp_shell LIBRARY DESTINATION lib/logos-core)
install(FILES
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell.configuration-declaration.cbor"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell.lcnbd"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell.root"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell_link.lcnbd"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell_link.root"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell_link.schema.cbor"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell_link_meta.json"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/consent_prompt.root"
    DESTINATION share/logos-basecamp/contracts
)

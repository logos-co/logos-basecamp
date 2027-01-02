cmake_minimum_required(VERSION 3.24)
project(basecamp_shell LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

# `libbasecamp_shell.{so,dylib}`: Logos Basecamp shell module running inside `lcn-qt-host`
# (`G1260`, `G1261`, `G1264`, `G1265`, `B1-C1`, `B1-C2`, `B2-C2`, `B1A-R1`).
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
set(CMAKE_AUTORCC ON)
set(CMAKE_CXX_VISIBILITY_PRESET hidden)
set(CMAKE_VISIBILITY_INLINES_HIDDEN ON)

set(QT_QML_NO_QML_PREVIEW ON CACHE BOOL "" FORCE)
add_compile_definitions(QT_NO_QML_DEBUGGER LOGOS_BASECAMP_SHELL_MODULE=1)

find_package(Qt6 COMPONENTS Core Gui Widgets Quick Qml QuickWidgets QuickControls2 Network REQUIRED)
find_package(LcnQtGuard CONFIG REQUIRED)
find_package(LcnRouteKeeper CONFIG REQUIRED)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
find_package(ICU REQUIRED COMPONENTS uc i18n)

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

option(BASECAMP_LINUX_FORM_B "Build Linux Form B (non-Wayland shared host group 'ui') shell" OFF)
if(BASECAMP_LINUX_FORM_B)
    add_compile_definitions(LOGOS_LINUX_FORM_B=1)
endif()

find_package(LcnQtEmbed CONFIG REQUIRED)
set(SHELL_EXTRA_SOURCES
    ../app/dialogs/HidingDialog.h
    ../app/dialogs/HidingDialog.cpp
    ../app/dialogs/QuitFailedDialog.h
    ../app/dialogs/QuitFailedDialog.cpp
    ../app/dialogs/SheetGate.h
    ../app/dialogs/SheetGate.cpp
    ../app/dialogs/WindowRestartDialog.h
    ../app/dialogs/WindowRestartDialog.cpp
    ../app/views/FormBViewManager.h
    ../app/views/FormBViewManager.cpp
)
set(SHELL_EXTRA_LIBS LcnQt::embed)
if(UNIX AND NOT APPLE AND NOT BASECAMP_LINUX_FORM_B)
    list(APPEND SHELL_EXTRA_SOURCES
        ../app/views/FormAViewManager.h
        ../app/views/FormAViewManager.cpp
    )
elseif(APPLE)
    list(APPEND SHELL_EXTRA_SOURCES
        ../app/macos/trafficLightsTitleBar.h
        ../app/macos/trafficLightsTitleBar.cpp
        ../app/macos/macWindowStyle.h
        ../app/macos/macWindowStyle.mm
    )
    list(APPEND SHELL_EXTRA_LIBS "-framework Cocoa" "-framework QuartzCore")
endif()

option(LOGOS_PORTABLE_BUILD "Build as a portable/distributed shell" OFF)
option(BASECAMP_SHELL_BUILD_STATIC "Also build a static archive for WS6-5 direct_static co-link verification" OFF)

include("${CMAKE_CURRENT_SOURCE_DIR}/../app/utils/CatalogueKey.cmake")
add_library(basecamp_shell SHARED
    ../contracts/generated/basecamp_shell_module.cpp
    BasecampShellModule.h
    BasecampShellModule.cpp
    Mailbox.h
    RuntimeLane.h
    RuntimeLane.cpp
    ShellRoutes.h
    ShellRoutes.cpp
    ShellRuntimeAdapter.h
    ShellRuntimeAdapter.cpp
    SharedWindowOpening.h
    ViewRun.h
    ViewRun.cpp
    WindowEnd.h

    ../app/window.h
    ../app/window.cpp
    ../app/resources.qrc

    ../app/interfaces/ICoreRuntime.h
    ../app/interfaces/IComponent.h
    ../app/interfaces/IShellHost.h
    ../app/interfaces/IShellView.h
    ../app/interfaces/InstallEnums.h
    ../app/interfaces/ShellSections.h
    ../app/interfaces/BasecampModelRoles.h
    ../app/interfaces/DefaultApps.h

    ../app/lcn/ShortSocketDir.h
    ../app/lcn/ShortSocketDir.cpp
    ../app/lcn/DaemonCtlClient.h
    ../app/lcn/DaemonCtlClient.cpp
    ../app/lcn/LcnCallClient.h
    ../app/lcn/LcnCallClient.cpp
    ../app/lcn/ShellClient.h
    ../app/lcn/ShellClient.cpp
    ../app/lcn/ViewConnection.h
    ../app/lcn/ViewConnection.cpp
    ../app/lcn/ViewPairs.h
    ../app/lcn/ViewPairs.cpp
    ../app/lcn/BuiltInPairs.h
    ../app/lcn/BuiltInPairs.cpp
    ../app/lcn/KeptState.h
    ../app/lcn/KeptState.cpp
    ../app/lcn/StoreOrder.h
    ../app/lcn/StoreOrder.cpp
    ../app/lcn/ModuleList.h
    ../app/lcn/ModuleList.cpp
    ../app/lcn/BuiltInGrants.h
    ../app/lcn/BuiltInGrants.cpp
    ../app/lcn/KnownApps.h
    ../app/lcn/KnownApps.cpp
    ../app/lcn/OwnRulesFiles.h
    ../app/lcn/OwnRulesFiles.cpp
    ../app/lcn/ReopenApp.cpp
    ../app/lcn/OwnRulesNews.h
    ../app/lcn/OwnRulesNews.cpp
    ../app/lcn/StartGuard.h
    ../app/lcn/UninstallOrder.h
    ../app/lcn/UninstallOrder.cpp
    ../app/lcn/WorkerThreads.h
    ../app/lcn/WorkerThreads.cpp
    ../app/lcn/StoreOrderRunner.h
    ../app/lcn/StoreOrderRunner.cpp
    ../app/lcn/GrantBuilder.h
    ../app/lcn/GrantBuilder.cpp
    ../app/lcn/ConsentPromptService.h
    ../app/lcn/ConsentPromptService.cpp
    ../app/lcn/ViewPackageVerifier.h
    ../app/lcn/ViewPackageVerifier.cpp
    ../app/lcn/LateStop.h
    ../app/lcn/LcnCoreRuntime.h
    ../app/lcn/LcnCoreRuntime.cpp
    ../app/lcn/OfflineCatalogue.h
    ../app/lcn/OfflineCatalogue.cpp
    ../app/lcn/CatalogueOps.h
    ../app/lcn/CatalogueOps.cpp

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
    ../app/dialogs/TrustedCatalogueDialog.h
    ../app/dialogs/TrustedCatalogueDialog.cpp
    ../app/dialogs/TrustedDialogsController.h
    ../app/dialogs/TrustedDialogsController.cpp

    ../app/views/IViewSurfaceHost.h
    ../app/views/ViewHostConfinement.h
    ../app/views/ViewHostConfinement.cpp

    ../app/utils/AccessPolicyOption.h
    ../app/utils/AccessPolicyOption.cpp
    ../app/utils/BasecampAppMeta.h
    ../app/utils/BasecampAppMeta.cpp
    ../app/utils/CatalogueKey.h
    ../app/utils/CatalogueKey.cpp
    ../app/utils/HostProfile.h
    ../app/utils/HostProfile.cpp
    ../app/utils/BuiltInApps.h
    ../app/utils/BuiltInApps.cpp
    ../app/utils/InstalledIntegrity.h
    ../app/utils/InstalledIntegrity.cpp
    ../app/utils/InstalledPlacement.h
    ../app/utils/InstalledPlacement.cpp
    ../app/utils/InstallTrust.h
    ../app/utils/InstallTrust.cpp
    ../app/utils/ManifestFile.h
    ../app/utils/ManifestFile.cpp
    ../app/utils/PublisherKeyring.h
    ../app/utils/PublisherKeyring.cpp
    ../app/utils/RevealInFileManager.h
    ../app/utils/RevealInFileManager.cpp
    ../app/utils/SemverRange.h
    ../app/utils/StandaloneMode.h
    ../app/utils/StandaloneMode.cpp
    ../app/utils/DependencyBlocker.h
    ../app/utils/DependencyEntry.h
    ../app/utils/win_dll_search.h

    ../app/ShellHostAdapter.h
    ../app/ShellHostAdapter.cpp
    ../app/OfflineCatalogueController.h
    ../app/OfflineCatalogueController.cpp
    ../app/MainUIBackend.h
    ../app/MainUIBackend.cpp
    ../app/ShellIntents.h
    ../app/ShellIntents.cpp

    ../app/links/LinkUrl.h
    ../app/links/LinkUrl.cpp
    ../app/links/LinkUrlInbox.h
    ../app/links/LinkUrlInbox.cpp
    ../app/links/LinkRequestCoordinator.h
    ../app/links/LinkRequestCoordinator.cpp

    ../app/IntentRegistry.h
    ../app/IntentRegistry.cpp
    ../app/IntentBroker.h
    ../app/IntentBroker.cpp
    ../app/IntentBridgeAdapter.h
    ../app/IntentBridgeAdapter.cpp
    ../app/IntentChooserQueue.h
    ../app/IntentChooserQueue.cpp
    ../app/ConfirmationQueue.h
    ../app/ConfirmationQueue.cpp
    ../app/intents/IntentsModuleHost.h
    ../app/intents/IntentsModuleHost.cpp
    ../app/intents/IntentsEventFeed.h
    ../app/intents/IntentsEventFeed.cpp
    ../app/UIPluginPresenter.h
    ../app/UIPluginPresenter.cpp
    ../app/CoreModuleManager.h
    ../app/CoreModuleManager.cpp
    ../app/CoreDependencyLoader.h
    ../app/CoreDependencyLoader.cpp
    ../app/RecentlyClosedStore.h
    ../app/RecentlyClosedStore.cpp
    ../app/OnboardingState.h
    ../app/OnboardingState.cpp
    ../app/UIPluginManager.h
    ../app/ClosedApps.cpp
    ../app/UIPluginManager.cpp
    ../app/PackageCoordinator.h
    ../app/PackageCoordinator.cpp
    ../app/RepositorySource.h
    ../app/RepositorySource.cpp
    ../app/ModuleCallFailure.h
    ../app/ModuleCallFailure.cpp
    ../app/InspectorArgs.h
    ../app/InspectorArgs.cpp
    ../app/UninstallPlan.h
    ../app/UninstallPlan.cpp
    ../app/AppsModel.h
    ../app/AppsModel.cpp
    ../app/ModuleInstanceModel.h
    ../app/ModuleInstanceModel.cpp
    ../app/PluginLoader.h
    ../app/PluginLoader.cpp
    ../app/QmlHotReload.h
    ../app/QmlHotReload.cpp

    ${SHELL_EXTRA_SOURCES}
)

if(LOGOS_PORTABLE_BUILD)
    target_compile_definitions(basecamp_shell PRIVATE LOGOS_PORTABLE_BUILD LOGOS_DISTRIBUTED_BUILD)
endif()

set_target_properties(basecamp_shell PROPERTIES
    PREFIX "lib"
    OUTPUT_NAME "basecamp_shell"
)

target_include_directories(basecamp_shell PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated"
    "${CMAKE_CURRENT_SOURCE_DIR}/../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../app/interfaces"
    "${CMAKE_CURRENT_SOURCE_DIR}/../app/utils"
    "${CMAKE_CURRENT_SOURCE_DIR}/../app/macos"
    "${CMAKE_CURRENT_SOURCE_DIR}/../app/generated"
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)

# NOTE: Link LcnQt::guard_headers ONLY (zero LcnQt::guard / LcnQt::guard_widgets / Logos::DesignSystem)!
target_link_libraries(basecamp_shell PRIVATE
    LcnQt::guard_headers
    Lcn::route_keeper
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
        INSTALL_RPATH_USE_LINK_PATH TRUE
    )
elseif(APPLE)
    target_link_options(basecamp_shell PRIVATE
        "-Wl,-exported_symbols_list,${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell.exp"
        "-Wl,-undefined,dynamic_lookup"
    )
elseif(WIN32)
    # Generate PE export `.def` directly from the single-source `basecamp_shell.map` (`G341`, `P6-C3`).
    file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated/basecamp_shell.map" _map_lines)
    set(_def_content "EXPORTS\n")
    foreach(_line IN LISTS _map_lines)
        string(STRIP "${_line}" _trimmed)
        if(_trimmed MATCHES "^(logos_basecamp_shell_[A-Za-z0-9_]+);$")
            string(APPEND _def_content "    ${CMAKE_MATCH_1}\n")
        endif()
    endforeach()
    set(_shell_def "${CMAKE_CURRENT_BINARY_DIR}/basecamp_shell.def")
    file(WRITE "${_shell_def}" "${_def_content}")
    target_sources(basecamp_shell PRIVATE "${_shell_def}")
    target_link_libraries(basecamp_shell PRIVATE ws2_32 advapi32 bcrypt)
endif()

if(BASECAMP_SHELL_BUILD_STATIC)
    # [WS6-5, P6-C8] Static archive of `basecamp_shell` for `direct_static` multi-module co-link
    # verification (`tests/direct_static/tst_direct_static_modules.cpp`). Keeps shared
    # `libbasecamp_shell.{so,dylib}` untouched.
    get_target_property(BASECAMP_SHELL_SOURCES basecamp_shell SOURCES)
    add_library(basecamp_shell_static STATIC ${BASECAMP_SHELL_SOURCES})
    target_compile_definitions(basecamp_shell_static PRIVATE LOGOS_DIRECT_STATIC=1)
    if(LOGOS_PORTABLE_BUILD)
        target_compile_definitions(basecamp_shell_static PRIVATE LOGOS_PORTABLE_BUILD LOGOS_DISTRIBUTED_BUILD)
    endif()
    target_include_directories(basecamp_shell_static PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}"
        "${CMAKE_CURRENT_SOURCE_DIR}/../contracts/generated"
        "${CMAKE_CURRENT_SOURCE_DIR}/../app"
        "${CMAKE_CURRENT_SOURCE_DIR}/../app/interfaces"
        "${CMAKE_CURRENT_SOURCE_DIR}/../app/utils"
        "${CMAKE_CURRENT_SOURCE_DIR}/../app/macos"
        "${CMAKE_CURRENT_SOURCE_DIR}/../app/generated"
        "${LCN_STUBCHECK_DIR}/include"
        "${LCN_VIEW_KIT_DIR}/include"
    )
    target_link_libraries(basecamp_shell_static PUBLIC
        LcnQt::guard_headers
        Lcn::route_keeper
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
    install(TARGETS basecamp_shell_static ARCHIVE DESTINATION lib)
endif()

include(GNUInstallDirs)
install(TARGETS basecamp_shell
    RUNTIME DESTINATION lib/logos-core
    LIBRARY DESTINATION lib/logos-core
)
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

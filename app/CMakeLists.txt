cmake_minimum_required(VERSION 3.24)
project(LogosBasecamp LANGUAGES CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)
set(CMAKE_INCLUDE_CURRENT_DIR ON)

set(CMAKE_SKIP_BUILD_RPATH FALSE)
set(CMAKE_BUILD_WITH_INSTALL_RPATH TRUE)
set(CMAKE_INSTALL_RPATH_USE_LINK_PATH TRUE)
if(APPLE)
    set(CMAKE_INSTALL_RPATH "@executable_path/../lib")
else()
    set(CMAKE_INSTALL_RPATH "\$ORIGIN/../lib:\$ORIGIN/lib")
endif()

# Zero Qt6::RemoteObjects, zero legacy liblogos / logos-protocol / logos-qt-host / liblgx.
find_package(Qt6 COMPONENTS Widgets Quick Qml QuickWidgets QuickControls2 Network REQUIRED)
# The shell's own uses of Qt's private API (the QML engine's, the shortcut map's).
find_package(Qt6 COMPONENTS QmlPrivate GuiPrivate REQUIRED)
# [G1159; q1 item 5 plan §3] The QML sandbox, the window guard, the trusted-dialog helper and the QML
# resource checks: logos-qt-host's guard library, built against the one Qt it accepts (hostPkgs').
find_package(LcnQtGuard CONFIG REQUIRED)
if(UNIX AND NOT APPLE)
    find_package(Qt6 COMPONENTS WaylandCompositor QUIET)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        pkg_check_modules(WAYLAND_SERVER IMPORTED_TARGET wayland-server)
    endif()
endif()
find_package(spdlog REQUIRED)
find_package(yaml-cpp REQUIRED)
find_package(ICU REQUIRED COMPONENTS uc i18n)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
find_package(LogosDesignSystem CONFIG REQUIRED)

if(NOT DEFINED ENABLE_QML_INSPECTOR)
    if(CMAKE_BUILD_TYPE STREQUAL "Release")
        set(ENABLE_QML_INSPECTOR OFF)
    else()
        set(ENABLE_QML_INSPECTOR ON)
    endif()
endif()

if(ENABLE_QML_INSPECTOR)
    if(NOT DEFINED LOGOS_QT_MCP_ROOT)
        get_filename_component(LOGOS_QT_MCP_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/../../logos-qt-mcp" REALPATH)
    endif()
    if(NOT EXISTS "${LOGOS_QT_MCP_ROOT}/qt-plugin/CMakeLists.txt")
        message(FATAL_ERROR "logos-qt-mcp not found at ${LOGOS_QT_MCP_ROOT}. Set LOGOS_QT_MCP_ROOT.")
    endif()
    add_subdirectory(${LOGOS_QT_MCP_ROOT}/qt-plugin ${CMAKE_CURRENT_BINARY_DIR}/qml-inspector)
endif()

set(LCN_QT_HOST_INCLUDE_DIR "" CACHE PATH "Include directory providing lcn/trusted_qt_host.h")
if(LCN_QT_HOST_INCLUDE_DIR)
    include_directories("${LCN_QT_HOST_INCLUDE_DIR}")
endif()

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
include_directories("${LCN_STUBCHECK_DIR}/include" "${LCN_VIEW_KIT_DIR}/include")

include_directories(
    ${CMAKE_CURRENT_SOURCE_DIR}
    ${CMAKE_CURRENT_SOURCE_DIR}/interfaces
    ${CMAKE_CURRENT_SOURCE_DIR}/utils
    ${CMAKE_CURRENT_SOURCE_DIR}/macos
    ${CMAKE_CURRENT_SOURCE_DIR}/generated
)

get_filename_component(REAL_SOURCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}" REALPATH)

option(LOGOS_USE_MOCK_BACKEND
       "Link the fixture-backed mock instead of LcnCoreRuntime (see mock/README.md)"
       OFF)

if(LOGOS_USE_MOCK_BACKEND)
    message(WARNING "LOGOS_USE_MOCK_BACKEND=ON — building against the MOCK backend.")
    add_subdirectory(${REAL_SOURCE_DIR}/../mock ${CMAKE_CURRENT_BINARY_DIR}/mock)
endif()

set(LCN_RUNTIME_SOURCES
    lcn/ShortSocketDir.h
    lcn/ShortSocketDir.cpp
    lcn/DaemonCtlClient.h
    lcn/DaemonCtlClient.cpp
    lcn/LcnCallClient.h
    lcn/LcnCallClient.cpp
    lcn/ShellClient.h
    lcn/ShellClient.cpp
    lcn/ViewConnection.h
    lcn/ViewConnection.cpp
    lcn/ViewPairs.h
    lcn/ViewPairs.cpp
    lcn/BuiltInPairs.h
    lcn/BuiltInPairs.cpp
    lcn/KeptState.h
    lcn/KeptState.cpp
    lcn/StoreOrder.h
    lcn/StoreOrder.cpp
    lcn/ModuleList.h
    lcn/ModuleList.cpp
    lcn/BuiltInGrants.h
    lcn/BuiltInGrants.cpp
    lcn/StartGuard.h
    lcn/UninstallOrder.h
    lcn/UninstallOrder.cpp
    lcn/WorkerThreads.h
    lcn/WorkerThreads.cpp
    lcn/StoreOrderRunner.h
    lcn/StoreOrderRunner.cpp
    lcn/GrantBuilder.h
    lcn/GrantBuilder.cpp
    lcn/SensitivePrompt.h
    lcn/SensitivePrompt.cpp
    lcn/ConsentPromptService.h
    lcn/ConsentPromptService.cpp
    lcn/ViewPackageVerifier.h
    lcn/ViewPackageVerifier.cpp
    lcn/LateStop.h
    lcn/LcnCoreRuntime.h
    lcn/LcnCoreRuntime.cpp
    lcn/OfflineCatalogue.h
    lcn/OfflineCatalogue.cpp
    lcn/CatalogueOps.h
    lcn/CatalogueOps.cpp
)

set(TRUSTED_DIALOG_SOURCES
    dialogs/TrustedDialogUtil.h
    dialogs/TrustedDialogUtil.cpp
    dialogs/SecretInputWidget.h
    dialogs/SecretInputWidget.cpp
    dialogs/ConsentPromptDialog.h
    dialogs/ConsentPromptDialog.cpp
    dialogs/TrustedInstallDialog.h
    dialogs/TrustedInstallDialog.cpp
    dialogs/TrustedUninstallDialog.h
    dialogs/TrustedUninstallDialog.cpp
    dialogs/TrustedIntentChooserDialog.h
    dialogs/TrustedIntentChooserDialog.cpp
    dialogs/TrustedApprovalDialog.h
    dialogs/TrustedApprovalDialog.cpp
    dialogs/HidingDialog.h
    dialogs/HidingDialog.cpp
    dialogs/QuitFailedDialog.h
    dialogs/QuitFailedDialog.cpp
    dialogs/SheetGate.h
    dialogs/SheetGate.cpp
    dialogs/TrustedNoticeDialog.h
    dialogs/TrustedNoticeDialog.cpp
    dialogs/TrustedCatalogueDialog.h
    dialogs/TrustedCatalogueDialog.cpp
    dialogs/TrustedDialogsController.h
    dialogs/TrustedDialogsController.cpp
)

set(VIEW_SURFACE_SOURCES
    views/IViewSurfaceHost.h
    views/FilePick.h
    views/FilePick.cpp
    views/InProcessQmlSurface.h
    views/InProcessQmlSurface.cpp
    views/ViewHostConfinement.cpp
    views/ViewHostEnvironment.h
    views/ViewHostEnvironment.cpp
    views/ShellViewHost.h
    views/ShellViewHost.cpp
    views/ShellFileFrames.h
    views/ShellFileFrames.cpp
    views/ShellPromptDialog.h
    views/ShellPromptDialog.cpp
    views/HostControlFrames.h
    views/HostControlFrames.cpp
)
if(UNIX AND NOT APPLE)
    list(APPEND VIEW_SURFACE_SOURCES
        views/WaylandProcessQmlSurface.h
        views/WaylandProcessQmlSurface.cpp
    )
endif()

set(PROJECT_SOURCES
    main.cpp
    window.h
    window.cpp

    interfaces/ICoreRuntime.h
    interfaces/IComponent.h
    interfaces/IShellHost.h
    interfaces/IShellView.h
    interfaces/InstallEnums.h
    interfaces/ShellSections.h
    interfaces/BasecampModelRoles.h
    interfaces/DefaultApps.h

    utils/LogSink.h
    utils/LogSink.cpp
    utils/LoggingConfig.h
    utils/LoggingConfig.cpp
    utils/AccessPolicyOption.h
    utils/AccessPolicyOption.cpp
    utils/BasecampAppMeta.h
    utils/BasecampAppMeta.cpp
    utils/CatalogueKey.h
    utils/CatalogueKey.cpp
    utils/HostProfile.h
    utils/HostProfile.cpp
    utils/BuiltInApps.h
    utils/BuiltInApps.cpp
    utils/InstalledIntegrity.h
    utils/InstalledIntegrity.cpp
    utils/InstalledPlacement.h
    utils/InstalledPlacement.cpp
    utils/InstallTrust.h
    utils/InstallTrust.cpp
    utils/ManifestFile.h
    utils/ManifestFile.cpp
    utils/PublisherKeyring.h
    utils/PublisherKeyring.cpp
    utils/RevealInFileManager.h
    utils/RevealInFileManager.cpp
    utils/SemverRange.h
    utils/StandaloneMode.h
    utils/StandaloneMode.cpp
    utils/DependencyBlocker.h
    utils/DependencyEntry.h
    utils/win_dll_search.h

    macos/trafficLightsTitleBar.h
    macos/trafficLightsTitleBar.cpp
    macos/macWindowStyle.h
    resources.qrc

    ShellHostAdapter.cpp
    OfflineCatalogueController.cpp
    MainUIBackend.cpp
    ShellIntents.cpp

    links/LinkUrl.cpp
    links/LinkUrlInbox.cpp
    links/LinkRequestCoordinator.cpp
    links/SchemeRegistrar.cpp
    links/SingleInstanceGuard.cpp

    IntentRegistry.cpp
    IntentBroker.cpp
    IntentBridgeAdapter.cpp
    IntentChooserQueue.cpp
    ConfirmationQueue.cpp
    intents/IntentsModuleHost.cpp
    intents/IntentsEventFeed.cpp
    intents/IntentsEventFeed.h
    UIPluginPresenter.cpp
    CoreModuleManager.cpp
    CoreDependencyLoader.cpp
    RecentlyClosedStore.cpp
    OnboardingState.cpp
    ClosedApps.cpp
    UIPluginManager.cpp
    PackageCoordinator.cpp
    RepositorySource.cpp
    ModuleCallFailure.cpp
    InspectorArgs.cpp
    UninstallPlan.cpp
    AppsModel.cpp
    ModuleInstanceModel.cpp
    PluginLoader.cpp
    QmlHotReload.cpp
)

if(APPLE)
    list(APPEND PROJECT_SOURCES macos/macWindowStyle.mm)
endif()

option(LOGOS_PORTABLE_BUILD "Build as a portable/distributed app" OFF)
option(LOGOS_DISTRIBUTED_BUILD "Build for distribution (DMG/AppImage)" OFF)

include("${REAL_SOURCE_DIR}/utils/CatalogueKey.cmake")
qt_add_executable(LogosBasecamp
    ${LCN_RUNTIME_SOURCES}
    ${TRUSTED_DIALOG_SOURCES}
    ${VIEW_SURFACE_SOURCES}
    ${PROJECT_SOURCES}
)

if(WIN32)
    set_target_properties(LogosBasecamp PROPERTIES WIN32_EXECUTABLE TRUE)
endif()

if(LOGOS_PORTABLE_BUILD)
    target_compile_definitions(LogosBasecamp PRIVATE LOGOS_PORTABLE_BUILD)
endif()

if(LOGOS_DISTRIBUTED_BUILD)
    target_compile_definitions(LogosBasecamp PRIVATE LOGOS_DISTRIBUTED_BUILD)
endif()

if(ENABLE_QML_INSPECTOR)
    target_compile_definitions(LogosBasecamp PRIVATE ENABLE_QML_INSPECTOR)
endif()

target_link_libraries(LogosBasecamp PRIVATE
    Qt6::QmlPrivate
    Qt6::GuiPrivate
    spdlog::spdlog
    yaml-cpp::yaml-cpp
    ICU::i18n
    ICU::uc
    Qt6::Widgets
    Qt6::Quick
    Qt6::Qml
    Qt6::QuickWidgets
    Qt6::QuickControls2
    Qt6::Network
    # The guard library and its trusted-dialog helper (the shell's prompts) [G1159, G1166].
    LcnQt::guard_widgets
    LogosViewModuleRuntime::runtime
    LogosSdkQt::qt
    BasecampInstaller::qt
    BasecampInstaller::core
    "${LCN_VIEW_KIT_CORE_LIB}"
    "${LCN_STUBCHECK_LIB}"
    "${LCN_VIEWSTUB_LIB}"
    "${LCN_BLAKE3_LIB}"
    LogosViewModule::view_cbor
    LogosSdk::sdk
    $<$<BOOL:${ENABLE_QML_INSPECTOR}>:qml-inspector>
    $<$<BOOL:${LOGOS_USE_MOCK_BACKEND}>:logos_mock_backend>
)

if(LOGOS_USE_MOCK_BACKEND)
    target_compile_definitions(LogosBasecamp PRIVATE LOGOS_MOCK_BACKEND=1)
endif()

if(APPLE)
    target_link_libraries(LogosBasecamp PRIVATE "-framework Cocoa" "-framework QuartzCore")
endif()

if(UNIX AND NOT APPLE)
    if(Qt6WaylandCompositor_FOUND AND TARGET PkgConfig::WAYLAND_SERVER)
        target_compile_definitions(LogosBasecamp PRIVATE LOGOS_HAS_WAYLAND_COMPOSITOR=1)
        target_link_libraries(LogosBasecamp PRIVATE
            Qt6::WaylandCompositor
            PkgConfig::WAYLAND_SERVER
        )
    endif()
endif()

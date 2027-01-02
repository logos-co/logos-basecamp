cmake_minimum_required(VERSION 3.24)
project(LogosBasecampPhase5E2ETest LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

# GuiPrivate: lcn/qt/TrustedDialog.h, which the prompts include, uses Qt's shortcut map.
find_package(Qt6 REQUIRED COMPONENTS Core Gui GuiPrivate Widgets Network Qml QmlPrivate Quick QuickWidgets QuickControls2 Test)
find_package(ICU REQUIRED COMPONENTS uc i18n)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
# [G1159] The QML sandbox and the window guard: logos-qt-host's guard library.
find_package(LcnQtGuard CONFIG REQUIRED)

enable_testing()

set(BASECAMP_APP "${CMAKE_CURRENT_SOURCE_DIR}/../../app")

set(LCN_STUBCHECK_DIR "" CACHE PATH "Prefix holding liblcn_stubcheck.a, liblcn_viewstub.a, liblcn_blake3.a")
set(LCN_VIEW_KIT_DIR "" CACHE PATH "Prefix holding liblcn_view_kit_core.a and include/lcn/view_kit/")
set(LCN_QT_HOST_INCLUDE_DIR "" CACHE PATH "Directory holding lcn/trusted_qt_host.h")
find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEW_KIT_CORE_LIB NAMES lcn_view_kit_core PATHS "${LCN_VIEW_KIT_DIR}/lib" NO_DEFAULT_PATH REQUIRED)

include("${BASECAMP_APP}/utils/CatalogueKey.cmake")
add_executable(phase5_e2e_test
    phase5_e2e_test.cpp

    ${BASECAMP_APP}/lcn/ShortSocketDir.cpp
    ${BASECAMP_APP}/lcn/DaemonCtlClient.cpp
    ${BASECAMP_APP}/lcn/LcnCallClient.cpp
    ${BASECAMP_APP}/lcn/ShellClient.cpp
    ${BASECAMP_APP}/lcn/ViewConnection.cpp
    ${BASECAMP_APP}/lcn/ViewPairs.cpp
    ${BASECAMP_APP}/lcn/BuiltInPairs.cpp
    ${BASECAMP_APP}/lcn/KeptState.cpp
    ${BASECAMP_APP}/lcn/StoreOrder.cpp
    ${BASECAMP_APP}/lcn/StoreOrderRunner.cpp
    ${BASECAMP_APP}/lcn/ModuleList.cpp
    ${BASECAMP_APP}/lcn/BuiltInGrants.cpp
    ${BASECAMP_APP}/lcn/UninstallOrder.cpp
    ${BASECAMP_APP}/lcn/WorkerThreads.cpp
    ${BASECAMP_APP}/lcn/GrantBuilder.cpp
    ${BASECAMP_APP}/lcn/SensitivePrompt.cpp
    ${BASECAMP_APP}/lcn/ViewPackageVerifier.cpp
    ${BASECAMP_APP}/lcn/LcnCoreRuntime.cpp
    ${BASECAMP_APP}/lcn/OfflineCatalogue.cpp
    ${BASECAMP_APP}/lcn/CatalogueOps.cpp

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
    ${BASECAMP_APP}/views/FilePick.h
    ${BASECAMP_APP}/views/FilePick.cpp

    ${BASECAMP_APP}/utils/BasecampAppMeta.cpp
    ${BASECAMP_APP}/utils/BuiltInApps.cpp
    ${BASECAMP_APP}/utils/CatalogueKey.cpp
    ${BASECAMP_APP}/utils/HostProfile.cpp
    ${BASECAMP_APP}/utils/InstallTrust.cpp
    ${BASECAMP_APP}/utils/InstalledIntegrity.cpp
    ${BASECAMP_APP}/utils/InstalledPlacement.cpp
    ${BASECAMP_APP}/utils/ManifestFile.cpp
    ${BASECAMP_APP}/utils/PublisherKeyring.cpp
    ${BASECAMP_APP}/utils/RevealInFileManager.cpp

    ${BASECAMP_APP}/AppsModel.cpp
    ${BASECAMP_APP}/ConfirmationQueue.cpp
    ${BASECAMP_APP}/CoreDependencyLoader.cpp
    ${BASECAMP_APP}/CoreModuleManager.cpp
    ${BASECAMP_APP}/InspectorArgs.cpp
    ${BASECAMP_APP}/IntentBridgeAdapter.cpp
    ${BASECAMP_APP}/IntentBroker.cpp
    ${BASECAMP_APP}/IntentChooserQueue.cpp
    ${BASECAMP_APP}/IntentRegistry.cpp
    ${BASECAMP_APP}/OfflineCatalogueController.cpp
    ${BASECAMP_APP}/MainUIBackend.cpp
    ${BASECAMP_APP}/dialogs/SheetGate.h
    ${BASECAMP_APP}/dialogs/SheetGate.cpp
    ${BASECAMP_APP}/ModuleCallFailure.cpp
    ${BASECAMP_APP}/ModuleInstanceModel.cpp
    ${BASECAMP_APP}/OnboardingState.cpp
    ${BASECAMP_APP}/PackageCoordinator.cpp
    ${BASECAMP_APP}/PluginLoader.cpp
    ${BASECAMP_APP}/QmlHotReload.cpp
    ${BASECAMP_APP}/RecentlyClosedStore.cpp
    ${BASECAMP_APP}/RepositorySource.cpp
    ${BASECAMP_APP}/ShellHostAdapter.cpp
    ${BASECAMP_APP}/ShellIntents.cpp
    ${BASECAMP_APP}/ClosedApps.cpp
    ${BASECAMP_APP}/UIPluginManager.cpp
    ${BASECAMP_APP}/UIPluginPresenter.cpp
    ${BASECAMP_APP}/UninstallPlan.cpp
    ${BASECAMP_APP}/intents/IntentsModuleHost.cpp
    ${BASECAMP_APP}/intents/IntentsEventFeed.cpp
    ${BASECAMP_APP}/links/LinkRequestCoordinator.cpp
    ${BASECAMP_APP}/links/LinkUrl.cpp
    ${BASECAMP_APP}/links/LinkUrlInbox.cpp

)

target_include_directories(phase5_e2e_test PRIVATE
    ${BASECAMP_APP}
    ${BASECAMP_APP}/interfaces
    ${BASECAMP_APP}/utils
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)

target_link_libraries(phase5_e2e_test PRIVATE
    LcnQt::guard_widgets
    ICU::i18n
    ICU::uc
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    Qt6::Network
    Qt6::Qml
    Qt6::QmlPrivate
    Qt6::GuiPrivate
    Qt6::Quick
    Qt6::QuickWidgets
    Qt6::QuickControls2
    Qt6::Test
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
)

# Q9 at the loader's level: PluginLoader's clock for its failed view-pairs reads, set by the test.
target_compile_definitions(phase5_e2e_test PRIVATE BASECAMP_PLUGIN_LOADER_TESTING=1)

add_test(NAME phase5_e2e_test COMMAND phase5_e2e_test)

# PluginLoader and UIPluginManager, and what they need.
set(VIEW_OWNER_SOURCES
    ${BASECAMP_APP}/lcn/BuiltInPairs.cpp
    ${BASECAMP_APP}/lcn/DaemonCtlClient.cpp
    ${BASECAMP_APP}/lcn/GrantBuilder.cpp
    ${BASECAMP_APP}/lcn/LcnCallClient.cpp
    ${BASECAMP_APP}/lcn/LcnCoreRuntime.cpp
    ${BASECAMP_APP}/lcn/ModuleList.cpp
    ${BASECAMP_APP}/lcn/ShellClient.cpp
    ${BASECAMP_APP}/lcn/ShortSocketDir.cpp
    ${BASECAMP_APP}/lcn/KeptState.cpp
    ${BASECAMP_APP}/lcn/StoreOrder.cpp
    ${BASECAMP_APP}/lcn/StoreOrderRunner.cpp
    ${BASECAMP_APP}/lcn/BuiltInGrants.cpp
    ${BASECAMP_APP}/lcn/UninstallOrder.cpp
    ${BASECAMP_APP}/lcn/ViewConnection.cpp
    ${BASECAMP_APP}/lcn/ViewPackageVerifier.cpp
    ${BASECAMP_APP}/lcn/ViewPairs.cpp
    ${BASECAMP_APP}/lcn/WorkerThreads.cpp

    ${BASECAMP_APP}/views/IViewSurfaceHost.h

    ${BASECAMP_APP}/utils/BasecampAppMeta.cpp
    ${BASECAMP_APP}/utils/BuiltInApps.cpp
    ${BASECAMP_APP}/utils/HostProfile.cpp
    ${BASECAMP_APP}/utils/InstallTrust.cpp
    ${BASECAMP_APP}/utils/InstalledIntegrity.cpp
    ${BASECAMP_APP}/utils/InstalledPlacement.cpp
    ${BASECAMP_APP}/utils/ManifestFile.cpp
    ${BASECAMP_APP}/utils/PublisherKeyring.cpp

    ${BASECAMP_APP}/AppsModel.cpp
    ${BASECAMP_APP}/CoreDependencyLoader.cpp
    ${BASECAMP_APP}/CoreModuleManager.cpp
    ${BASECAMP_APP}/InspectorArgs.cpp
    ${BASECAMP_APP}/IntentBridgeAdapter.cpp
    ${BASECAMP_APP}/IntentBroker.cpp
    ${BASECAMP_APP}/IntentRegistry.cpp
    ${BASECAMP_APP}/ModuleCallFailure.cpp
    ${BASECAMP_APP}/OnboardingState.cpp
    ${BASECAMP_APP}/PackageCoordinator.cpp
    ${BASECAMP_APP}/PluginLoader.cpp
    ${BASECAMP_APP}/RecentlyClosedStore.cpp
    ${BASECAMP_APP}/RepositorySource.cpp
    ${BASECAMP_APP}/ClosedApps.cpp
    ${BASECAMP_APP}/UIPluginManager.cpp
    ${BASECAMP_APP}/UninstallPlan.cpp
    ${BASECAMP_APP}/intents/IntentsEventFeed.cpp
    ${BASECAMP_APP}/intents/IntentsModuleHost.cpp
)

# Whose an app's open view is, as the shell module builds them, with a surface of the test's own (no
# daemon).
add_executable(surface_ownership_test
    surface_ownership_test.cpp
    ${VIEW_OWNER_SOURCES}
    ${BASECAMP_APP}/views/ViewHostConfinement.cpp
)
target_compile_definitions(surface_ownership_test PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
# The installed packages while the Package Manager does not answer.
add_executable(unread_packages_test
    unread_packages_test.cpp
    ${VIEW_OWNER_SOURCES}
    ${BASECAMP_APP}/views/ViewHostConfinement.cpp
)
target_compile_definitions(unread_packages_test PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
# An app whose backend does not start.
add_executable(failed_start_test
    failed_start_test.cpp
    ${VIEW_OWNER_SOURCES}
    ${BASECAMP_APP}/views/ViewHostConfinement.cpp
)
target_compile_definitions(failed_start_test PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
# An app whose tab is closed.
add_executable(closed_app_test
    closed_app_test.cpp
    ${VIEW_OWNER_SOURCES}
    ${BASECAMP_APP}/views/ViewHostConfinement.cpp
)
target_compile_definitions(closed_app_test PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
# What the shell asks a logosd that keeps the states of removed apps.
add_executable(kept_state_calls_test
    kept_state_calls_test.cpp
    ${VIEW_OWNER_SOURCES}
    ${BASECAMP_APP}/views/ViewHostConfinement.cpp
)
target_compile_definitions(kept_state_calls_test PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
# A request that ends while its sheet is open, and a logosd that says nothing, as the window has them.
get_target_property(WINDOW_SOURCES phase5_e2e_test SOURCES)
list(REMOVE_ITEM WINDOW_SOURCES phase5_e2e_test.cpp)
file(GLOB TRUSTED_DIALOG_SOURCES CONFIGURE_DEPENDS ${BASECAMP_APP}/dialogs/Trusted*.h ${BASECAMP_APP}/dialogs/Trusted*.cpp)
foreach(test request_end_test silent_logosd_test)
    add_executable(${test}
        ${test}.cpp
        ${WINDOW_SOURCES}
        ${TRUSTED_DIALOG_SOURCES}
        ${BASECAMP_APP}/dialogs/ConsentPromptDialog.cpp
        ${BASECAMP_APP}/dialogs/SecretInputWidget.cpp
    )
    target_compile_definitions(${test} PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
    target_include_directories(${test} PRIVATE "${LCN_QT_HOST_INCLUDE_DIR}")
endforeach()
set(VIEW_OWNER_TESTS surface_ownership_test unread_packages_test failed_start_test closed_app_test kept_state_calls_test request_end_test silent_logosd_test)

if(UNIX AND NOT APPLE)
    # The same in the older start, with its real surface and a script in the view host's place. The test
    # answers viewHostProbe() itself: ViewHostConfinement.cpp says that no view host can run [G1321].
    find_package(Qt6 REQUIRED COMPONENTS WaylandCompositor)
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(WAYLAND_SERVER REQUIRED IMPORTED_TARGET wayland-server)
    add_executable(view_host_failure_test
        view_host_failure_test.cpp
        ${VIEW_OWNER_SOURCES}
        ${BASECAMP_APP}/QmlHotReload.cpp
        ${BASECAMP_APP}/views/FilePick.cpp
        ${BASECAMP_APP}/views/HostControlFrames.cpp
        ${BASECAMP_APP}/views/InProcessQmlSurface.cpp
        ${BASECAMP_APP}/views/ShellFileFrames.cpp
        ${BASECAMP_APP}/views/ShellPromptDialog.cpp
        ${BASECAMP_APP}/views/ShellViewHost.cpp
        ${BASECAMP_APP}/views/ViewHostEnvironment.cpp
        ${BASECAMP_APP}/views/WaylandProcessQmlSurface.cpp
    )
    target_compile_definitions(view_host_failure_test PRIVATE
        LOGOS_MOCK_BACKEND=1 LOGOS_HAS_WAYLAND_COMPOSITOR=1 BASECAMP_VIEW_HOST_TESTING=1)
    target_link_libraries(view_host_failure_test PRIVATE Qt6::WaylandCompositor PkgConfig::WAYLAND_SERVER)
    list(APPEND VIEW_OWNER_TESTS view_host_failure_test)
endif()

foreach(test ${VIEW_OWNER_TESTS})
    target_include_directories(${test} PRIVATE $<TARGET_PROPERTY:phase5_e2e_test,INCLUDE_DIRECTORIES>)
    target_link_libraries(${test} PRIVATE $<TARGET_PROPERTY:phase5_e2e_test,LINK_LIBRARIES>)
    add_test(NAME ${test} COMMAND ${test})
endforeach()

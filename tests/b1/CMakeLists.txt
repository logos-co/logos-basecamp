cmake_minimum_required(VERSION 3.24)
project(basecamp_b1_unit_tests LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_AUTOMOC ON)

# Never strip `assert()` in Release builds — B1 unit tests rely on `<cassert>`.
add_compile_options(-UNDEBUG)

enable_testing()

find_package(Qt6 COMPONENTS Core Gui GuiPrivate Widgets Quick Qml QuickControls2 Network REQUIRED)
find_package(LcnQtGuard CONFIG REQUIRED)
find_package(LcnRouteKeeper CONFIG REQUIRED)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)

set(LCN_STUBCHECK_DIR "" CACHE PATH "Prefix holding liblcn_stubcheck.a, liblcn_viewstub.a, liblcn_blake3.a")
set(LCN_VIEW_KIT_DIR "" CACHE PATH "Prefix holding liblcn_view_kit_core.a and include/lcn/view_kit/")
set(LCN_QT_HOST_INCLUDE_DIR "" CACHE PATH "Prefix holding include/lcn/trusted_qt_host.h")
set(LCN_ROUTE_KEEPER_TESTS "" CACHE PATH "qt-host's route-keeper/tests (mock_runtime.hpp); empty: tst_shell_routes is not built")

find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 PATHS "${LCN_STUBCHECK_DIR}/lib" NO_DEFAULT_PATH REQUIRED)
find_library(LCN_VIEW_KIT_CORE_LIB NAMES lcn_view_kit_core PATHS "${LCN_VIEW_KIT_DIR}/lib" NO_DEFAULT_PATH REQUIRED)

find_package(LcnQtEmbed CONFIG REQUIRED)
set(B1_EMBED_LIBS LcnQt::embed)
set(B1_EMBED_SOURCES "")
if(UNIX AND NOT APPLE)
    list(APPEND B1_EMBED_SOURCES
        ../../app/views/FormAViewManager.h
        ../../app/views/FormAViewManager.cpp
    )
endif()

# 1. tst_link_activation (pure C++, zero Qt!)
add_executable(tst_link_activation
    tst_link_activation.cpp
    ../../launcher/DaemonConfigBuilder.h
    ../../launcher/DaemonConfigBuilder.cpp
    ../../launcher/LinkDelivery.h
    ../../launcher/LinkDelivery.cpp
    ../../launcher/OwnDaemon.cpp
    ../../launcher/Progress.cpp
    ../../app/lcn/DaemonCtlClient.h
    ../../app/lcn/DaemonCtlClient.cpp
)
target_include_directories(tst_link_activation PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
)
target_link_libraries(tst_link_activation PRIVATE LogosSdk::sdk)
if(WIN32)
    target_link_libraries(tst_link_activation PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_link_activation COMMAND tst_link_activation)

# 1a. tst_session_renewal: what a start makes of a session that exists (pure C++, no logosd)
add_executable(tst_session_renewal
    tst_session_renewal.cpp
    ../../launcher/DaemonConfigBuilder.cpp
    ../../launcher/LinkDelivery.cpp
    ../../launcher/OwnDaemon.cpp
    ../../launcher/Progress.cpp
    ../../launcher/OwnRules.cpp
    ../../launcher/OwnRulesReader.cpp
    ../../launcher/FileLock.cpp
    ../../launcher/RenewSession.cpp
    ../../launcher/SessionRenewal.cpp
    ../../app/lcn/DaemonCtlClient.cpp
    ../../app/lcn/OwnRulesFiles.cpp
)
file(STRINGS ../../contracts/generated/consent_prompt.root PRESENT_CONSENT_ROOT LIMIT_COUNT 1)
target_compile_definitions(tst_session_renewal PRIVATE PRESENT_CONSENT_ROOT="${PRESENT_CONSENT_ROOT}")
target_include_directories(tst_session_renewal PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
)
target_link_libraries(tst_session_renewal PRIVATE LogosSdk::sdk)
if(WIN32)
    target_link_libraries(tst_session_renewal PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_session_renewal COMMAND tst_session_renewal)

# 1a'. tst_launcher_parts: small parts that a whole start does not show (pure C++)
add_executable(tst_launcher_parts tst_launcher_parts.cpp ../../launcher/OwnFolder.cpp ../../launcher/SystemText.cpp)
target_include_directories(tst_launcher_parts PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher")
if(WIN32)
    # With the core's own check of folders, as the launcher has it [G1480]
    set(LCN_CORE_IO_DIR "" CACHE PATH "The core's src/logos_core/transport/io")
    target_sources(tst_launcher_parts PRIVATE ../../launcher/OwnPlace.cpp "${LCN_CORE_IO_DIR}/sock_win.c")
    set_source_files_properties("${LCN_CORE_IO_DIR}/sock_win.c" PROPERTIES COMPILE_OPTIONS "-w")
    target_include_directories(tst_launcher_parts SYSTEM PRIVATE "${LCN_CORE_IO_DIR}")
    target_link_libraries(tst_launcher_parts PRIVATE ws2_32 advapi32 version)
endif()
add_test(NAME tst_launcher_parts COMMAND tst_launcher_parts)

# 1a''. tst_still_starting: what a start that waits goes by, and the window in which it says so (pure C++, no logosd)
add_executable(tst_still_starting
    tst_still_starting.cpp
    ../../launcher/FileLock.cpp
    ../../launcher/LinkDelivery.cpp
    ../../launcher/OwnDaemon.cpp
    ../../launcher/Progress.cpp
    ../../launcher/StartupNotice.cpp
    ../../launcher/StillStarting.cpp
    ../../launcher/SystemText.cpp
    ../../app/lcn/DaemonCtlClient.cpp
)
target_include_directories(tst_still_starting PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
)
find_package(Threads REQUIRED)
target_link_libraries(tst_still_starting PRIVATE LogosSdk::sdk Threads::Threads)
if(WIN32)
    # With the launcher's manifest: its window is one of the common controls 6.
    enable_language(RC)
    target_sources(tst_still_starting PRIVATE ../../launcher/Utf8Program.rc)
    target_compile_definitions(tst_still_starting PRIVATE BASECAMP_COMMON_CONTROLS)
    target_link_libraries(tst_still_starting PRIVATE ws2_32 advapi32 bcrypt shell32 user32)
elseif(APPLE)
    enable_language(OBJCXX)
    target_sources(tst_still_starting PRIVATE ../../launcher/macos_launcher.mm tst_still_starting_mac.mm)
    target_link_libraries(tst_still_starting PRIVATE "-framework AppKit" "-framework Carbon")
endif()
add_test(NAME tst_still_starting COMMAND tst_still_starting)

# 1b. tst_own_rules: the person's own access rules when apps come and go (pure C++)
add_executable(tst_own_rules tst_own_rules.cpp ../../launcher/OwnRules.cpp ../../app/lcn/OwnRulesFiles.cpp)
target_include_directories(tst_own_rules PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
)
target_link_libraries(tst_own_rules PRIVATE LogosSdk::sdk)
if(WIN32)
    target_link_libraries(tst_own_rules PRIVATE advapi32 bcrypt)
endif()
add_test(NAME tst_own_rules COMMAND tst_own_rules)

# 1c. tst_own_rules_reader: how the launcher asks the reader of own-changes, and the files that launcher and shell share
add_executable(tst_own_rules_reader
    tst_own_rules_reader.cpp
    ../../launcher/DaemonConfigBuilder.cpp
    ../../launcher/LinkDelivery.cpp
    ../../launcher/OwnDaemon.cpp
    ../../launcher/Progress.cpp
    ../../launcher/OwnRules.cpp
    ../../launcher/OwnRulesReader.cpp
    ../../launcher/SessionRenewal.cpp
    ../../app/lcn/DaemonCtlClient.cpp
    ../../app/lcn/OwnRulesFiles.cpp
)
target_include_directories(tst_own_rules_reader PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
)
target_link_libraries(tst_own_rules_reader PRIVATE LogosSdk::sdk)
if(WIN32)
    target_link_libraries(tst_own_rules_reader PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_own_rules_reader COMMAND tst_own_rules_reader)

# 1d. tst_known_apps: the apps that the shell knows, and which one it does not start (pure C++)
add_executable(tst_known_apps tst_known_apps.cpp ../../app/lcn/KnownApps.cpp ../../app/lcn/OwnRulesFiles.cpp ../../app/lcn/ReopenApp.cpp)
target_include_directories(tst_known_apps PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
target_link_libraries(tst_known_apps PRIVATE LogosSdk::sdk)
if(WIN32)
    target_link_libraries(tst_known_apps PRIVATE advapi32 bcrypt)
endif()
add_test(NAME tst_known_apps COMMAND tst_known_apps)

# 1e. tst_own_rules_news: the same in the shell, with the words, and what the window is told
add_executable(tst_own_rules_news
    tst_own_rules_news.cpp
    ../../app/lcn/DaemonCtlClient.cpp
    ../../app/lcn/KnownApps.cpp
    ../../app/lcn/ModuleList.cpp
    ../../app/lcn/OwnRulesFiles.cpp
    ../../app/lcn/OwnRulesNews.cpp
    ../../app/lcn/WorkerThreads.cpp
    ../../shell/Mailbox.h
    ../../shell/RuntimeLane.h
    ../../shell/RuntimeLane.cpp
    ../../shell/ShellRoutes.h
    ../../shell/ShellRoutes.cpp
    ../../shell/ShellRuntimeAdapter.h
    ../../shell/ShellRuntimeAdapter.cpp
)
target_include_directories(tst_own_rules_news PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../shell"
)
target_link_libraries(tst_own_rules_news PRIVATE Lcn::route_keeper LogosSdk::sdk Qt6::Core)
if(WIN32)
    target_link_libraries(tst_own_rules_news PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_own_rules_news COMMAND tst_own_rules_news)

# 1f. tst_late_logosd: the shell's client of logosd when logosd's first answer comes late
add_executable(tst_late_logosd
    tst_late_logosd.cpp
    ../../app/lcn/BuiltInGrants.cpp
    ../../app/lcn/BuiltInPairs.cpp
    ../../app/lcn/DaemonCtlClient.cpp
    ../../app/lcn/GrantBuilder.cpp
    ../../app/lcn/LcnCallClient.cpp
    ../../app/lcn/LcnCoreRuntime.h
    ../../app/lcn/LcnCoreRuntime.cpp
    ../../app/lcn/ModuleList.cpp
    ../../app/lcn/ShellClient.cpp
    ../../app/lcn/ShortSocketDir.cpp
    ../../app/lcn/KeptState.cpp
    ../../app/lcn/StoreOrder.cpp
    ../../app/lcn/UninstallOrder.cpp
    ../../app/lcn/ViewConnection.cpp
    ../../app/lcn/ViewPackageVerifier.cpp
    ../../app/lcn/ViewPairs.cpp
    ../../app/lcn/WorkerThreads.cpp
    ../../app/utils/BasecampAppMeta.cpp
    ../../app/views/ViewHostConfinement.cpp
)
target_compile_definitions(tst_late_logosd PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
target_include_directories(tst_late_logosd PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app/interfaces"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app/utils"
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)
target_link_libraries(tst_late_logosd PRIVATE
    Qt6::Core
    Qt6::Network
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
if(WIN32)
    target_link_libraries(tst_late_logosd PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_late_logosd COMMAND tst_late_logosd)

# 2. tst_consent_prompt (Qt Widgets + SecretInputWidget + ConsentPromptService)
add_executable(tst_consent_prompt
    tst_consent_prompt.cpp
    ../../app/dialogs/TrustedDialogUtil.h
    ../../app/dialogs/TrustedDialogUtil.cpp
    ../../app/dialogs/SecretInputWidget.h
    ../../app/dialogs/SecretInputWidget.cpp
    ../../app/dialogs/ConsentPromptDialog.h
    ../../app/dialogs/ConsentPromptDialog.cpp
    ../../app/dialogs/SheetGate.h
    ../../app/dialogs/SheetGate.cpp
    ../../app/lcn/ConsentPromptService.h
    ../../app/lcn/ConsentPromptService.cpp
)
target_compile_definitions(tst_consent_prompt PRIVATE LOGOS_BASECAMP_SHELL_MODULE=1)
target_include_directories(tst_consent_prompt PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${LCN_QT_HOST_INCLUDE_DIR}"
)
target_link_libraries(tst_consent_prompt PRIVATE
    LcnQt::guard_headers
    LogosSdk::sdk
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
add_test(NAME tst_consent_prompt COMMAND tst_consent_prompt)

# 2b. tst_sheet_gate [G1483] (SheetGate + ConsentPromptService + HidingDialog + QuitFailedDialog, and no dialog in the sources that goes past the gate)
find_package(Qt6 COMPONENTS Test REQUIRED)
add_executable(tst_sheet_gate
    tst_sheet_gate.cpp
    ../../app/dialogs/TrustedDialogUtil.h
    ../../app/dialogs/TrustedDialogUtil.cpp
    ../../app/dialogs/SecretInputWidget.h
    ../../app/dialogs/SecretInputWidget.cpp
    ../../app/dialogs/ConsentPromptDialog.h
    ../../app/dialogs/ConsentPromptDialog.cpp
    ../../app/dialogs/HidingDialog.h
    ../../app/dialogs/HidingDialog.cpp
    ../../app/dialogs/QuitFailedDialog.h
    ../../app/dialogs/QuitFailedDialog.cpp
    ../../app/dialogs/SheetGate.h
    ../../app/dialogs/SheetGate.cpp
    ../../app/lcn/ConsentPromptService.h
    ../../app/lcn/ConsentPromptService.cpp
)
target_include_directories(tst_sheet_gate PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${LCN_QT_HOST_INCLUDE_DIR}"
)
target_link_libraries(tst_sheet_gate PRIVATE
    LcnQt::guard_headers
    LogosSdk::sdk
    Qt6::Core
    Qt6::Gui
    Qt6::Test
    Qt6::Widgets
)
add_test(NAME tst_sheet_gate COMMAND tst_sheet_gate)

# 3. tst_trusted_dialogs (all 6 Widgets dialogs + FormACompositor focus revocation + OverlayDialogs check)
add_executable(tst_trusted_dialogs
    tst_trusted_dialogs.cpp
    ../../app/dialogs/TrustedDialogUtil.h
    ../../app/dialogs/TrustedDialogUtil.cpp
    ../../app/dialogs/SecretInputWidget.h
    ../../app/dialogs/SecretInputWidget.cpp
    ../../app/dialogs/ConsentPromptDialog.h
    ../../app/dialogs/ConsentPromptDialog.cpp
    ../../app/dialogs/TrustedInstallDialog.h
    ../../app/dialogs/TrustedInstallDialog.cpp
    ../../app/lcn/KeptState.h
    ../../app/lcn/KeptState.cpp
    ../../app/dialogs/TrustedUninstallDialog.h
    ../../app/dialogs/TrustedUninstallDialog.cpp
    ../../app/dialogs/TrustedIntentChooserDialog.h
    ../../app/dialogs/TrustedIntentChooserDialog.cpp
    ../../app/dialogs/TrustedApprovalDialog.h
    ../../app/dialogs/TrustedApprovalDialog.cpp
    ../../app/dialogs/TrustedNoticeDialog.h
    ../../app/dialogs/TrustedNoticeDialog.cpp
    ../../app/dialogs/TrustedCatalogueDialog.h
    ../../app/dialogs/TrustedCatalogueDialog.cpp
    ../../app/dialogs/WindowRestartDialog.h
    ../../app/dialogs/WindowRestartDialog.cpp
    ${B1_EMBED_SOURCES}
)
target_include_directories(tst_trusted_dialogs PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../launcher"
    "${LCN_QT_HOST_INCLUDE_DIR}"
)
target_link_libraries(tst_trusted_dialogs PRIVATE
    LcnQt::guard_headers
    LogosSdk::sdk
    ${B1_EMBED_LIBS}
    Qt6::Core
    Qt6::Gui
    Qt6::GuiPrivate   # QWindowSystemInterface: a press as a window system queues it
    Qt6::Widgets
)
add_test(NAME tst_trusted_dialogs COMMAND tst_trusted_dialogs)
# Freed memory is overwritten (glibc, macOS).
set_tests_properties(tst_trusted_dialogs PROPERTIES ENVIRONMENT "MALLOC_PERTURB_=165;MallocScribble=1")

# 3b. tst_store_order: tests/store_order_test.cpp for Windows. On Linux and macOS it is one of nix/unit-tests.nix's programs.
if(WIN32)
    find_package(Qt6 COMPONENTS Test REQUIRED)
    add_executable(tst_store_order ../store_order_test.cpp
        ../../app/lcn/KeptState.cpp ../../app/lcn/StoreOrder.cpp ../../app/lcn/StoreOrderRunner.cpp ../../app/lcn/UninstallOrder.cpp
        ../../app/lcn/WorkerThreads.cpp)
    target_include_directories(tst_store_order PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
    target_link_libraries(tst_store_order PRIVATE Qt6::Core Qt6::Test LogosSdkQt::qt)
endif()

# 3c. Which app is in front, and which part of the window has the keyboard, for Windows: tests/workspace_area_test.cpp,
# tests/window_parts_test.cpp and tests/plan_guards_test.cpp, as 3b.
if(WIN32)
    find_package(Qt6 COMPONENTS QuickWidgets REQUIRED)
    find_package(LogosDesignSystem CONFIG REQUIRED)
    add_executable(tst_workspace_area ../workspace_area_test.cpp ../../src/WorkspaceArea.cpp ../../src/ShellDevQml.cpp)
    target_include_directories(tst_workspace_area PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../src" "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
    target_link_libraries(tst_workspace_area PRIVATE Qt6::Widgets Qt6::Quick Qt6::QuickWidgets Qt6::Test LcnQt::guard_widgets
        Logos::DesignSystem)
    # The picture of a tab whose app has none, as in tests/CMakeLists.txt.
    qt_add_resources(tst_workspace_area neutral_icon PREFIX /qt/qml/Basecamp/Icons/Basecamp/Icons
        BASE "${CMAKE_CURRENT_SOURCE_DIR}/../../src/Basecamp/Icons" FILES "${CMAKE_CURRENT_SOURCE_DIR}/../../src/Basecamp/Icons/module.svg")
    add_executable(tst_window_parts ../window_parts_test.cpp ../../src/WindowParts.cpp ../../src/WorkspaceArea.cpp ../../src/ShellDevQml.cpp)
    target_include_directories(tst_window_parts PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../src" "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
    target_link_libraries(tst_window_parts PRIVATE Qt6::Widgets Qt6::Quick Qt6::QuickWidgets Qt6::Test LcnQt::guard_widgets
        Logos::DesignSystem)
    add_executable(tst_plan_guards ../plan_guards_test.cpp)
    target_include_directories(tst_plan_guards PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/../../app")
    target_link_libraries(tst_plan_guards PRIVATE Qt6::Core Qt6::Test)
endif()

# 4. tst_view_verifier (pre-write Q5 package verification + StoreOrder zero-writes check)
add_executable(tst_view_verifier
    tst_view_verifier.cpp
    ../../app/lcn/ViewPackageVerifier.h
    ../../app/lcn/ViewPackageVerifier.cpp
    ../../app/lcn/KeptState.h
    ../../app/lcn/KeptState.cpp
    ../../app/lcn/StoreOrder.h
    ../../app/lcn/StoreOrder.cpp
    ../../app/lcn/UninstallOrder.cpp
    ../../app/lcn/WorkerThreads.cpp
)
target_include_directories(tst_view_verifier PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${LCN_STUBCHECK_DIR}/include"
    "${LCN_VIEW_KIT_DIR}/include"
)
target_link_libraries(tst_view_verifier PRIVATE
    LogosSdk::sdk
    BasecampInstaller::core
    "${LCN_VIEW_KIT_CORE_LIB}"
    "${LCN_STUBCHECK_LIB}"
    "${LCN_VIEWSTUB_LIB}"
    "${LCN_BLAKE3_LIB}"
    Qt6::Core
)
add_test(NAME tst_view_verifier COMMAND tst_view_verifier)

# 5. tst_shell_qml_compliance (static AllowedQtModules scan + runtime RefusedModulesInterceptor)
add_executable(tst_shell_qml_compliance
    tst_shell_qml_compliance.cpp
)
target_include_directories(tst_shell_qml_compliance PRIVATE
    "${LCN_VIEW_KIT_DIR}/include"
)
target_link_libraries(tst_shell_qml_compliance PRIVATE
    LcnQt::guard
    "${LCN_VIEW_KIT_CORE_LIB}"
    Qt6::Core
    Qt6::Gui
    Qt6::Qml
    Qt6::Quick
    Qt6::QuickControls2
)
add_test(NAME tst_shell_qml_compliance COMMAND tst_shell_qml_compliance)

# 6. [B1-B, Q4, O15, NC-B1-9, B1B-R1] tst_form_b_trusted_dialog (WindowRestartDialog, SharedWindowOpening.h + Form B
#    shortcut isolation with real LcnQt::guard_widgets + FormBViewManager G1109 withdraw +
#    ShellRuntimeAdapter Managed vs External Form B Quit wire verification)
add_executable(tst_form_b_trusted_dialog
    tst_form_b_trusted_dialog.cpp
    ../../app/dialogs/TrustedDialogUtil.h
    ../../app/dialogs/TrustedDialogUtil.cpp
    ../../app/dialogs/WindowRestartDialog.h
    ../../app/dialogs/WindowRestartDialog.cpp
    ../../app/views/FormBViewManager.h
    ../../app/views/FormBViewManager.cpp
    ../../app/lcn/DaemonCtlClient.h
    ../../app/lcn/DaemonCtlClient.cpp
    ../../app/lcn/ModuleList.h
    ../../app/lcn/ModuleList.cpp
    ../../app/lcn/WorkerThreads.h
    ../../app/lcn/WorkerThreads.cpp
    ../../shell/Mailbox.h
    ../../shell/RuntimeLane.h
    ../../shell/RuntimeLane.cpp
    ../../shell/ShellRoutes.h
    ../../shell/ShellRoutes.cpp
    ../../shell/ShellRuntimeAdapter.h
    ../../shell/ShellRuntimeAdapter.cpp
)
target_include_directories(tst_form_b_trusted_dialog PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../shell"
    "${LCN_QT_HOST_INCLUDE_DIR}"
)
target_link_libraries(tst_form_b_trusted_dialog PRIVATE
    LcnQt::guard_widgets
    LcnQt::embed
    Lcn::route_keeper
    LogosSdk::sdk
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
if(WIN32)
    target_link_libraries(tst_form_b_trusted_dialog PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_form_b_trusted_dialog COMMAND tst_form_b_trusted_dialog)

# 7. tst_window_end (the end of the shell's window: what the window was given is freed once, and only
#    after the window; Form A, Form B, Form B while a nested event loop is open, and no window)
add_executable(tst_window_end
    tst_window_end.cpp
    ../../shell/WindowEnd.h
    ../../app/views/FormBViewManager.h
    ../../app/views/FormBViewManager.cpp
    ../../app/lcn/WorkerThreads.h
    ../../app/lcn/WorkerThreads.cpp
)
target_include_directories(tst_window_end PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../shell"
    "${LCN_QT_HOST_INCLUDE_DIR}"
)
target_link_libraries(tst_window_end PRIVATE
    LcnQt::guard_headers
    LcnQt::embed
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
)
add_test(NAME tst_window_end COMMAND tst_window_end)

# 7b. tst_late_stop (what is stopped when an app's view has ended, and an app that opens again: over a Runtime that is played)
add_executable(tst_late_stop
    tst_late_stop.cpp
    ../support/PlayedRuntimeControl.h
    ../../app/lcn/DaemonCtlClient.cpp
    ../../app/lcn/LateStop.h
    ../../app/lcn/ModuleList.cpp
    ../../app/lcn/WorkerThreads.cpp
    ../../shell/Mailbox.h
    ../../shell/RuntimeLane.h
    ../../shell/RuntimeLane.cpp
    ../../shell/ShellRoutes.h
    ../../shell/ShellRoutes.cpp
    ../../shell/ShellRuntimeAdapter.h
    ../../shell/ShellRuntimeAdapter.cpp
    ../../shell/ViewRun.h
    ../../shell/ViewRun.cpp
)
target_include_directories(tst_late_stop PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../shell"
)
target_link_libraries(tst_late_stop PRIVATE Lcn::route_keeper LogosSdk::sdk Qt6::Core)
if(WIN32)
    target_link_libraries(tst_late_stop PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_late_stop COMMAND tst_late_stop)

# 7c. tst_runtime_lane (the shell's calls while logosd stands still: over a Runtime and a logosd that are played)
add_executable(tst_runtime_lane
    tst_runtime_lane.cpp
    ../support/PlayedLogosd.h
    ../support/PlayedRuntimeControl.h
    ../../app/lcn/DaemonCtlClient.cpp
    ../../app/lcn/ModuleList.cpp
    ../../app/lcn/WorkerThreads.cpp
    ../../shell/Mailbox.h
    ../../shell/RuntimeLane.h
    ../../shell/RuntimeLane.cpp
    ../../shell/ShellRoutes.h
    ../../shell/ShellRoutes.cpp
    ../../shell/ShellRuntimeAdapter.h
    ../../shell/ShellRuntimeAdapter.cpp
)
target_include_directories(tst_runtime_lane PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
    "${CMAKE_CURRENT_SOURCE_DIR}/../../shell"
)
target_link_libraries(tst_runtime_lane PRIVATE Lcn::route_keeper LogosSdk::sdk Qt6::Core)
if(WIN32)
    target_link_libraries(tst_runtime_lane PRIVATE ws2_32 advapi32 bcrypt)
endif()
add_test(NAME tst_runtime_lane COMMAND tst_runtime_lane)

# 8. tst_shell_routes (what the shell keeps open at its Runtime: over a Runtime that is played)
if(LCN_ROUTE_KEEPER_TESTS)
    add_executable(tst_shell_routes
        tst_shell_routes.cpp
        ../../shell/Mailbox.h
        ../../shell/RuntimeLane.h
        ../../shell/RuntimeLane.cpp
        ../../shell/ShellRoutes.h
        ../../shell/ShellRoutes.cpp
        ../../app/lcn/WorkerThreads.h
        ../../app/lcn/WorkerThreads.cpp
    )
    target_include_directories(tst_shell_routes PRIVATE
        "${CMAKE_CURRENT_SOURCE_DIR}/../../app"
        "${CMAKE_CURRENT_SOURCE_DIR}/../../shell"
        "${LCN_ROUTE_KEEPER_TESTS}"
    )
    target_link_libraries(tst_shell_routes PRIVATE Lcn::route_keeper LogosSdk::sdk Qt6::Core)
    add_test(NAME tst_shell_routes COMMAND tst_shell_routes)
endif()

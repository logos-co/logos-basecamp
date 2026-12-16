cmake_minimum_required(VERSION 3.16)
project(LogosBasecampSandboxTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Qml Quick Network Test)
find_package(Qt6 REQUIRED COMPONENTS QmlPrivate)
# GuiPrivate: tst_qml_sandbox enters a drag where the platform does (qpa/qwindowsysteminterface.h).
find_package(Qt6 REQUIRED COMPONENTS GuiPrivate)

enable_testing()

# Path to the production basecamp sources under test. The test links the real
# sandbox code (QmlSandbox + the restricted/ helpers) so it exercises exactly
# what PluginLoader::loadQmlView runs — no re-implementation.
set(BASECAMP_SRC "${CMAKE_CURRENT_SOURCE_DIR}/../../app")

# ---- The "evil" Qt QML plugin (attacker payload) -------------------------
# A genuine Qt plugin with valid metadata so Qt will dlopen() it when a qmldir
# 'plugin' directive resolves to it. Its constructor writes a sentinel file.
add_library(evil_plugin MODULE evil_plugin/evil_plugin.cpp)
target_link_libraries(evil_plugin PRIVATE Qt6::Core Qt6::Qml)
set_target_properties(evil_plugin PROPERTIES
    PREFIX "lib"
    LIBRARY_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/evil")
if(APPLE)
    set_target_properties(evil_plugin PROPERTIES SUFFIX ".so") # match Qt unix suffix probing
endif()

# Resolve the final plugin path for the test to copy into attacker dirs.
set(EVIL_PLUGIN_PATH "${CMAKE_CURRENT_BINARY_DIR}/evil/libevil_plugin.so")

# ---- The regression test -------------------------------------------------
add_executable(tst_qml_sandbox
    tst_qml_sandbox.cpp
    ${BASECAMP_SRC}/restricted/QmlSandbox.cpp
    ${BASECAMP_SRC}/restricted/ViewConsoleFrames.cpp
    ${BASECAMP_SRC}/restricted/ViewLog.cpp
    ${BASECAMP_SRC}/restricted/SandboxImages.cpp
    ${BASECAMP_SRC}/restricted/SandboxImages.h
    ${BASECAMP_SRC}/restricted/RestrictedUrlInterceptor.cpp
    ${BASECAMP_SRC}/restricted/DenyAllNAMFactory.cpp
    ${BASECAMP_SRC}/restricted/DenyAllNetworkAccessManager.cpp
    ${BASECAMP_SRC}/restricted/DenyAllReply.cpp
    ${BASECAMP_SRC}/restricted/SandboxLogging.cpp
    ${BASECAMP_SRC}/restricted/QmlOpenUrlRefusal.cpp
)
# The one list (F10): the view runtime's header-only, Qt-free logos/qt/view/qml_imports.hpp, and
# logos-qml-check (T1), which reads it too.
set(LOGOS_VIEW_SDK_INCLUDE "" CACHE PATH "The view runtime's include dir")
set(LOGOS_QML_CHECK "" CACHE FILEPATH "The view runtime's logos-qml-check")
if(NOT LOGOS_VIEW_SDK_INCLUDE OR NOT LOGOS_QML_CHECK)
    find_package(LogosViewModuleRuntime CONFIG REQUIRED)
    if(NOT LOGOS_VIEW_SDK_INCLUDE)
        set(LOGOS_VIEW_SDK_INCLUDE "${LOGOS_VIEW_MODULE_RUNTIME_INCLUDE_DIR}")
    endif()
    if(NOT LOGOS_QML_CHECK)
        get_filename_component(LOGOS_QML_CHECK "${LOGOS_QT_GEN}" DIRECTORY)
        set(LOGOS_QML_CHECK "${LOGOS_QML_CHECK}/logos-qml-check")
    endif()
endif()
target_include_directories(tst_qml_sandbox PRIVATE ${BASECAMP_SRC} ${LOGOS_VIEW_SDK_INCLUDE})
target_compile_definitions(tst_qml_sandbox PRIVATE
    EVIL_PLUGIN_PATH="${EVIL_PLUGIN_PATH}"
    EVIL_APP_DIR="${CMAKE_CURRENT_SOURCE_DIR}/evil_app"
    BASECAMP_REPO_DIR="${CMAKE_CURRENT_SOURCE_DIR}/../.."
    LOGOS_QML_CHECK="${LOGOS_QML_CHECK}")
target_link_libraries(tst_qml_sandbox PRIVATE
    Qt6::Core Qt6::GuiPrivate Qt6::Qml Qt6::QmlPrivate Qt6::Quick Qt6::Network Qt6::Test)
add_dependencies(tst_qml_sandbox evil_plugin)

# ---- The design system in a view's sandbox (tst_logos_reach.cpp) ----------
# Its own executable: it links the design system's static QML plugins as the shell does, and a module
# the process has registered is imported without its qmldir being read, which would change what
# tst_qml_sandbox's slots measure.
find_package(LogosDesignSystem CONFIG REQUIRED)
find_package(Qt6 REQUIRED COMPONENTS QuickControls2)
add_executable(tst_logos_reach
    tst_logos_reach.cpp
    ${BASECAMP_SRC}/restricted/QmlSandbox.cpp
    ${BASECAMP_SRC}/restricted/ViewConsoleFrames.cpp
    ${BASECAMP_SRC}/restricted/ViewLog.cpp
    ${BASECAMP_SRC}/restricted/SandboxImages.cpp
    ${BASECAMP_SRC}/restricted/SandboxImages.h
    ${BASECAMP_SRC}/restricted/RestrictedUrlInterceptor.cpp
    ${BASECAMP_SRC}/restricted/DenyAllNAMFactory.cpp
    ${BASECAMP_SRC}/restricted/DenyAllNetworkAccessManager.cpp
    ${BASECAMP_SRC}/restricted/DenyAllReply.cpp
    ${BASECAMP_SRC}/restricted/SandboxLogging.cpp
)
target_include_directories(tst_logos_reach PRIVATE ${BASECAMP_SRC} ${LOGOS_VIEW_SDK_INCLUDE})
target_compile_definitions(tst_logos_reach PRIVATE EVIL_APP_DIR="${CMAKE_CURRENT_SOURCE_DIR}/evil_app")
target_link_libraries(tst_logos_reach PRIVATE
    Qt6::Core Qt6::Qml Qt6::QmlPrivate Qt6::Quick Qt6::QuickControls2 Qt6::Network Qt6::Test Logos::DesignSystem)
qt_import_qml_plugins(tst_logos_reach)
foreach(slot
    aPlantedViewReachesNothingThroughLogosTypes
    theLogosProbeReachesUnsandboxed
    theProbeCoversEveryUrlPropertyOfTheDesignSystem
    anAppTreesLogosFoldersDoNotAnswer)
  add_test(NAME logos_reach.${slot} COMMAND tst_logos_reach ${slot})
  set_tests_properties(logos_reach.${slot} PROPERTIES ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()

# Register each test slot as its OWN ctest case (separate process). Qt caches
# loaded QML plugins process-wide (modulesForWhichPluginsHaveBeenLoaded), so
# running every slot in one process could let an earlier load mask a later
# escape. One process per slot guarantees each assertion stands alone. (Test
# modules also use unique names as a second layer of defense.)
foreach(slot
    evilPluginReallyExecutes_whenUnsandboxed
    sandboxBlocksNativePlugin_relativePath
    sandboxBlocksNativePlugin_absolutePath
    sandboxAllowsPureQmlModule
    sandboxBlocksNativePlugin_unicodeSpaces
    sandboxBlocksNativePlugin_linkedQmldir
    sandboxSearchesPluginsOnlyBesideQmldir
    sandboxAllowsQmldirWithoutPlugin
    sandboxDeniesNetworkAccess
    sandboxDeniesFileSchemeNetworkRequest
    sandboxBlocksRemoteSchemeUrl
    sandboxBlocksFileOutsideRoots
    sandboxAllowsFileUnderInstallDir
    sandboxPassesThroughNonExistentProbe
    sandboxShadowsSharedLogosModules
    sandboxAllowsQrcScheme
    sandboxRefusesQtModulesOffTheList
    qtModuleFixturesLoadUnsandboxed
    sandboxBlocksQtModuleCreatedFromString
    sandboxAllowsQtImportsAppsUse
    xmlListModelIsOffTheExactList
    workerScriptIsHeldByTheInterceptorNotTheList
    aViewsWindowsRefuseDrops
    sandboxSupportsScopedInMemoryImages
    sandboxClampsRequestedSize
    sandboxDecodesAtDisplaySizeAndTurnsPhotosUpright
    sandboxEnforcesBudgetsAndRelease
    sandboxKeepsCompressedBytesAfterEviction
    sandboxRejectsMalformedImages
    sandboxImageItemLoadsThroughProvider
    sandboxSurvivesCancelReleaseAndTeardownMidLoad
    sandboxReturnsBudgetWhenEngineIsDestroyedMidLoad
    sandboxCancelFinishesTheResponseOnce
    sandboxDecodedBudgetIsNeverOverCommitted
    evilApp_allProbesBlocked
    evilApp_qmldirPluginImportRejected
    sandboxRefusesQtModulesThatHandPaths
    refusedQtModulesLoadUnsandboxed
    aPlantedViewCannotListOrWriteOutsideItsFolder
    aRefusedModuleTheProcessLoadedIsCaughtAtLoad
    theShellsOwnQmlImportsNoRefusedModule
    theShellsOwnEnginesRefuseTheSixModules
    everyEngineOfTheShellRefusesTheSixModules
    theShellAndTheViewHostClearTheXhrFileVariables
    qtFileWritesAreAKnownLimitReadsAreRefused
    aWorkersIncludeOfAnAddressEndsItsProcess
    theOpenerAnswersFalseInEveryEngine
    theRefusingProviderPassesTheOtherCallsOn
    theShellsOwnQmlNeverCallsQtOpenUrlExternally)
  add_test(NAME qml_sandbox.${slot} COMMAND tst_qml_sandbox ${slot})
  # Headless: QML types are compiled and instantiated; the file-reach slot renders offscreen.
  set_tests_properties(qml_sandbox.${slot} PROPERTIES
      ENVIRONMENT "QT_QPA_PLATFORM=offscreen")
endforeach()

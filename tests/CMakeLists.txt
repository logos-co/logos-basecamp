cmake_minimum_required(VERSION 3.24)
project(LogosBasecampUnitTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network Qml Test Widgets Quick QuickWidgets)
# QmlPrivate: RestrictedUrlInterceptor.cpp reads a qmldir with Qt's own parser (QQmlDirParser),
# for the tests whose srcdeps name it (libdeps: Qt6::QmlPrivate). GuiPrivate: a test that enters a
# drag where the platform does (qpa/qwindowsysteminterface.h), and every test that builds a prompt
# (lcn/qt/TrustedDialog.h uses Qt's shortcut map; libdeps: Qt6::GuiPrivate).
# QuickTemplates2Private: a test that reads whether Qt Quick makes a Menu native (qquickmenu_p_p.h,
# which includes QtQuick's own private headers: libdeps: Qt6::QuickPrivate Qt6::QuickTemplates2Private).
find_package(Qt6 REQUIRED COMPONENTS QmlPrivate GuiPrivate QuickPrivate QuickTemplates2Private)
find_package(spdlog QUIET)
find_package(yaml-cpp QUIET)
find_package(ICU QUIET COMPONENTS uc i18n)
find_package(LogosDesignSystem CONFIG QUIET)
find_package(LogosSdk CONFIG REQUIRED)
find_package(LogosViewModule CONFIG REQUIRED)
find_package(LogosViewModuleRuntime CONFIG REQUIRED)
find_package(BasecampInstallerCommon CONFIG REQUIRED)
# [G1159] The QML sandbox and the window guard: logos-qt-host's guard library.
find_package(LcnQtGuard CONFIG REQUIRED)

enable_testing()
include("${CMAKE_CURRENT_SOURCE_DIR}/../app/utils/CatalogueKey.cmake")

set(BASECAMP_SRC   "${CMAKE_CURRENT_SOURCE_DIR}/../app")
set(BASECAMP_SHELL "${CMAKE_CURRENT_SOURCE_DIR}/../src")

# Compatibility alias so existing `// libdeps: basecamp_installer_trust` comments link BasecampInstaller::qt + core.
add_library(basecamp_installer_trust INTERFACE)
target_link_libraries(basecamp_installer_trust INTERFACE BasecampInstaller::qt BasecampInstaller::core)

add_library(basecamp_installer_model INTERFACE)
target_link_libraries(basecamp_installer_model INTERFACE BasecampInstaller::core)

# -----------------------------------------------------------------------
# Auto-discovery: any tests/*_test.cpp file is picked up automatically.
# -----------------------------------------------------------------------
file(GLOB TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*_test.cpp")

foreach(test_src IN LISTS TEST_SOURCES)
    get_filename_component(test_name "${test_src}" NAME_WE)

    file(READ "${test_src}" _head LIMIT 1536)
    set(_extra_srcs "")
    if(_head MATCHES "//[ \t]*srcdeps:[ \t]*([^\n]*)")
        string(STRIP "${CMAKE_MATCH_1}" _deps_line)
        string(REGEX REPLACE "[ \t]+" ";" _dep_list "${_deps_line}")
        foreach(dep IN LISTS _dep_list)
            if(dep)
                if(EXISTS "${BASECAMP_SRC}/${dep}")
                    list(APPEND _extra_srcs "${BASECAMP_SRC}/${dep}")
                elseif(EXISTS "${BASECAMP_SHELL}/${dep}")
                    list(APPEND _extra_srcs "${BASECAMP_SHELL}/${dep}")
                else()
                    message(FATAL_ERROR
                        "srcdep '${dep}' for ${test_name} not found under "
                        "${BASECAMP_SRC} or ${BASECAMP_SHELL}")
                endif()
            endif()
        endforeach()
    endif()

    set(_extra_libs "")
    if(_head MATCHES "//[ \t]*libdeps:[ \t]*([^\n]*)")
        string(STRIP "${CMAKE_MATCH_1}" _libs_line)
        string(REGEX REPLACE "[ \t]+" ";" _lib_list "${_libs_line}")
        foreach(lib IN LISTS _lib_list)
            if(lib)
                if(NOT TARGET ${lib})
                    message(FATAL_ERROR
                        "libdep '${lib}' for ${test_name} is not available.")
                endif()
                list(APPEND _extra_libs ${lib})
            endif()
        endforeach()
    endif()

    add_executable(${test_name} ${test_src} ${_extra_srcs}
        ${BASECAMP_SRC}/interfaces/InstallEnums.h)
    target_include_directories(${test_name} PRIVATE
        ${BASECAMP_SRC}
        ${BASECAMP_SRC}/interfaces
        ${BASECAMP_SRC}/utils
        ${BASECAMP_SHELL}
    )
    target_link_libraries(${test_name} PRIVATE
        Qt6::Core
        Qt6::Network
        Qt6::Qml
        Qt6::Widgets
        Qt6::Quick
        Qt6::QuickWidgets
        Qt6::Test
        LcnQt::guard_widgets
        LogosViewModuleRuntime::runtime
        LogosSdkQt::qt
        BasecampInstaller::qt
        BasecampInstaller::core
        LogosSdk::sdk
        ${_extra_libs}
    )
    target_compile_definitions(${test_name} PRIVATE BASECAMP_SRC_DIR="${BASECAMP_SRC}")
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

# The picture of a tab whose app has none, where the shell's QML module puts it.
qt_add_resources(workspace_area_test neutral_icon PREFIX /qt/qml/Basecamp/Icons/Basecamp/Icons
    BASE ${BASECAMP_SHELL}/Basecamp/Icons FILES ${BASECAMP_SHELL}/Basecamp/Icons/module.svg)

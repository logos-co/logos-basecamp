cmake_minimum_required(VERSION 3.16)
project(LogosBasecampUnitTests LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)
# For a test whose srcdeps list `resources.qrc`, the app's own images.
set(CMAKE_AUTORCC ON)

find_package(Qt6 REQUIRED COMPONENTS Core Network Qml Test Widgets Quick QuickWidgets)

# Third-party libraries a test may declare with `// libdeps: <cmake targets>`.
# Probed rather than REQUIRED so the tests that need neither still configure
# without them; a test that DECLARES one and cannot get it is a hard error
# below, never a silent skip.
find_package(spdlog QUIET)
find_package(yaml-cpp QUIET)
# Logos::DesignSystem, for the shell's theme colours (Logos::ThemeStore).
find_package(LogosDesignSystem CONFIG QUIET)

enable_testing()

# Three source roots: the host in ../app, what every shell shares in
# ../shell-common, and Legacy in ../shells/legacy. The unit tests cover them
# all; ../app/interfaces holds the contract headers they share.
set(BASECAMP_SRC   "${CMAKE_CURRENT_SOURCE_DIR}/../app")
set(BASECAMP_SHELL "${CMAKE_CURRENT_SOURCE_DIR}/../shell-common")
set(BASECAMP_LEGACY "${CMAKE_CURRENT_SOURCE_DIR}/../shells/legacy")

if(DEFINED LOGOS_PACKAGE_HEADERS)
    set(LOGOS_PACKAGE_HEADERS_INCLUDE "${LOGOS_PACKAGE_HEADERS}")
endif()

# ICU, as the `ICU::i18n ICU::uc` libdeps: install trust compares publisher
# names by Unicode's lookalike skeletons.
find_package(ICU QUIET COMPONENTS uc i18n)

# basecamp-installer-common's trust judge (Trust.h), as the
# `basecamp_installer_trust` libdep: Basecamp's install trust builds on it.
# Its package list (PackageModel.h), as the `basecamp_installer_model` libdep:
# AppsModel reads from it whether an app can be planned.
if(DEFINED BASECAMP_INSTALLER_COMMON_DIR)
    include("${BASECAMP_INSTALLER_COMMON_DIR}/cmake/BasecampInstallerCommon.cmake")
    add_library(basecamp_installer_model STATIC ${BASECAMP_INSTALLER_COMMON_MODEL_SOURCES})
    target_include_directories(basecamp_installer_model PUBLIC
        ${BASECAMP_INSTALLER_COMMON_INCLUDE_DIRS} ${LOGOS_PACKAGE_HEADERS_INCLUDE})
    target_link_libraries(basecamp_installer_model PUBLIC Qt6::Core)
    if(TARGET ICU::uc AND TARGET ICU::i18n)
        add_library(basecamp_installer_trust STATIC ${BASECAMP_INSTALLER_COMMON_TRUST_SOURCES})
        target_include_directories(basecamp_installer_trust PUBLIC ${BASECAMP_INSTALLER_COMMON_INCLUDE_DIRS})
        target_link_libraries(basecamp_installer_trust PUBLIC Qt6::Core ICU::i18n ICU::uc)
    endif()
endif()

# liblgx, as the `lgx` libdep: the integrity check's tests build and verify
# real packages with it. Optional, like every libdep.
if(DEFINED LGX_ROOT)
    find_library(LGX_TEST_LIBRARY NAMES lgx PATHS "${LGX_ROOT}/lib" NO_DEFAULT_PATH)
    if(LGX_TEST_LIBRARY)
        add_library(lgx SHARED IMPORTED)
        set_target_properties(lgx PROPERTIES
            IMPORTED_LOCATION "${LGX_TEST_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${LGX_ROOT}/include")
    endif()
endif()

# libpackage_manager_lib, as the `package_manager_lib` libdep: the scan liblogos
# runs to pick which copy of a module it loads.
if(DEFINED LOGOS_PACKAGE_MANAGER_ROOT)
    find_library(PACKAGE_MANAGER_TEST_LIBRARY NAMES package_manager_lib
                 PATHS "${LOGOS_PACKAGE_MANAGER_ROOT}/lib" NO_DEFAULT_PATH)
    if(PACKAGE_MANAGER_TEST_LIBRARY)
        add_library(package_manager_lib SHARED IMPORTED)
        set_target_properties(package_manager_lib PROPERTIES
            IMPORTED_LOCATION "${PACKAGE_MANAGER_TEST_LIBRARY}"
            INTERFACE_INCLUDE_DIRECTORIES "${LOGOS_PACKAGE_MANAGER_ROOT}/include")
    endif()
endif()

# The intent classes include LogosIntent.h — the frozen vocabulary shared with
# the view-module runtime. It is header-only and pulls in nothing but QtCore, so
# adding the path costs the dependency-free harness nothing.
if(NOT DEFINED LOGOS_VIEW_MODULE_RUNTIME_ROOT)
    foreach(_candidate
            "${CMAKE_CURRENT_SOURCE_DIR}/../../logos-view-module-runtime"
            "$ENV{LOGOS_VIEW_MODULE_RUNTIME_ROOT}")
        if(EXISTS "${_candidate}/include/LogosIntent.h")
            set(LOGOS_VIEW_MODULE_RUNTIME_ROOT "${_candidate}")
            break()
        endif()
    endforeach()
endif()
if(DEFINED LOGOS_VIEW_MODULE_RUNTIME_ROOT)
    set(LOGOS_INTENT_INCLUDE "${LOGOS_VIEW_MODULE_RUNTIME_ROOT}/include")
endif()

# -----------------------------------------------------------------------
# Auto-discovery: any tests/*_test.cpp file is picked up automatically.
# -----------------------------------------------------------------------

file(GLOB TEST_SOURCES CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/*_test.cpp")

foreach(test_src IN LISTS TEST_SOURCES)
    get_filename_component(test_name "${test_src}" NAME_WE)

    # Read the top of the file and look for `// srcdeps: A.cpp B.cpp`.
    file(READ "${test_src}" _head LIMIT 1024)
    set(_extra_srcs "")
    if(_head MATCHES "//[ \t]*srcdeps:[ \t]*([^\n]*)")
        string(STRIP "${CMAKE_MATCH_1}" _deps_line)
        string(REGEX REPLACE "[ \t]+" ";" _dep_list "${_deps_line}")
        # Resolve a bare srcdep path against the host root, then
        # shell-common, then Legacy. Missing in all three is fatal: dropping it
        # silently surfaces much later as an undefined reference from the
        # test's own object file.
        foreach(dep IN LISTS _dep_list)
            if(dep)
                if(EXISTS "${BASECAMP_SRC}/${dep}")
                    list(APPEND _extra_srcs "${BASECAMP_SRC}/${dep}")
                elseif(EXISTS "${BASECAMP_SHELL}/${dep}")
                    list(APPEND _extra_srcs "${BASECAMP_SHELL}/${dep}")
                elseif(EXISTS "${BASECAMP_LEGACY}/${dep}")
                    list(APPEND _extra_srcs "${BASECAMP_LEGACY}/${dep}")
                else()
                    message(FATAL_ERROR
                        "srcdep '${dep}' for ${test_name} not found under "
                        "${BASECAMP_SRC}, ${BASECAMP_SHELL} or ${BASECAMP_LEGACY}")
                endif()
            endif()
        endforeach()
    endif()

    # Third-party links, same header-comment convention as srcdeps.
    set(_extra_libs "")
    if(_head MATCHES "//[ \t]*libdeps:[ \t]*([^\n]*)")
        string(STRIP "${CMAKE_MATCH_1}" _libs_line)
        string(REGEX REPLACE "[ \t]+" ";" _lib_list "${_libs_line}")
        foreach(lib IN LISTS _lib_list)
            if(lib)
                if(NOT TARGET ${lib})
                    message(FATAL_ERROR
                        "libdep '${lib}' for ${test_name} is not available. "
                        "Run the suite through nix build .#unit-tests, or install it.")
                endif()
                list(APPEND _extra_libs ${lib})
            endif()
        endforeach()
    endif()

    # Directories under tests/ searched before the app's own, same convention:
    # `// incdeps: fakes` puts a fake header ahead of the real one.
    set(_extra_incs "")
    if(_head MATCHES "//[ \t]*incdeps:[ \t]*([^\n]*)")
        string(STRIP "${CMAKE_MATCH_1}" _incs_line)
        string(REGEX REPLACE "[ \t]+" ";" _inc_list "${_incs_line}")
        foreach(inc IN LISTS _inc_list)
            list(APPEND _extra_incs "${CMAKE_CURRENT_SOURCE_DIR}/${inc}")
        endforeach()
    endif()

    # AUTOMOC pairs a header with a .cpp of the same basename in the SAME
    # directory, and InstallEnums.cpp (shell-common/) and its header (app/interfaces/)
    # are in different ones -- so the header rides along on every target to get
    # InstallStatus' staticMetaObject. Elsewhere: a spare moc TU.
    add_executable(${test_name} ${test_src} ${_extra_srcs}
        ${BASECAMP_SRC}/interfaces/InstallEnums.h)
    target_include_directories(${test_name} PRIVATE
        ${_extra_incs}
        ${BASECAMP_SRC}
        ${BASECAMP_SRC}/interfaces
        ${BASECAMP_SHELL}
        ${BASECAMP_LEGACY}
        ${LOGOS_PACKAGE_HEADERS_INCLUDE}
        ${LOGOS_INTENT_INCLUDE}
    )
    target_link_libraries(${test_name} PRIVATE
        Qt6::Core
        Qt6::Qml
        Qt6::Widgets
        Qt6::Quick
        Qt6::QuickWidgets
        Qt6::Test
        ${_extra_libs}
    )
    # For a test that reads the app's own sources.
    target_compile_definitions(${test_name} PRIVATE BASECAMP_SRC_DIR="${BASECAMP_SRC}")
    add_test(NAME ${test_name} COMMAND ${test_name})
endforeach()

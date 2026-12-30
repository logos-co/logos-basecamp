cmake_minimum_required(VERSION 3.24)
project(basecamp_launcher LANGUAGES C CXX)

if(APPLE)
    enable_language(OBJCXX)
endif()

# Lightweight, zero-Qt `LogosBasecamp` launcher (`G1260`, `G1263`, `G1269`, `B1-C1`, `B1-C3`, `B1-B`).
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LogosSdk CONFIG REQUIRED)
set(LCN_BLAKE3_DIR "" CACHE PATH "Prefix holding lib/liblcn_blake3.a and lib/liblcn_stubcheck.a")
find_library(LCN_BLAKE3_LIB NAMES lcn_blake3 blake3 PATHS "${LCN_BLAKE3_DIR}/lib" REQUIRED)
find_library(LCN_STUBCHECK_LIB NAMES lcn_stubcheck PATHS "${LCN_BLAKE3_DIR}/lib" REQUIRED)
find_library(LCN_VIEWSTUB_LIB NAMES lcn_viewstub PATHS "${LCN_BLAKE3_DIR}/lib" REQUIRED)

add_library(basecamp_launcher_core STATIC
    DaemonConfigBuilder.h
    DaemonConfigBuilder.cpp
    AtException.h
    FileLock.h
    FileLock.cpp
    LinkDelivery.h
    LinkDelivery.cpp
    OwnDaemon.h
    OwnDaemon.cpp
    OwnRules.h
    OwnRules.cpp
    OwnRulesReader.h
    OwnRulesReader.cpp
    Progress.h
    Progress.cpp
    RenewSession.h
    RenewSession.cpp
    SessionCommands.h
    SessionRenewal.h
    SessionRenewal.cpp
    ../app/lcn/DaemonCtlClient.h
    ../app/lcn/DaemonCtlClient.cpp
    ../app/lcn/OwnRulesFiles.h
    ../app/lcn/OwnRulesFiles.cpp
)
target_include_directories(basecamp_launcher_core PUBLIC
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../app"
)
target_link_libraries(basecamp_launcher_core PUBLIC LogosSdk::sdk)
if(WIN32)
    target_link_libraries(basecamp_launcher_core PUBLIC ws2_32 advapi32 bcrypt)
endif()

if(WIN32)
    # The core's own answer to who may change a file or folder [G1480]: its C file for Windows, of the revision that the lock names
    # and that logosd is built from. Not to Basecamp's rules for warnings: it is the core's.
    set(LCN_CORE_IO_DIR "" CACHE PATH "The core's src/logos_core/transport/io")
    add_library(lcn_core_win STATIC "${LCN_CORE_IO_DIR}/sock_win.c")
    target_include_directories(lcn_core_win SYSTEM PUBLIC "${LCN_CORE_IO_DIR}")
    target_link_libraries(lcn_core_win PUBLIC ws2_32 advapi32 version)
    enable_language(RC)
endif()

set(LAUNCHER_SOURCES
    main.cpp
    OwnFolder.h
    OwnFolder.cpp
    StartupNotice.h
    StartupNotice.cpp
    StillStarting.h
    StillStarting.cpp
    SystemText.h
    SystemText.cpp
)
if(APPLE)
    list(APPEND LAUNCHER_SOURCES
        macos_launcher.h
        macos_launcher.mm
    )
endif()

option(BASECAMP_LINUX_FORM_B "Build Linux Form B (non-Wayland shared host group 'ui') launcher" OFF)

add_executable(LogosBasecamp
    ${LAUNCHER_SOURCES}
)
find_package(Threads REQUIRED)
target_link_libraries(LogosBasecamp PRIVATE Threads::Threads)
set(BASECAMP_VERSION "" CACHE STRING "This package's version, as a message names it")
target_compile_definitions(LogosBasecamp PRIVATE BASECAMP_VERSION="${BASECAMP_VERSION}")
if(BASECAMP_LINUX_FORM_B)
    target_compile_definitions(LogosBasecamp PRIVATE LOGOS_LINUX_FORM_B=1)
endif()
target_include_directories(LogosBasecamp PRIVATE "${LCN_BLAKE3_DIR}/include")
target_link_libraries(LogosBasecamp PRIVATE
    basecamp_launcher_core
    "${LCN_STUBCHECK_LIB}"
    "${LCN_VIEWSTUB_LIB}"
    "${LCN_BLAKE3_LIB}"
)

if(WIN32)
    set(BASECAMP_PROGRAM_RC "" CACHE FILEPATH "BasecampProgram.rc, made of BasecampProgram.rc.in")
    target_sources(LogosBasecamp PRIVATE InFront.h InFront.cpp OwnPlace.h OwnPlace.cpp)
    target_link_libraries(LogosBasecamp PRIVATE lcn_core_win)
    # The setup program unpacks it alone, so it takes no library along.
    add_executable(install-folder InstallFolder.cpp OwnPlace.cpp OwnFolder.cpp SystemText.cpp Utf8Program.rc ${BASECAMP_PROGRAM_RC})
    target_link_libraries(install-folder PRIVATE lcn_core_win shell32)
    target_link_options(install-folder PRIVATE -municode -static)
    set_target_properties(install-folder PROPERTIES WIN32_EXECUTABLE ON)
    install(TARGETS install-folder RUNTIME DESTINATION setup)
    # Windows GUI subsystem (00000002): zero console window flash on launch (NC-P6-12).
    set_target_properties(LogosBasecamp PROPERTIES WIN32_EXECUTABLE ON)
    target_link_libraries(LogosBasecamp PRIVATE ws2_32 advapi32 bcrypt shell32 user32)
    target_sources(LogosBasecamp PRIVATE Utf8Program.rc ${BASECAMP_PROGRAM_RC})
    target_compile_definitions(LogosBasecamp PRIVATE BASECAMP_COMMON_CONTROLS)
elseif(APPLE)
    target_link_libraries(LogosBasecamp PRIVATE "-framework AppKit" "-framework Carbon")
elseif(UNIX)
    set_target_properties(LogosBasecamp PROPERTIES
        INSTALL_RPATH "\$ORIGIN/../lib"
    )
endif()

include(GNUInstallDirs)
install(TARGETS LogosBasecamp RUNTIME DESTINATION bin)

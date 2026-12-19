cmake_minimum_required(VERSION 3.24)
project(basecamp_launcher LANGUAGES C CXX)

# Lightweight, zero-Qt `LogosBasecamp` launcher (`G1260`, `G1263`, `B1-C1`, `B1-C3`).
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
    LinkDelivery.h
    LinkDelivery.cpp
)
target_include_directories(basecamp_launcher_core PUBLIC "${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(basecamp_launcher_core PUBLIC LogosSdk::sdk)

add_executable(LogosBasecamp
    main.cpp
)
target_include_directories(LogosBasecamp PRIVATE "${LCN_BLAKE3_DIR}/include")
target_link_libraries(LogosBasecamp PRIVATE
    basecamp_launcher_core
    "${LCN_STUBCHECK_LIB}"
    "${LCN_VIEWSTUB_LIB}"
    "${LCN_BLAKE3_LIB}"
)

if(UNIX AND NOT APPLE)
    set_target_properties(LogosBasecamp PROPERTIES
        INSTALL_RPATH "\$ORIGIN/../lib"
    )
endif()

include(GNUInstallDirs)
install(TARGETS LogosBasecamp RUNTIME DESTINATION bin)

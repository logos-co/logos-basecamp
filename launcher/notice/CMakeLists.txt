cmake_minimum_required(VERSION 3.24)
project(basecamp_notice LANGUAGES CXX)

# `basecamp-notice <title>`: a window with the text that it reads from its input. The launcher starts it on Linux.
set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Qt6 REQUIRED COMPONENTS Widgets)
add_executable(basecamp-notice main.cpp NoticeWindow.h)
target_link_libraries(basecamp-notice PRIVATE Qt6::Widgets)
set_target_properties(basecamp-notice PROPERTIES INSTALL_RPATH "\$ORIGIN/../lib" INSTALL_RPATH_USE_LINK_PATH ON)

include(GNUInstallDirs)
install(TARGETS basecamp-notice RUNTIME DESTINATION bin)

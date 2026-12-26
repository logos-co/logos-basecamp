cmake_minimum_required(VERSION 3.24)
project(intents_probe_backend LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(LogosSdk REQUIRED)

add_library(intents_probe_backend SHARED
    "${LOGOS_GENERATED_DIR}/intents_probe_backend_module.cpp"
    IntentsProbeBackend.cpp
)
target_include_directories(intents_probe_backend PRIVATE "${LOGOS_GENERATED_DIR}" "${LOGOS_CLIENTS_DIR}")

logos_configure_module_target(
    TARGET intents_probe_backend
    EXPORTS_MAP "${LOGOS_GENERATED_DIR}/intents_probe_backend.map"
    EXPORTS_EXP "${LOGOS_GENERATED_DIR}/intents_probe_backend.exp"
    PLACEMENT "${LOGOS_PLACEMENT}"
)

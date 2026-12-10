# Core's view-host confinement entry (G1060, G1064): `lcn-view-host-sandbox`, logos-core-nim's
# `view-host-sandbox` output (a static C archive, its header and a pkg-config file). Linux only, and
# required there: the view host confines itself through it before Qt starts, and the shell asks its
# probe whether a host can run at all (view-host confinement plan §2.4, §2.6).
include_guard(GLOBAL)

if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(PkgConfig REQUIRED)
    pkg_check_modules(LCN_VIEW_HOST_SANDBOX REQUIRED IMPORTED_TARGET GLOBAL lcn-view-host-sandbox)
endif()

function(basecamp_use_view_host_sandbox target)
    if(TARGET PkgConfig::LCN_VIEW_HOST_SANDBOX)
        target_link_libraries(${target} PRIVATE PkgConfig::LCN_VIEW_HOST_SANDBOX)
        target_compile_definitions(${target} PRIVATE BASECAMP_HAS_VIEW_HOST_SANDBOX=1)
    endif()
endfunction()

# CatalogueKey.cpp's facts, for whoever builds it: the public half of the key that signs Basecamp's offline catalogue [G1479]
# (nix/catalogue/key.pub: one line, the key's name and 96 hex digits), and whether it is the one for tests.
#   include(<this file>)   in the CMakeLists.txt whose target has CatalogueKey.cpp
set(_catalogue "${CMAKE_CURRENT_LIST_DIR}/../../nix/catalogue")
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${_catalogue}/key.pub" "${_catalogue}/test.pub")
file(READ "${_catalogue}/key.pub" _key)
file(READ "${_catalogue}/test.pub" _test)
if(NOT _key MATCHES "^([a-z0-9-]+) ([0-9a-f]+)\n$")
    message(FATAL_ERROR "nix/catalogue/key.pub is not a name and hex digits on one line")
endif()
set(_kid "${CMAKE_MATCH_1}")
set(_hex "${CMAKE_MATCH_2}")
string(LENGTH "${_hex}" _digits)
if(NOT _digits EQUAL 96)
    message(FATAL_ERROR "nix/catalogue/key.pub has ${_digits} hex digits and not 96")
endif()
# By the key and not by its name: whoever has the private half of test.pub is everybody.
string(FIND "${_test}" " ${_hex}\n" _at)
if(_at EQUAL -1)
    set(_for_tests 0)
else()
    set(_for_tests 1)
endif()
set_source_files_properties("${CMAKE_CURRENT_LIST_DIR}/CatalogueKey.cpp" PROPERTIES COMPILE_DEFINITIONS
    "BASECAMP_CATALOGUE_KID=\"${_kid}\";BASECAMP_CATALOGUE_KEY=\"${_hex}\";BASECAMP_CATALOGUE_KEY_IS_FOR_TESTS=${_for_tests}")

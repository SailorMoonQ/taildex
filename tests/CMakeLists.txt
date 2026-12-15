# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# Catch2 is built here when it is fetched, and it must be built as C++17 like
# the tests: only then does it know how to print a std::string_view, and a
# compiler whose own default is older (Clang 14) would leave that out and the
# tests would not link.
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# Catch2 v3: an installed one when there is one, otherwise fetched at a pinned
# tag. Only the tests need it, so a project that pulls taildex in never does.
find_package(Catch2 3 QUIET)
if(NOT Catch2_FOUND)
    include(FetchContent)
    FetchContent_Declare(Catch2
        GIT_REPOSITORY https://github.com/catchorg/Catch2.git
        GIT_TAG v3.7.1
        GIT_SHALLOW TRUE)
    FetchContent_MakeAvailable(Catch2)
    list(APPEND CMAKE_MODULE_PATH ${catch2_SOURCE_DIR}/extras)

    # Our warnings are for our code: Catch2's headers are system headers here.
    foreach(catch_target Catch2 Catch2WithMain)
        get_target_property(catch_includes ${catch_target} INTERFACE_INCLUDE_DIRECTORIES)
        set_target_properties(${catch_target} PROPERTIES
            INTERFACE_SYSTEM_INCLUDE_DIRECTORIES "${catch_includes}")
    endforeach()
endif()
include(Catch)

add_executable(taildex_tests
    clean_test.cpp
    exchange_property_test.cpp
    file_source_test.cpp
    find_test.cpp
    format_test.cpp
    line_index_property_test.cpp
    line_index_test.cpp
    line_table_test.cpp
    line_text_test.cpp
    memory_source_test.cpp
    merge_test.cpp
    mirror_test.cpp
    record_test.cpp
    responder_test.cpp
    session_test.cpp
    synthetic_log_test.cpp
    timeline_test.cpp
    timestamp_test.cpp
    version_test.cpp
    view_test.cpp)

# One test starts a thread, to be a writer waiting on a FIFO.
find_package(Threads REQUIRED)

target_link_libraries(taildex_tests PRIVATE
    taildex::taildex
    taildex_synth
    taildex_test_support
    Catch2::Catch2WithMain
    Threads::Threads)
taildex_apply_build_flags(taildex_tests)

catch_discover_tests(taildex_tests)

# The command line of taildex-loggen, driven as a user drives it.
if(TAILDEX_BUILD_TOOLS)
    add_test(NAME loggen_cli
        COMMAND ${CMAKE_CURRENT_SOURCE_DIR}/loggen_cli_test.sh $<TARGET_FILE:taildex-loggen>)
endif()

# The code the README shows is the code of the examples.
add_test(NAME readme_code
    COMMAND ${PROJECT_SOURCE_DIR}/scripts/check-readme.sh)

if(TAILDEX_BUILD_QT_TESTS)
    add_subdirectory(qt)
endif()

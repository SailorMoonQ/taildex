# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# A project that uses taildex as an outsider does, held to more than its
# README asks of one. scripts/check-consumer.sh builds it.
#
# taildex comes one of the two ways the README offers: find_package() on an
# installed copy, or, when TAILDEX_SOURCE_DIR names a source tree,
# add_subdirectory(). TAILDEX_HEADER_DIRS names the directories whose
# taildex/ holds the installed interface, and CONSUMER_QT=ON takes the Qt
# adapter in as well.
#
# Two things are built, with warnings as errors:
#
#   - every installed header by itself, in a source file that includes
#     nothing else. A header that needs something that is not installed, or
#     that leans on what another header happened to include, does not compile.
#   - the examples the README shows, from the same sources.
cmake_minimum_required(VERSION 3.22)

project(taildex_consumer LANGUAGES CXX)

option(CONSUMER_QT "Use the Qt adapter as well" OFF)
set(TAILDEX_HEADER_DIRS "" CACHE STRING "The include directories whose taildex/ is checked header by header")
set(TAILDEX_EXAMPLES_DIR "" CACHE PATH "The examples/ directory of a taildex source tree")

if(TAILDEX_SOURCE_DIR)
    # As the README says to: a plain variable, then the directory.
    set(TAILDEX_BUILD_QT ${CONSUMER_QT})
    add_subdirectory(${TAILDEX_SOURCE_DIR} taildex)
elseif(CONSUMER_QT)
    find_package(taildex REQUIRED COMPONENTS qt)
else()
    find_package(taildex REQUIRED)
endif()

add_compile_options(-Wall -Wextra -Wpedantic -Wconversion -Wshadow -Werror)

# Every header, alone.
set(header_sources "")
foreach(header_dir ${TAILDEX_HEADER_DIRS})
    file(GLOB_RECURSE headers RELATIVE ${header_dir} ${header_dir}/taildex/*.h)
    foreach(header ${headers})
        if(header MATCHES "^taildex/qt/" AND NOT CONSUMER_QT)
            continue()
        endif()

        string(MAKE_C_IDENTIFIER ${header} name)
        set(source ${CMAKE_CURRENT_BINARY_DIR}/alone/${name}.cpp)
        file(WRITE ${source} "#include <${header}>\n")
        list(APPEND header_sources ${source})
    endforeach()
endforeach()
if(NOT header_sources)
    message(FATAL_ERROR "no installed header was found under: ${TAILDEX_HEADER_DIRS}")
endif()
list(LENGTH header_sources header_count)
message(STATUS "taildex headers compiled alone: ${header_count}")

add_library(headers_alone OBJECT ${header_sources})
target_link_libraries(headers_alone PRIVATE taildex::taildex)

# Which version the library says it is, for the script to hold against the
# package's.
file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/version.cpp
    "#include <iostream>\n#include <taildex/version.h>\nint main() { std::cout << taildex::Version() << '\\n'; }\n")
add_executable(version ${CMAKE_CURRENT_BINARY_DIR}/version.cpp)
target_link_libraries(version PRIVATE taildex::taildex)

# The examples.
add_executable(tail ${TAILDEX_EXAMPLES_DIR}/core/tail.cpp)
target_link_libraries(tail PRIVATE taildex::taildex)

add_executable(two_ends ${TAILDEX_EXAMPLES_DIR}/core/two_ends.cpp)
target_link_libraries(two_ends PRIVATE taildex::taildex)

add_executable(own_format ${TAILDEX_EXAMPLES_DIR}/core/own_format.cpp)
target_link_libraries(own_format PRIVATE taildex::taildex)

# The matcher made of RE2, found as its own project finds it.
find_package(PkgConfig REQUIRED)
pkg_check_modules(RE2 REQUIRED IMPORTED_TARGET re2)
add_executable(regex_filter ${TAILDEX_EXAMPLES_DIR}/matcher/main.cpp)
target_link_libraries(regex_filter PRIVATE
    taildex::taildex
    PkgConfig::RE2)
add_executable(required_text_check ${TAILDEX_EXAMPLES_DIR}/matcher/required_text_check.cpp)
target_link_libraries(required_text_check PRIVATE
    taildex::taildex
    PkgConfig::RE2)

if(CONSUMER_QT)
    find_package(Qt6 6.2 REQUIRED COMPONENTS Quick)
    target_link_libraries(headers_alone PRIVATE taildex::qt)

    add_executable(log_page
        ${TAILDEX_EXAMPLES_DIR}/page/main.cpp
        ${TAILDEX_EXAMPLES_DIR}/page/page.cpp
        ${TAILDEX_EXAMPLES_DIR}/page/page.h)
    set_target_properties(log_page PROPERTIES AUTOMOC ON)
    qt_add_resources(log_page "page" PREFIX "/" BASE ${TAILDEX_EXAMPLES_DIR}/page FILES ${TAILDEX_EXAMPLES_DIR}/page/Main.qml)
    target_link_libraries(log_page PRIVATE
        taildex::qt
        Qt6::Quick)
endif()

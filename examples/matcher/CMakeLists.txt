# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# A matcher made of RE2, and a program that filters a log with it. A project
# of its own: this directory can be copied out and built against an installed
# taildex. It needs RE2 (Debian and Ubuntu: libre2-dev), which is found with
# pkg-config since not every RE2 ships a CMake package.
cmake_minimum_required(VERSION 3.22)

project(taildex_matcher_example LANGUAGES CXX)

find_package(taildex REQUIRED)
find_package(PkgConfig REQUIRED)
pkg_check_modules(RE2 REQUIRED IMPORTED_TARGET re2)

add_executable(regex_filter
    main.cpp
    regex_matcher.h)
target_link_libraries(regex_filter PRIVATE
    taildex::taildex
    PkgConfig::RE2)

# Holds what regex_matcher.h says of RE2 against the RE2 that was found: run
# it once after building against another version.
add_executable(required_text_check
    required_text_check.cpp
    regex_matcher.h)
target_link_libraries(required_text_check PRIVATE
    taildex::taildex
    PkgConfig::RE2)

# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# Four programs that use taildex with no Qt, as a project of their own: this
# directory can be copied out and built against an installed taildex.
cmake_minimum_required(VERSION 3.22)

project(taildex_core_examples LANGUAGES CXX)

find_package(taildex REQUIRED)

add_executable(tail tail.cpp)
target_link_libraries(tail PRIVATE taildex::taildex)

add_executable(two_ends two_ends.cpp)
target_link_libraries(two_ends PRIVATE taildex::taildex)

add_executable(own_format own_format.cpp)
target_link_libraries(own_format PRIVATE taildex::taildex)

add_executable(own_matcher own_matcher.cpp)
target_link_libraries(own_matcher PRIVATE taildex::taildex)

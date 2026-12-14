# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# A project that uses taildex the two ways its README says to:
# find_package() on an installed copy, or, when TAILDEX_SOURCE_DIR names a
# source tree, add_subdirectory(). scripts/check-consumer.sh builds it both ways.
cmake_minimum_required(VERSION 3.22)

project(taildex_consumer LANGUAGES CXX)

if(TAILDEX_SOURCE_DIR)
    add_subdirectory(${TAILDEX_SOURCE_DIR} taildex)
else()
    find_package(taildex REQUIRED)
endif()

add_executable(consumer main.cpp)
target_link_libraries(consumer PRIVATE taildex::taildex)

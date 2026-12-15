# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

cmake_minimum_required(VERSION 3.22)

project(taildex
    VERSION 0.2.0
    DESCRIPTION "Headless engine for viewing large, growing log files"
    LANGUAGES CXX)

# Everything but the library itself is for people working on taildex, so it is
# off when another project pulls this one in with add_subdirectory().
option(TAILDEX_BUILD_TESTS "Build the tests (fetches Catch2 v3 when none is installed)" ${PROJECT_IS_TOP_LEVEL})
option(TAILDEX_BUILD_TOOLS "Build the developer tools (taildex-loggen)" ${PROJECT_IS_TOP_LEVEL})
option(TAILDEX_BUILD_BENCH "Build the benchmarks" ${PROJECT_IS_TOP_LEVEL})
option(TAILDEX_BUILD_FUZZ "Build the libFuzzer targets (needs Clang)" OFF)
option(TAILDEX_BUILD_QT "Build the Qt adapter, taildex::qt (needs QtCore 6.2 or newer)" OFF)
option(TAILDEX_BUILD_QT_TESTS "Build the Qt adapter and its tests (needs QtCore and QtTest)" OFF)
option(TAILDEX_BUILD_EXAMPLES "Build the Qt adapter and the example log page (needs Qt Quick)" OFF)
option(TAILDEX_WERROR "Treat compiler warnings as errors" ${PROJECT_IS_TOP_LEVEL})
option(TAILDEX_INSTALL "Generate the install rules and the CMake package" ${PROJECT_IS_TOP_LEVEL})
set(TAILDEX_SANITIZE "" CACHE STRING "Sanitizers for every taildex target, e.g. address,undefined")

set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(cmake/TaildexBuildFlags.cmake)

# Where the CMake package goes when taildex is installed.
set(TAILDEX_CMAKE_DIR ${CMAKE_INSTALL_LIBDIR}/cmake/taildex)

# ------------------------------------------------------------------ the library

add_library(taildex STATIC
    src/file_source.cpp
    src/format/format.cpp
    src/format/timestamp.cpp
    src/index/line_index.cpp
    src/index/line_table.cpp
    src/memory_source.cpp
    src/session/mirror.cpp
    src/session/responder.cpp
    src/session/session.cpp
    src/session/timeline.cpp
    src/session/view.cpp
    src/text/clean.cpp
    src/text/find.cpp
    src/text/line_text.cpp
    src/version.cpp)
add_library(taildex::taildex ALIAS taildex)

target_compile_features(taildex PUBLIC cxx_std_17)
target_include_directories(taildex
    PUBLIC
        $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
        $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
    PRIVATE
        ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_compile_definitions(taildex PRIVATE TAILDEX_VERSION="${PROJECT_VERSION}")
taildex_apply_build_flags(taildex)

# --------------------------------------------------------------- the Qt adapter

if(TAILDEX_BUILD_QT OR TAILDEX_BUILD_QT_TESTS OR TAILDEX_BUILD_EXAMPLES)
    add_subdirectory(qt)
endif()

# ------------------------------------------------------ developer-only targets

if(TAILDEX_BUILD_TESTS OR TAILDEX_BUILD_TOOLS OR TAILDEX_BUILD_BENCH)
    add_subdirectory(synth)
endif()

if(TAILDEX_BUILD_TOOLS)
    add_subdirectory(tools/loggen)
endif()

if(TAILDEX_BUILD_BENCH)
    add_subdirectory(bench)
endif()

# What the tests and the fuzz targets share: the index held against its text.
if(TAILDEX_BUILD_TESTS OR TAILDEX_BUILD_FUZZ)
    add_subdirectory(tests/support)
endif()

if(TAILDEX_BUILD_TESTS)
    enable_testing()
    add_subdirectory(tests)
endif()

if(TAILDEX_BUILD_FUZZ)
    add_subdirectory(fuzz)
endif()

# After the tests, so that the example's own test is one of them.
if(TAILDEX_BUILD_EXAMPLES)
    add_subdirectory(examples/logview)
endif()

# ---------------------------------------------------------------------- install

# The Qt adapter, when it is built, installs itself in qt/CMakeLists.txt: a
# set of targets of its own, which the package loads only for whoever asks
# for the `qt` component.
if(TAILDEX_INSTALL)
    include(CMakePackageConfigHelpers)

    install(TARGETS taildex
        EXPORT taildexTargets
        ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR})
    install(DIRECTORY include/taildex
        DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
    install(EXPORT taildexTargets
        NAMESPACE taildex::
        DESTINATION ${TAILDEX_CMAKE_DIR})

    configure_package_config_file(
        cmake/taildexConfig.cmake.in
        ${CMAKE_CURRENT_BINARY_DIR}/taildexConfig.cmake
        INSTALL_DESTINATION ${TAILDEX_CMAKE_DIR})
    # 0.x makes no compatibility promise between minor versions.
    write_basic_package_version_file(
        ${CMAKE_CURRENT_BINARY_DIR}/taildexConfigVersion.cmake
        COMPATIBILITY SameMinorVersion)
    install(FILES
        ${CMAKE_CURRENT_BINARY_DIR}/taildexConfig.cmake
        ${CMAKE_CURRENT_BINARY_DIR}/taildexConfigVersion.cmake
        DESTINATION ${TAILDEX_CMAKE_DIR})
endif()

# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# Shared by the tests and the fuzz targets. It reaches the library's private
# headers under src/, which is why it is built here and never installed.
add_library(taildex_test_support STATIC
    bad_wire.cpp
    exchange_script.cpp
    index_script.cpp)

target_link_libraries(taildex_test_support PUBLIC taildex::taildex)
target_include_directories(taildex_test_support PUBLIC
    ${PROJECT_SOURCE_DIR}/src
    ${PROJECT_SOURCE_DIR}/tests)
taildex_apply_build_flags(taildex_test_support)

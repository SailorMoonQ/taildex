# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

add_executable(taildex-bench-naive
    naive_baseline.cpp)

target_link_libraries(taildex-bench-naive PRIVATE taildex_synth)
taildex_apply_build_flags(taildex-bench-naive)

add_executable(taildex-bench-index
    index_bench.cpp)

# The index is not part of the installed interface yet, so the benchmark
# reaches it under src/ the way the tests do.
target_link_libraries(taildex-bench-index PRIVATE taildex::taildex taildex_synth)
target_include_directories(taildex-bench-index PRIVATE ${PROJECT_SOURCE_DIR}/src)
taildex_apply_build_flags(taildex-bench-index)

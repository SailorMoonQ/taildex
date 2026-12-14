# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

add_executable(taildex-bench-naive
    naive_baseline.cpp)

target_link_libraries(taildex-bench-naive PRIVATE taildex_synth)
taildex_apply_build_flags(taildex-bench-naive)

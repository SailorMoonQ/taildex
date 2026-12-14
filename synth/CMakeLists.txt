# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# Synthetic log text for the tests, the benchmarks and taildex-loggen. Not part
# of the library and never installed.
add_library(taildex_synth STATIC
    synthetic_log.cpp)

target_compile_features(taildex_synth PUBLIC cxx_std_17)
target_include_directories(taildex_synth PUBLIC ${PROJECT_SOURCE_DIR})
taildex_apply_build_flags(taildex_synth)

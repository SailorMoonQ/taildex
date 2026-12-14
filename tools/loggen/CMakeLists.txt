# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

add_executable(taildex-loggen
    main.cpp)

target_link_libraries(taildex-loggen PRIVATE taildex_synth)
taildex_apply_build_flags(taildex-loggen)

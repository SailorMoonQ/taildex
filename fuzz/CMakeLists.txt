# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# libFuzzer targets. Configure with Clang and
#   -DTAILDEX_BUILD_FUZZ=ON -DTAILDEX_SANITIZE=fuzzer-no-link,address,undefined
# so that the library is instrumented too; the driver is linked in here.
if(NOT CMAKE_CXX_COMPILER_ID MATCHES "Clang")
    message(FATAL_ERROR "TAILDEX_BUILD_FUZZ needs Clang: libFuzzer is part of it")
endif()

# Each target is one source file that holds its input to a property; see the
# comment at the top of each.
foreach(target index format text exchange mirror)
    add_executable(taildex-fuzz-${target}
        ${target}_fuzz.cpp)

    target_link_libraries(taildex-fuzz-${target} PRIVATE taildex_test_support)
    target_link_options(taildex-fuzz-${target} PRIVATE -fsanitize=fuzzer)
    taildex_apply_build_flags(taildex-fuzz-${target})
endforeach()

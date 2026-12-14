# SPDX-License-Identifier: Apache-2.0
# Copyright The taildex Authors

# The warnings and sanitizers every taildex target is built with.
#
# A function and not an INTERFACE target: a static library that links an
# interface target, even PRIVATE, names it in its exported link interface, and
# the install would then have to ship a target that only carries our warnings.
function(taildex_apply_build_flags target)
    target_compile_options(${target} PRIVATE
        -Wall
        -Wextra
        -Wpedantic
        -Wconversion
        -Wsign-conversion
        -Wshadow)

    if(TAILDEX_WERROR)
        target_compile_options(${target} PRIVATE -Werror)
    endif()

    if(TAILDEX_SANITIZE)
        set(sanitize
            -fsanitize=${TAILDEX_SANITIZE}
            -fno-sanitize-recover=all
            -fno-omit-frame-pointer)
        target_compile_options(${target} PRIVATE ${sanitize})
        target_link_options(${target} PRIVATE ${sanitize})
    endif()
endfunction()

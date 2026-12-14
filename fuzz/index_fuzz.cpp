// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-fuzz-index - the input is a script of things to do to a stream and
// to an index over it; see tests/support/index_script.h. It fails when the
// index is not the index of the text.
//
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "support/index_script.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view script(reinterpret_cast<const char*>(data), size);

    const std::string mismatch = taildex::testing::RunIndexScript(script).mismatch;
    if (!mismatch.empty()) {
        std::fprintf(stderr, "the index is not the index of the text: %s\n", mismatch.c_str());
        std::abort();
    }

    return 0;
}

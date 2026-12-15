// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-fuzz-mirror - the input is a script of answers given to a mirror,
// made up and not to be believed, and of what is read from it meanwhile; see
// tests/support/exchange_script.h. It fails when the mirror changes anywhere
// but at its ends, keeps more than it said it would, or gives something that
// is not safe to use.
//
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

#include "support/exchange_script.h"

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    const std::string_view script(reinterpret_cast<const char*>(data), size);

    const std::string failure = taildex::testing::RunMirrorScript(script);
    if (!failure.empty()) {
        std::fprintf(stderr, "the mirror did not hold: %s\n", failure.c_str());
        std::abort();
    }

    return 0;
}

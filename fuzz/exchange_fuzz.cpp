// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-fuzz-exchange - the input is a script of things that happen to two
// streams, to a responder on them, to a mirror of one of its views, and to the
// wire between the two; see tests/support/exchange_script.h. It fails when
// the mirror changes anywhere but at its ends, gives a row no view had, or is
// not the view once the wire behaves and all is quiet; and when the responder
// answers a stranger with more than it may.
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

    const std::string failure = taildex::testing::RunExchangeScript(script);
    if (!failure.empty()) {
        std::fprintf(stderr, "the mirror is not the view: %s\n", failure.c_str());
        std::abort();
    }

    return 0;
}

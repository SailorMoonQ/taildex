// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// A mirror held against the view it mirrors, and a mirror told anything; see
// support/exchange_script.h. The same checks are what the fuzz targets run.
//
#include <cstddef>
#include <random>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "support/exchange_script.h"

namespace {

std::string RandomBytes(std::mt19937_64& random, std::size_t size) {
    std::string bytes;
    for (std::size_t i = 0; i < size; ++i) bytes.push_back(static_cast<char>(random() % 256));

    return bytes;
}

}  // namespace

TEST_CASE("across a wire that loses, repeats and reorders, a mirror only changes at its ends and ends up the view") {
    std::mt19937_64 random(20261214);

    for (int round = 0; round < 600; ++round) {
        const std::string script = RandomBytes(random, random() % (round < 500 ? 400 : 6000));

        INFO("round " << round);
        REQUIRE(taildex::testing::RunExchangeScript(script) == "");
    }
}

TEST_CASE("a mirror told anything only changes at its ends, keeps what it said it would, and gives what is safe") {
    std::mt19937_64 random(7);

    for (int round = 0; round < 600; ++round) {
        const std::string script = RandomBytes(random, random() % (round < 500 ? 400 : 6000));

        INFO("round " << round);
        REQUIRE(taildex::testing::RunMirrorScript(script) == "");
    }
}

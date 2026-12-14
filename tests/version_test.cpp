// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <regex>
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "taildex/version.h"

TEST_CASE("the version is three numbers") {
    const std::string version(taildex::Version());

    CHECK(std::regex_match(version, std::regex(R"(\d+\.\d+\.\d+)")));
}

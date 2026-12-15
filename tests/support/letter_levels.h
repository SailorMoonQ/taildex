// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// letter_levels.h - a format made for tests: "E text" begins a record that is
// an error, "W text" a warning and "I text" information. Any other line
// carries the record above it on. No line has a time.
//
#include <string_view>

#include "format/format.h"

namespace taildex::testing {

class LetterLevels final : public format::Format {
 public:
    format::ParsedLine Parse(std::string_view line) const override {
        format::ParsedLine parsed;
        parsed.message = line;
        if (line.size() < 2 || line[1] != ' ') return parsed;

        if (line[0] == 'E') parsed.level = format::Level::kError;
        if (line[0] == 'W') parsed.level = format::Level::kWarn;
        if (line[0] == 'I') parsed.level = format::Level::kInfo;
        parsed.starts_record = parsed.level != format::Level::kNone;
        return parsed;
    }
};

}  // namespace taildex::testing

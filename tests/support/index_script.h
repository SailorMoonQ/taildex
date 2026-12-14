// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// index_script.h - a LineIndex checked against the text it indexed.
//
// The property the index is held to: whatever happens to a stream, and however
// its bytes are fed in, the index of what has been read is the one worked out
// from that text all at once. A SCRIPT is a string of bytes read as things to
// do to a stream (grow it, cut it, replace it, remove it) and to an index over
// it (advance, with this budget). After every advance the index is compared
// with the text.
//
// Any bytes are a script, so the same check is a property test fed by a random
// number generator and a fuzz target fed by libFuzzer.
//
// The check covers which lines begin a record and how severe each line's
// record is, too: half the scripts give the index a format, and the text is
// folded into records here by the rule line_index.h states.
//
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

#include "format/format.h"
#include "index/line_index.h"

namespace taildex::testing {

struct ExpectedLine {
    std::uint64_t offset = 0;
    std::uint32_t length = 0;
    bool cut = false;
    bool starts_record = false;
    format::Level level = format::Level::kNone;
};

// What an index was told, as far as it decides which lines and records a text
// has.
struct IndexRules {
    std::uint32_t max_line_bytes = 0;
    // None: every line is a record by itself.
    const format::Format* format = nullptr;
    std::uint32_t max_record_lines = 1;
    std::size_t classify_bytes = index::kClassifyBytes;
};

// The lines of `text`, worked out from all of it at once.
[[nodiscard]] std::vector<ExpectedLine> LinesOf(std::string_view text, const IndexRules& rules);

// What is wrong with `index` as the index of `text`, or nothing.
[[nodiscard]] std::string Mismatch(
    const index::LineIndex& index,
    std::string_view text,
    const IndexRules& rules);

// A format for scripts, whose streams are made of the letters a and b: a line
// that begins with b begins a record, as severe as its second letter says
// (a for info, b for error, nothing for no level).
[[nodiscard]] const format::Format& LetterFormat();

// How a script went.
struct ScriptResult {
    // What went wrong first, or nothing.
    std::string mismatch;
    // How many times the index was advanced and checked.
    int advances = 0;
    // How many of those found the stream in the blind spot the index
    // documents (line_index.h): rewritten, with the bytes the index looks at
    // again the same as before. The script makes such a stream a new
    // incarnation, so these are advances where the check was helped.
    int blind_spots = 0;
};

[[nodiscard]] ScriptResult RunIndexScript(std::string_view script);

}  // namespace taildex::testing

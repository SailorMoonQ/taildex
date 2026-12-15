// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The index held against its text; see support/index_script.h. The same check
// is what the fuzz target runs.
//
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "index/line_index.h"
#include "support/index_script.h"
#include "taildex/memory_source.h"

using taildex::MemorySource;
using taildex::index::IndexOptions;
using taildex::index::LineIndex;
using taildex::testing::IndexRules;
using taildex::testing::Mismatch;
using taildex::testing::RunIndexScript;
using taildex::testing::ScriptResult;

namespace {

constexpr int kShortScripts = 3000;
constexpr int kLongScripts = 200;
constexpr std::size_t kShortScriptBytes = 200;
constexpr std::size_t kLongScriptBytes = 4000;

std::string RandomBytes(std::mt19937_64& random, std::size_t length) {
    std::string bytes;
    for (std::size_t i = 0; i < length; ++i) bytes.push_back(static_cast<char>(random() & 0xFF));

    return bytes;
}

// A line of a length from one of the three widths a block of the line table
// is packed with: most short, some long, a few very long.
std::string SomeLine(std::mt19937_64& random) {
    const std::uint64_t kind = random() % 1000;
    std::size_t length = random() % 60;
    if (kind >= 990) length = 300 + random() % 3000;
    if (kind == 999) length = 66'000 + random() % 40'000;

    std::string line(length, 'x');
    if (length > 0 && random() % 8 == 0) line.back() = '\r';
    line.push_back('\n');
    return line;
}

}  // namespace

TEST_CASE("an index is the index of its text, whatever is done to the stream") {
    std::mt19937_64 random(20231114);
    int advances = 0;
    int blind_spots = 0;

    for (int round = 0; round < kShortScripts + kLongScripts; ++round) {
        const std::size_t limit = round < kShortScripts ? kShortScriptBytes : kLongScriptBytes;
        const std::string script = RandomBytes(random, random() % limit);

        const ScriptResult result = RunIndexScript(script);
        advances += result.advances;
        blind_spots += result.blind_spots;

        INFO("round " << round);
        REQUIRE(result.mismatch == "");
    }

    // The script helps the check past the index's documented blind spot, and
    // a check that is helped most of the time checks little. So how often it
    // was helped is held down here.
    INFO(blind_spots << " blind spots in " << advances << " advances");
    CHECK(advances > 10'000);
    CHECK(blind_spots * 100 < advances);
}

TEST_CASE("an index of many thousand lines is the index of its text, however it was fed") {
    std::mt19937_64 random(42);
    std::string text;
    for (int line = 0; line < 20'000; ++line) text += SomeLine(random);
    IndexOptions options;
    options.max_line_bytes = 100'000;
    options.read_chunk_bytes = 1 + random() % 5000;
    MemorySource source("");
    LineIndex index(source, options);

    // Fed in slices of any size, and read with budgets of any size.
    std::size_t fed = 0;
    while (fed < text.size() || index.ScannedBytes() < text.size()) {
        const std::size_t slice = std::min<std::size_t>(random() % 200'000, text.size() - fed);
        source.Append(std::string_view(text).substr(fed, slice));
        fed += slice;

        index.Advance(1 + random() % 150'000);
    }

    IndexRules rules;
    rules.max_line_bytes = options.max_line_bytes;
    const std::string mismatch = Mismatch(index, text, rules);
    REQUIRE(mismatch == "");
    REQUIRE(index.LineCount() > 20'000);

    // Gone through in order, from anywhere and for any length, the lines are
    // the ones asked for one at a time.
    for (int probe = 0; probe < 200; ++probe) {
        const std::uint64_t first = random() % (index.LineCount() + 10);
        const std::size_t count = random() % 700;
        const std::vector<taildex::index::LineSpan> lines = index.Lines(first, count);

        const std::uint64_t expected_count =
            first >= index.LineCount() ? 0 : std::min<std::uint64_t>(count, index.LineCount() - first);
        REQUIRE(lines.size() == expected_count);
        for (std::size_t i = 0; i < lines.size(); ++i) {
            const taildex::index::LineSpan one = index.Line(first + i);
            INFO("line " << first + i);
            REQUIRE(lines[i].offset == one.offset);
            REQUIRE(lines[i].length == one.length);
            REQUIRE(lines[i].cut == one.cut);
            REQUIRE(lines[i].starts_record == one.starts_record);
        }
    }
}

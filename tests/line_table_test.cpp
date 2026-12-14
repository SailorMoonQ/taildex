// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "index/line_table.h"

using taildex::index::kBlockLines;
using taildex::index::LineEntry;
using taildex::index::LineTable;

namespace {

// A stride from one of the three widths a block can be packed with, short
// ones by far the most often, as in a log.
std::uint32_t SomeStride(std::mt19937_64& random) {
    const std::uint64_t kind = random() % 100;
    if (kind < 90) return 1 + static_cast<std::uint32_t>(random() % 200);
    if (kind < 98) return 256 + static_cast<std::uint32_t>(random() % 60'000);

    return 65'536 + static_cast<std::uint32_t>(random() % 3'000'000);
}

}  // namespace

TEST_CASE("an empty table has no lines and ends at zero") {
    const LineTable table;

    CHECK(table.Size() == 0);
    CHECK(table.EndOffset() == 0);
}

TEST_CASE("every line of a table is where the strides before it put it") {
    std::mt19937_64 random(7);
    LineTable table;
    std::vector<LineEntry> expected;

    std::uint64_t offset = 0;
    for (std::size_t line = 0; line < 10 * kBlockLines + 17; ++line) {
        const std::uint32_t stride = SomeStride(random);
        const auto flags = static_cast<std::uint8_t>(random() % 4);
        table.Append(stride, flags);
        expected.push_back({offset, stride, flags});
        offset += stride;
    }

    REQUIRE(table.Size() == expected.size());
    CHECK(table.EndOffset() == offset);
    for (std::size_t line = 0; line < expected.size(); ++line) {
        const LineEntry entry = table.At(line);
        INFO("line " << line);
        REQUIRE(entry.offset == expected[line].offset);
        REQUIRE(entry.stride == expected[line].stride);
        REQUIRE(entry.flags == expected[line].flags);
    }
}

TEST_CASE("a block whose longest stride is at the edge of a width keeps every stride") {
    // 255 and 65535 are the most one and two bytes hold; one more needs the
    // next width.
    for (const std::uint32_t longest : {255U, 256U, 65'535U, 65'536U}) {
        LineTable table;
        for (std::size_t line = 0; line < kBlockLines; ++line) {
            table.Append(line == 100 ? longest : 7, 0);
        }
        table.Append(3, 0);

        INFO("longest stride " << longest);
        CHECK(table.At(100).stride == longest);
        CHECK(table.At(101).offset == 100 * 7 + std::uint64_t{longest});
        CHECK(table.At(kBlockLines).offset == (kBlockLines - 1) * 7 + std::uint64_t{longest});
    }
}

TEST_CASE("a table holds the widest stride a line can have") {
    LineTable table;
    const std::uint32_t widest = 0xFFFF'FFFFU;

    for (std::size_t line = 0; line < kBlockLines; ++line) table.Append(widest, 0);
    table.Append(5, 1);

    CHECK(table.At(kBlockLines - 1).stride == widest);
    CHECK(table.At(kBlockLines).offset == std::uint64_t{widest} * kBlockLines);
    CHECK(table.At(kBlockLines).stride == 5);
}

TEST_CASE("a cleared table starts again from nothing") {
    LineTable table;
    for (std::size_t line = 0; line < kBlockLines + 3; ++line) table.Append(10, 0);

    table.Clear();
    table.Append(4, 0);

    CHECK(table.Size() == 1);
    CHECK(table.At(0).offset == 0);
    CHECK(table.EndOffset() == 4);
}

TEST_CASE("short lines cost about two bytes each") {
    LineTable table;
    const std::size_t lines = 1000 * kBlockLines;

    for (std::size_t line = 0; line < lines; ++line) table.Append(40, 0);

    // One stride byte and one flag byte a line, and the block headers.
    CHECK(static_cast<double>(table.MemoryBytes()) / static_cast<double>(lines) < 2.5);
}

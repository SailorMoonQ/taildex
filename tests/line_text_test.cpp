// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "format/format.h"
#include "index/line_index.h"
#include "taildex/memory_source.h"
#include "taildex/source.h"
#include "text/clean.h"
#include "text/line_text.h"

using taildex::MemorySource;
using taildex::index::IndexOptions;
using taildex::index::LineIndex;
using taildex::text::LineText;
using taildex::text::ReadLineText;

namespace {

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();

// Characters of one, two, three and four bytes.
constexpr std::string_view kCharacters[] = {"a", "Z", " ", "\xC3\xA9", "\xD0\x96", "\xE8\xAA\xAD", "\xE2\x82\xAC", "\xF0\x9F\x9F\xA2"};

std::string RandomLine(std::mt19937_64& random, std::size_t characters) {
    std::string line;
    for (std::size_t i = 0; i < characters; ++i) line += kCharacters[random() % std::size(kCharacters)];

    return line;
}

IndexOptions LongestLine(std::uint32_t max_line_bytes) {
    IndexOptions options;
    options.max_line_bytes = max_line_bytes;
    return options;
}

std::vector<std::string> TextsOf(MemorySource& source, const LineIndex& index) {
    std::vector<std::string> texts;
    for (std::uint64_t line = 0; line < index.LineCount(); ++line) {
        texts.push_back(ReadLineText(source, index, line).text);
    }

    return texts;
}

// A source whose bytes cannot be read.
class BrokenSource final : public taildex::Source {
 public:
    explicit BrokenSource(std::string bytes) : inner_(std::move(bytes)) {}

    void Break() { broken_ = true; }

    taildex::SourceState Stat() override { return inner_.Stat(); }
    taildex::Chunk Read(std::uint64_t offset, std::size_t max) override {
        if (!broken_) return inner_.Read(offset, max);

        taildex::Chunk chunk;
        chunk.error = "input/output error";
        return chunk;
    }

 private:
    MemorySource inner_;
    bool broken_ = false;
};

}  // namespace

TEST_CASE("the text of a line is its bytes") {
    MemorySource source("one\r\nd\xC3\xA9lai \xF0\x9F\x9F\xA2\n\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    const std::vector<std::string> texts = TextsOf(source, index);

    CHECK(texts == std::vector<std::string>{"one", "d\xC3\xA9lai \xF0\x9F\x9F\xA2", ""});
}

TEST_CASE("the text of a line has no escape sequences and no ill-formed bytes") {
    MemorySource source("\x1b[31mred\x1b[0m and \xFF plain\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    const LineText line = ReadLineText(source, index, 0);

    CHECK(line.text == "red and \xEF\xBF\xBD plain");
    CHECK(line.error.empty());
}

TEST_CASE("a character a cut fell inside goes whole to the piece it began in") {
    // Seven bytes and a limit of four: the cut falls after the first byte of
    // the euro sign.
    MemorySource source("abc\xE2\x82\xAC" "d\n");
    LineIndex index(source, LongestLine(4));
    index.Advance(kNoBudget);

    const std::vector<std::string> texts = TextsOf(source, index);

    CHECK(texts == std::vector<std::string>{"abc\xE2\x82\xAC", "d"});
}

TEST_CASE("the pieces of a cut line, one after the other, are the line") {
    std::mt19937_64 random(5);

    for (int round = 0; round < 3000; ++round) {
        const std::string line = RandomLine(random, random() % 30);
        const auto max_line_bytes = static_cast<std::uint32_t>(1 + random() % 9);
        MemorySource source(line + "\n");
        LineIndex index(source, LongestLine(max_line_bytes));
        index.Advance(kNoBudget);

        std::string joined;
        for (const std::string& piece : TextsOf(source, index)) {
            INFO("round " << round << ", a piece of \"" << line << "\" cut at " << max_line_bytes);
            REQUIRE(taildex::text::ToValidUtf8(piece) == piece);
            joined += piece;
        }

        INFO("round " << round << ", \"" << line << "\" cut at " << max_line_bytes);
        REQUIRE(joined == line);
    }
}

TEST_CASE("pieces of a line of ill-formed bytes are still well-formed text") {
    std::mt19937_64 random(6);

    for (int round = 0; round < 3000; ++round) {
        std::string line;
        for (std::size_t i = random() % 24; i > 0; --i) {
            // Never '\n', which would end the line, and often a byte above ASCII.
            const auto byte = static_cast<char>(random() % 2 == 0 ? 0x80 + random() % 0x80 : 'a' + random() % 26);
            line.push_back(byte);
        }
        MemorySource source(line + "\n");
        LineIndex index(source, LongestLine(static_cast<std::uint32_t>(1 + random() % 6)));
        index.Advance(kNoBudget);

        for (const std::string& piece : TextsOf(source, index)) {
            INFO("round " << round);
            REQUIRE(taildex::text::ToValidUtf8(piece) == piece);
        }
    }
}

TEST_CASE("a line that cannot be read says why") {
    BrokenSource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.Break();
    const LineText line = ReadLineText(source, index, 1);

    CHECK(line.text.empty());
    CHECK(line.error == "input/output error");
}

TEST_CASE("the text of a line read back is what its format reads") {
    using namespace std::chrono_literals;
    const std::unique_ptr<taildex::format::Format> format = taildex::format::SpdlogFormat(0s);
    MemorySource source("[2026-12-14 07:40:31.852] [camera] [\x1b[33m\x1b[1mwarning\x1b[m] coloured warning\n");
    IndexOptions options;
    options.format = format.get();
    LineIndex index(source, options);
    index.Advance(kNoBudget);

    const LineText line = ReadLineText(source, index, 0);
    const taildex::format::ParsedLine parsed = format->Parse(line.text);

    CHECK(index.Line(0).level == taildex::format::Level::kWarn);
    CHECK(parsed.level == taildex::format::Level::kWarn);
    CHECK(parsed.name == "camera");
    CHECK(parsed.message == "coloured warning");
}

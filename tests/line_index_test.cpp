// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "index/line_index.h"
#include "synth/synthetic_log.h"
#include "taildex/memory_source.h"
#include "taildex/source.h"

using taildex::Chunk;
using taildex::MemorySource;
using taildex::Source;
using taildex::SourceCondition;
using taildex::SourceState;
using taildex::index::Advanced;
using taildex::index::IndexOptions;
using taildex::index::LineIndex;
using taildex::index::LineSpan;

namespace {

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();

IndexOptions LongestLine(std::uint32_t max_line_bytes) {
    IndexOptions options;
    options.max_line_bytes = max_line_bytes;
    return options;
}

// The text of every line of `index`, read back from `source`.
std::vector<std::string> TextsOf(const LineIndex& index, Source& source) {
    std::vector<std::string> texts;
    for (std::uint64_t line = 0; line < index.LineCount(); ++line) {
        const LineSpan span = index.Line(line);
        texts.emplace_back(source.Read(span.offset, span.length).bytes);
    }

    return texts;
}

std::vector<bool> CutsOf(const LineIndex& index) {
    std::vector<bool> cuts;
    for (std::uint64_t line = 0; line < index.LineCount(); ++line) cuts.push_back(index.Line(line).cut);

    return cuts;
}

using Texts = std::vector<std::string>;

// A source that hands out one byte a read, whatever it is asked for.
class OneByteSource final : public Source {
 public:
    explicit OneByteSource(std::string bytes) : inner_(std::move(bytes)) {}

    SourceState Stat() override { return inner_.Stat(); }
    Chunk Read(std::uint64_t offset, std::size_t max) override {
        return inner_.Read(offset, std::min<std::size_t>(max, 1));
    }

 private:
    MemorySource inner_;
};

// A source that says it holds more than it does, as a file does that was cut
// between being asked its size and being read.
class OverstatingSource final : public Source {
 public:
    explicit OverstatingSource(std::string bytes) : inner_(std::move(bytes)) {}

    SourceState Stat() override {
        SourceState state = inner_.Stat();
        state.size += 10;
        return state;
    }
    Chunk Read(std::uint64_t offset, std::size_t max) override { return inner_.Read(offset, max); }

 private:
    MemorySource inner_;
};

// A source whose size can be asked and whose bytes cannot be read.
class UnreadableBytesSource final : public Source {
 public:
    SourceState Stat() override {
        SourceState state;
        state.condition = SourceCondition::kReadable;
        state.size = 100;
        state.incarnation = 1;
        return state;
    }
    Chunk Read(std::uint64_t, std::size_t) override {
        Chunk chunk;
        chunk.error = "input/output error";
        return chunk;
    }
};

// `line_count` lines of the same `line_bytes` bytes, the '\n' included, that
// are never all in memory: a stream as large as a test wants.
class RepeatingSource final : public Source {
 public:
    RepeatingSource(std::size_t line_bytes, std::uint64_t line_count)
        : two_lines_(2 * line_bytes, 'x'), line_bytes_(line_bytes), size_(line_bytes * line_count) {
        two_lines_[line_bytes - 1] = '\n';
        two_lines_[2 * line_bytes - 1] = '\n';
    }

    SourceState Stat() override {
        SourceState state;
        state.condition = SourceCondition::kReadable;
        state.size = size_;
        state.incarnation = 1;
        return state;
    }
    Chunk Read(std::uint64_t offset, std::size_t max) override {
        Chunk chunk;
        if (offset >= size_) return chunk;

        const auto in_line = static_cast<std::size_t>(offset % line_bytes_);
        const std::size_t length = static_cast<std::size_t>(
            std::min<std::uint64_t>({max, line_bytes_, size_ - offset}));
        chunk.bytes = std::string_view(two_lines_).substr(in_line, length);
        return chunk;
    }

 private:
    std::string two_lines_;
    std::size_t line_bytes_;
    std::uint64_t size_;
};

}  // namespace

TEST_CASE("a stream with no bytes has no lines") {
    MemorySource source("");
    LineIndex index(source, IndexOptions{});

    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(index.LineCount() == 0);
    CHECK(advanced.caught_up);
    CHECK(advanced.condition == SourceCondition::kReadable);
}

TEST_CASE("each line is where its bytes are") {
    MemorySource source("one\ntwo\n\nfour\n");
    LineIndex index(source, IndexOptions{});

    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(TextsOf(index, source) == Texts{"one", "two", "", "four"});
    CHECK(advanced.lines_added == 4);
    CHECK(advanced.caught_up);
}

TEST_CASE("bytes after the last line end are not a line until it comes") {
    MemorySource source("one\ntw");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);
    const Texts before = TextsOf(index, source);

    source.Append("o\n");
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(before == Texts{"one"});
    CHECK(TextsOf(index, source) == Texts{"one", "two"});
    CHECK(advanced.lines_added == 1);
    CHECK_FALSE(advanced.started_over);
}

TEST_CASE("a carriage return before the line end is not in the line") {
    MemorySource source("a\r\nb\rc\n\r\n");
    LineIndex index(source, IndexOptions{});

    index.Advance(kNoBudget);

    CHECK(TextsOf(index, source) == Texts{"a", "b\rc", ""});
}

TEST_CASE("a carriage return and its line end can arrive apart") {
    MemorySource source("a\r");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.Append("\nb\n");
    index.Advance(kNoBudget);

    CHECK(TextsOf(index, source) == Texts{"a", "b"});
}

TEST_CASE("a line longer than the longest allowed is cut into pieces") {
    MemorySource source("abcdefghij\nxy\n");
    LineIndex index(source, LongestLine(4));

    index.Advance(kNoBudget);

    CHECK(TextsOf(index, source) == Texts{"abcd", "efgh", "ij", "xy"});
    CHECK(CutsOf(index) == std::vector<bool>{true, true, false, false});
}

TEST_CASE("a line of exactly the longest length is not cut") {
    MemorySource source("abcd\nxy\n");
    LineIndex index(source, LongestLine(4));

    index.Advance(kNoBudget);

    CHECK(TextsOf(index, source) == Texts{"abcd", "xy"});
    CHECK(CutsOf(index) == std::vector<bool>{false, false});
}

TEST_CASE("an over-long line is cut before its line end arrives") {
    MemorySource source("abcdef");
    LineIndex index(source, LongestLine(4));
    index.Advance(kNoBudget);
    const Texts before = TextsOf(index, source);

    source.Append("\n");
    index.Advance(kNoBudget);

    CHECK(before == Texts{"abcd"});
    CHECK(TextsOf(index, source) == Texts{"abcd", "ef"});
    CHECK(CutsOf(index) == std::vector<bool>{true, false});
}

TEST_CASE("a stream that got shorter starts the index over") {
    MemorySource source("one\ntwo\nthree\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);
    const std::uint64_t generation = index.Generation();

    source.Truncate(4);
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(advanced.started_over);
    CHECK(advanced.lines_added == 1);
    CHECK(index.Generation() == generation + 1);
    CHECK(TextsOf(index, source) == Texts{"one"});
}

TEST_CASE("a stream cut to nothing and written longer than it was starts over") {
    MemorySource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.Truncate(0);
    source.Append("alpha\nbeta\ngamma\n");
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(advanced.started_over);
    CHECK(TextsOf(index, source) == Texts{"alpha", "beta", "gamma"});
}

TEST_CASE("a log cut in place and written on is seen to have changed, wherever its lines fall") {
    // One line printed over and over, after a first line of some length. Cut
    // to nothing, the log carries on with the repeated line alone and is soon
    // longer than it was. Below the old read position the bytes are then the
    // same repeated line as before whenever the first line's length is a
    // multiple of the repeated line's, so the end of what was read cannot tell
    // the two streams apart. The start can.
    const std::string repeated = "retry\n";
    int missed = 0;

    for (std::size_t first_line_bytes = 1; first_line_bytes <= 48; ++first_line_bytes) {
        std::string before = std::string(first_line_bytes - 1, '#') + "\n";
        for (int i = 0; i < 40; ++i) before += repeated;
        MemorySource source(before);
        LineIndex index(source, IndexOptions{});
        index.Advance(kNoBudget);

        source.Truncate(0);
        for (int i = 0; i < 60; ++i) source.Append(repeated);
        const Advanced advanced = index.Advance(kNoBudget);

        if (!advanced.started_over) ++missed;
    }

    CHECK(missed == 0);
}

TEST_CASE("a stream written again to the same length with other bytes starts over") {
    MemorySource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.Truncate(0);
    source.Append("abc\nxy\n\n");
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(advanced.started_over);
    CHECK(TextsOf(index, source) == Texts{"abc", "xy", ""});
}

TEST_CASE("the blind spot: a stream rewritten with the same start and the same end is taken for the same") {
    // Documented in line_index.h, and pinned here so that the sentence stays
    // true: only the first kHeadBytes and the last kTailBytes read are looked
    // at again.
    const std::string start(taildex::index::kHeadBytes, 'h');
    const std::string end = std::string(taildex::index::kTailBytes - 1, 't') + "\n";
    MemorySource source(start + "\nold line\nold line\n" + end);
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    // The same length between the two places, and six lines where two were.
    source.Truncate(0);
    source.Append(start + "\nnew\nnew\nnew\nnew\nx\n" + end);
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK_FALSE(advanced.started_over);
    CHECK(index.LineCount() == 4);
}

TEST_CASE("a replaced stream starts over even when the new one is longer") {
    MemorySource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.Replace("one\ntwo\nthree\n");
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(advanced.started_over);
    CHECK(advanced.lines_added == 3);
    CHECK(TextsOf(index, source) == Texts{"one", "two", "three"});
}

TEST_CASE("a stream that only grew does not start over") {
    MemorySource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);
    const std::uint64_t generation = index.Generation();

    source.Append("three\n");
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK_FALSE(advanced.started_over);
    CHECK(index.Generation() == generation);
    CHECK(TextsOf(index, source) == Texts{"one", "two", "three"});
}

TEST_CASE("a removed stream leaves no lines, and its successor is read from the start") {
    MemorySource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.Remove();
    const Advanced removed = index.Advance(kNoBudget);
    const std::uint64_t lines_while_absent = index.LineCount();
    source.Append("three\n");
    const Advanced again = index.Advance(kNoBudget);

    CHECK(removed.started_over);
    CHECK(removed.condition == SourceCondition::kAbsent);
    CHECK(lines_while_absent == 0);
    CHECK_FALSE(again.started_over);
    CHECK(TextsOf(index, source) == Texts{"three"});
}

TEST_CASE("an unreadable stream says why and keeps what was read") {
    MemorySource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.MakeUnreadable("permission denied");
    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(advanced.condition == SourceCondition::kUnreadable);
    CHECK(advanced.error == "permission denied");
    CHECK_FALSE(advanced.caught_up);
    CHECK_FALSE(advanced.started_over);
    CHECK(index.LineCount() == 2);
}

TEST_CASE("bytes that cannot be read are an error, not an empty stream") {
    UnreadableBytesSource source;
    LineIndex index(source, IndexOptions{});

    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(advanced.condition == SourceCondition::kUnreadable);
    CHECK(advanced.error == "input/output error");
    CHECK_FALSE(advanced.caught_up);
    CHECK(index.LineCount() == 0);
}

TEST_CASE("a budget limits how much one advance reads") {
    MemorySource source("one\ntwo\nthree\n");
    LineIndex index(source, IndexOptions{});

    const Advanced first = index.Advance(5);
    const std::uint64_t scanned_after_first = index.ScannedBytes();
    const Texts lines_after_first = TextsOf(index, source);
    const Advanced second = index.Advance(kNoBudget);

    CHECK(scanned_after_first == 5);
    CHECK(lines_after_first == Texts{"one"});
    CHECK_FALSE(first.caught_up);
    CHECK(second.caught_up);
    CHECK(second.lines_added == 2);
    CHECK(TextsOf(index, source) == Texts{"one", "two", "three"});
}

TEST_CASE("a budget of nothing reads nothing and still sees a new stream") {
    MemorySource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});
    index.Advance(kNoBudget);

    source.Replace("three\n");
    const Advanced advanced = index.Advance(0);

    CHECK(advanced.started_over);
    CHECK(advanced.lines_added == 0);
    CHECK_FALSE(advanced.caught_up);
    CHECK(index.LineCount() == 0);
}

TEST_CASE("a source that hands out a byte at a time gives the same lines") {
    const std::string text = "one\r\ntwo\n\nabcdefghij\n";
    OneByteSource source(text);
    MemorySource whole(text);
    LineIndex index(source, LongestLine(4));

    const Advanced advanced = index.Advance(kNoBudget);

    CHECK(advanced.caught_up);
    CHECK(TextsOf(index, whole) == Texts{"one", "two", "", "abcd", "efgh", "ij"});
}

TEST_CASE("a source that holds less than it said is not caught up with") {
    OverstatingSource source("one\ntwo\n");
    LineIndex index(source, IndexOptions{});

    const Advanced advanced = index.Advance(kNoBudget);

    CHECK_FALSE(advanced.caught_up);
    CHECK(advanced.error.empty());
    CHECK(index.LineCount() == 2);
    CHECK(index.ScannedBytes() == 8);
}

TEST_CASE("lines past four gibibytes are found") {
    const std::size_t mebibyte = 1024 * 1024;
    const std::uint64_t line_count = 5 * 1024;
    RepeatingSource source(mebibyte, line_count);
    IndexOptions options;
    options.max_line_bytes = 2 * 1024 * 1024;
    options.read_chunk_bytes = mebibyte;
    LineIndex index(source, options);

    const Advanced advanced = index.Advance(kNoBudget);
    const LineSpan far = index.Line(5000);

    CHECK(advanced.caught_up);
    CHECK(index.LineCount() == line_count);
    CHECK(far.offset == std::uint64_t{5000} * mebibyte);
    CHECK(far.offset > std::numeric_limits<std::uint32_t>::max());
    CHECK(far.length == mebibyte - 1);
    CHECK_FALSE(far.cut);
}

TEST_CASE("an index of a flood costs under three bytes a line") {
    const taildex::synth::GeneratedLog flood = taildex::synth::Generate(taildex::synth::FloodSpec(600));
    MemorySource source(flood.text);
    LineIndex index(source, IndexOptions{});

    index.Advance(kNoBudget);

    REQUIRE(index.LineCount() == static_cast<std::uint64_t>(flood.counts.total));
    CHECK(static_cast<double>(index.MemoryBytes()) / static_cast<double>(index.LineCount()) < 3.0);
}

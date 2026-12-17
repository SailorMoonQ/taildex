// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// Which lines begin a record, and how severe each line's record is. The
// Python lines are the ones Python wrote for format_test.cpp.
//
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "index/line_index.h"
#include "synth/synthetic_log.h"
#include "taildex/format.h"
#include "taildex/memory_source.h"
#include "taildex/source.h"

using taildex::MemorySource;
using taildex::Format;
using taildex::Level;
using taildex::index::IndexOptions;
using taildex::index::LineIndex;
using taildex::index::LineSpan;
using taildex::index::RecordSink;

namespace {

using namespace std::chrono_literals;

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();

// One letter a line: B where the line begins a record, - where it carries one on.
std::string RecordsOf(const LineIndex& index) {
    std::string records;
    for (std::uint64_t line = 0; line < index.LineCount(); ++line) {
        records.push_back(index.Line(line).starts_record ? 'B' : '-');
    }

    return records;
}

std::vector<Level> LevelsOf(const LineIndex& index) {
    std::vector<Level> levels;
    for (std::uint64_t line = 0; line < index.LineCount(); ++line) levels.push_back(index.Line(line).level);

    return levels;
}

std::uint64_t RecordCount(const LineIndex& index) {
    std::uint64_t records = 0;
    for (std::uint64_t line = 0; line < index.LineCount(); ++line) {
        if (index.Line(line).starts_record) ++records;
    }

    return records;
}

IndexOptions With(const Format& format) {
    IndexOptions options;
    options.format = &format;
    return options;
}

// A source that hands out one byte a read.
class OneByteSource final : public taildex::Source {
 public:
    explicit OneByteSource(std::string bytes) : inner_(std::move(bytes)) {}

    taildex::SourceState Stat() override { return inner_.Stat(); }
    taildex::Chunk Read(std::uint64_t offset, std::size_t max) override {
        return inner_.Read(offset, max < 1 ? max : 1);
    }

 private:
    MemorySource inner_;
};

// Keeps what it is told.
class ToldRecords final : public RecordSink {
 public:
    void OnRecord(std::uint64_t line, std::optional<std::int64_t> time_nanos, Level level) override {
        lines.push_back(line);
        times.push_back(time_nanos);
        levels.push_back(level);
    }

    std::vector<std::uint64_t> lines;
    std::vector<std::optional<std::int64_t>> times;
    std::vector<Level> levels;
};

const std::string kErrorWithTraceback =
    "2026-12-14 07:40:29,782 - planner.route - INFO - frame queue depth 3\n"
    "2026-12-14 07:40:29,782 - planner.route - ERROR - lookup failed\n"
    "Traceback (most recent call last):\n"
    "  File \"app.py\", line 14, in <module>\n"
    "    {}['missing']\n"
    "KeyError: 'missing'\n"
    "2026-12-14 07:40:29,782 - root - INFO - from the root logger\n";

}  // namespace

TEST_CASE("without a format every line is a record by itself, of no level") {
    MemorySource source(kErrorWithTraceback);
    LineIndex index(source, IndexOptions{});

    index.Advance(kNoBudget);

    CHECK(RecordsOf(index) == "BBBBBBB");
    CHECK(LevelsOf(index) == std::vector<Level>(7, Level::kNone));
}

TEST_CASE("a traceback belongs to the record above it and is as severe") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    MemorySource source(kErrorWithTraceback);
    LineIndex index(source, With(*format));

    index.Advance(kNoBudget);

    CHECK(RecordsOf(index) == "BB----B");
    CHECK(LevelsOf(index) == std::vector<Level>{Level::kInfo, Level::kError, Level::kError, Level::kError,
                                                Level::kError, Level::kError, Level::kInfo});
}

TEST_CASE("whoever asks is told of each record as it begins, with the time its line gave") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    MemorySource source(kErrorWithTraceback + "under the last record\n");
    IndexOptions options = With(*format);
    options.max_record_lines = 3;
    LineIndex index(source, options);
    ToldRecords told;

    index.Advance(kNoBudget, told);

    // Lines 0, 1 and 6 are Python's. With records of three lines at most,
    // lines 4 and 5 of the traceback are records by themselves, with no time.
    // The last line carries on the record at line 6 and is not told of.
    const std::optional<std::int64_t> python_time = 1'797'234'029'782'000'000;
    CHECK(RecordsOf(index) == "BB--BBB-");
    CHECK(told.lines == std::vector<std::uint64_t>{0, 1, 4, 5, 6});
    CHECK(told.times == std::vector<std::optional<std::int64_t>>{python_time, python_time, std::nullopt,
                                                                    std::nullopt, python_time});
    CHECK(told.levels ==
          std::vector<Level>{Level::kInfo, Level::kError, Level::kNone, Level::kNone, Level::kInfo});
}

TEST_CASE("records are told once each, however the stream is read") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    MemorySource source(kErrorWithTraceback);
    LineIndex index(source, With(*format));
    ToldRecords told;

    while (!index.Advance(7, told).caught_up) {
    }
    index.Advance(kNoBudget, told);

    CHECK(told.lines == std::vector<std::uint64_t>{0, 1, 6});
}

TEST_CASE("records are told only during the call that asked") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    MemorySource source(kErrorWithTraceback);
    LineIndex index(source, With(*format));
    ToldRecords told;
    index.Advance(kNoBudget, told);
    const std::size_t told_by_the_first_call = told.lines.size();

    source.Append("2026-12-14 07:40:29,782 - root - INFO - one more\n");
    index.Advance(kNoBudget);

    CHECK(index.LineCount() == 8);
    CHECK(told.lines.size() == told_by_the_first_call);
}

TEST_CASE("the records are the same when the stream comes a byte at a time") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    OneByteSource source(kErrorWithTraceback);
    LineIndex index(source, With(*format));

    index.Advance(kNoBudget);

    CHECK(RecordsOf(index) == "BB----B");
    CHECK(index.Line(4).level == Level::kError);
}

TEST_CASE("a coloured line is read through its colours, even a byte at a time") {
    const std::unique_ptr<Format> format = taildex::RcutilsFormat();
    OneByteSource source(
        "\x1b[33m[WARN] [1797234031.910694752] [planner.route]: retrying request 2\x1b[0m\n"
        "\x1b[0m[INFO] [1797234031.910692743] [camera_front]: frame queue depth 3\x1b[0m\n");
    LineIndex index(source, With(*format));

    index.Advance(kNoBudget);

    CHECK(RecordsOf(index) == "BB");
    CHECK(LevelsOf(index) == std::vector<Level>{Level::kWarn, Level::kInfo});
}

TEST_CASE("a record takes only so many lines, and the lines past them are records by themselves") {
    const std::unique_ptr<Format> format = taildex::RcutilsFormat();
    MemorySource source(
        "[ERROR] [1797234031.909233048] [planner]: it broke\n"
        "one\ntwo\nthree\nfour\n"
        "[INFO] [1797234031.909234940] [planner]: carrying on\n"
        "five\n");
    IndexOptions options = With(*format);
    options.max_record_lines = 3;
    LineIndex index(source, options);

    index.Advance(kNoBudget);

    // The record and two lines under it; then "three" and "four" stand alone.
    CHECK(RecordsOf(index) == "B--BBB-");
    CHECK(LevelsOf(index) == std::vector<Level>{Level::kError, Level::kError, Level::kError, Level::kNone,
                                                Level::kNone, Level::kInfo, Level::kInfo});
}

TEST_CASE("a stream that never writes a timestamp is a record a line") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    MemorySource source("retry 1\nretry 2\n    at step 3\nretry 4\n");
    LineIndex index(source, With(*format));

    index.Advance(kNoBudget);

    CHECK(RecordsOf(index) == "BBBB");
    CHECK(LevelsOf(index) == std::vector<Level>(4, Level::kNone));
}

// Reads "t " as the start of an info record, and of any other line says it
// is an error when it holds "FAIL".
class SaysOfLoneLines final : public Format {
 public:
    taildex::ParsedLine Parse(std::string_view line) const override {
        taildex::ParsedLine parsed;
        parsed.message = line;
        if (line.substr(0, 2) == "t ") {
            parsed.starts_record = true;
            parsed.level = Level::kInfo;
        } else if (line.find("FAIL") != std::string_view::npos) {
            parsed.level = Level::kError;
        }

        return parsed;
    }
};

TEST_CASE("a line that is a record by itself is as severe as its format says, and one under a record as the record") {
    const SaysOfLoneLines format;
    MemorySource source(
        "starting\n"
        "FAIL before any record\n"
        "t a record\n"
        "FAIL under the record\n"
        "past what the record takes\n"
        "FAIL past it too\n");
    IndexOptions options = With(format);
    options.max_record_lines = 2;
    ToldRecords told;
    LineIndex index(source, options);

    index.Advance(kNoBudget, told);

    CHECK(RecordsOf(index) == "BBB-BB");
    // The line under the record is the record's, whatever it says of itself.
    CHECK(LevelsOf(index) == std::vector<Level>{Level::kNone, Level::kError, Level::kInfo, Level::kInfo,
                                                Level::kNone, Level::kError});
    // Whoever counts records by level is told the same.
    CHECK(told.levels == std::vector<Level>{Level::kNone, Level::kError, Level::kInfo, Level::kNone, Level::kError});
}

TEST_CASE("the pieces of a cut line are one record, and lines under it still join it") {
    const std::unique_ptr<Format> format = taildex::RcutilsFormat();
    const std::string long_message(100, 'x');
    MemorySource source(
        "[WARN] [1797234031.909231969] [planner]: " + long_message + "\n"
        "under it\n"
        "[INFO] [1797234031.909234940] [planner]: next\n");
    IndexOptions options = With(*format);
    options.max_line_bytes = 60;
    LineIndex index(source, options);

    index.Advance(kNoBudget);

    // 141 bytes cut at 60: three pieces. Only the first begins the record.
    CHECK(RecordsOf(index) == "B---B");
    CHECK(LevelsOf(index) == std::vector<Level>{Level::kWarn, Level::kWarn, Level::kWarn, Level::kWarn, Level::kInfo});
    CHECK(index.Line(0).cut);
    CHECK(index.Line(1).cut);
    CHECK_FALSE(index.Line(2).cut);
}

TEST_CASE("the rest of a cut line that looks like a record is still the rest of a line") {
    const std::unique_ptr<Format> format = taildex::RcutilsFormat();
    const std::string record = "[INFO] [1797234031.909234940] [planner]: next";
    // A line of two such records back to back, cut exactly between them.
    MemorySource source(record + record + "\n");
    IndexOptions options = With(*format);
    options.max_line_bytes = static_cast<std::uint32_t>(record.size());
    LineIndex index(source, options);

    index.Advance(kNoBudget);

    CHECK(RecordsOf(index) == "B-");
}

TEST_CASE("a carriage return is not shown to the format") {
    const std::unique_ptr<Format> format = taildex::IsoLevelNameFormat(0s);
    MemorySource source("2023-11-14T22:13:20Z\r\nunder it\r\n");
    LineIndex index(source, With(*format));

    index.Advance(kNoBudget);

    // With its '\r' the first line would not be a timestamp and nothing more.
    CHECK(RecordsOf(index) == "B-");
}

TEST_CASE("a new stream does not carry on the old one's record") {
    const std::unique_ptr<Format> format = taildex::RcutilsFormat();
    MemorySource source("[ERROR] [1797234031.909233048] [planner]: it broke\n");
    LineIndex index(source, With(*format));
    index.Advance(kNoBudget);

    source.Replace("no timestamp here\nnor here\n");
    index.Advance(kNoBudget);

    CHECK(RecordsOf(index) == "BB");
    CHECK(LevelsOf(index) == std::vector<Level>(2, Level::kNone));
}

TEST_CASE("a format is shown the beginning of a line, and what lies past it is not read") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    // The level of the first line is past the first kClassifyBytes; of the
    // second, within them with a long message after.
    const std::string long_name(taildex::index::kClassifyBytes, 'n');
    const std::string long_message(4 * taildex::index::kClassifyBytes, 'm');
    MemorySource source(
        "2026-12-14 07:40:29,782 - root - WARNING - a record above\n"
        "2026-12-14 07:40:29,782 - " + long_name + " - ERROR - out of reach\n"
        "2026-12-14 07:40:29,782 - root - ERROR - " + long_message + "\n");
    LineIndex index(source, With(*format));

    index.Advance(kNoBudget);

    // The second line begins with a timestamp, so it begins a record, and is
    // not taken for more of the warning above it. Its level was not seen.
    CHECK(RecordsOf(index) == "BBB");
    CHECK(LevelsOf(index) == std::vector<Level>{Level::kWarn, Level::kNone, Level::kError});
}

TEST_CASE("the built-in flood is five records a second, each of 101 lines") {
    // Five stamped lines a second and a hundred raw ones after each: with no
    // timestamp of their own the raw lines carry on the stamped line above.
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    const taildex::synth::GeneratedLog flood = taildex::synth::Generate(taildex::synth::FloodSpec(10));
    MemorySource source(flood.text);
    LineIndex index(source, With(*format));

    index.Advance(kNoBudget);

    CHECK(index.LineCount() == 5050);
    CHECK(RecordCount(index) == 50);
}

TEST_CASE("with records of at most 64 lines the flood is 38 records for each stamped line") {
    const std::unique_ptr<Format> format = taildex::PythonLoggingFormat(0s);
    const taildex::synth::GeneratedLog flood = taildex::synth::Generate(taildex::synth::FloodSpec(10));
    MemorySource source(flood.text);
    IndexOptions options = With(*format);
    options.max_record_lines = 64;
    LineIndex index(source, options);

    index.Advance(kNoBudget);

    // The stamped line and 63 under it are one record; the other 37 raw
    // lines are a record each.
    CHECK(RecordCount(index) == 50 * 38);
}

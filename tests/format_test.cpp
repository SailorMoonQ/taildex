// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// WHERE THESE LINES COME FROM. Every line in the tables below was written by
// the logger it is named for, running a few made-up messages:
//
//   Python 3.10 logging, with the format string of the logging HOWTO
//   spdlog 1.9.2, with its default pattern
//   rcutils 5.1 (ROS 2 Humble), with its default console format
//
// with the clock in UTC. They are here byte for byte, with two exceptions:
// the path in the Python traceback was shortened, and escape sequences are
// written as \x1b. The times expected of them are the times the loggers
// themselves reported (Python's `record.created`), or Python's datetime
// applied to the text.
//
// The fourth format, an ISO timestamp with a level and a name, is no one
// logger's; its lines were written by hand.
//
#include <chrono>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "format/format.h"
#include "text/clean.h"

using taildex::format::Format;
using taildex::format::Level;
using taildex::format::LevelNamed;
using taildex::format::ParsedLine;

namespace {

using namespace std::chrono_literals;

// What a line is expected to say. A line that begins no record is all message.
struct Expected {
    std::string_view line;
    bool starts_record;
    std::int64_t time_nanos;
    Level level;
    std::string_view name;
    std::string_view message;
};

constexpr std::int64_t kPythonTime = 1'797'234'029'782'000'000;
constexpr std::int64_t kSpdlogTime = 1'797'234'031'852'000'000;

constexpr Expected kPythonLines[] = {
    {"2026-12-14 07:40:29,782 - planner.route - DEBUG - cycle finished, ms 12",
     true, kPythonTime, Level::kDebug, "planner.route", "cycle finished, ms 12"},
    {"2026-12-14 07:40:29,782 - planner.route - INFO - frame queue depth 3",
     true, kPythonTime, Level::kInfo, "planner.route", "frame queue depth 3"},
    {"2026-12-14 07:40:29,782 - planner.route - WARNING - retrying request 2",
     true, kPythonTime, Level::kWarn, "planner.route", "retrying request 2"},
    // The message has the separator in it; only the first three separate.
    {"2026-12-14 07:40:29,782 - planner.route - ERROR - checksum mismatch - on packet 7",
     true, kPythonTime, Level::kError, "planner.route", "checksum mismatch - on packet 7"},
    {"2026-12-14 07:40:29,782 - planner.route - CRITICAL - giving up",
     true, kPythonTime, Level::kFatal, "planner.route", "giving up"},
    // A level the program made up: a record, of no level taildex knows.
    {"2026-12-14 07:40:29,782 - planner.route - Level 25 - a custom level",
     true, kPythonTime, Level::kNone, "planner.route", "a custom level"},
    {"2026-12-14 07:40:29,782 - planner.route - ERROR - lookup failed",
     true, kPythonTime, Level::kError, "planner.route", "lookup failed"},
    // The traceback Python wrote under that record.
    {"Traceback (most recent call last):", false, 0, Level::kNone, "", "Traceback (most recent call last):"},
    {"  File \"app.py\", line 14, in <module>", false, 0, Level::kNone, "",
     "  File \"app.py\", line 14, in <module>"},
    {"    {}['missing']", false, 0, Level::kNone, "", "    {}['missing']"},
    {"KeyError: 'missing'", false, 0, Level::kNone, "", "KeyError: 'missing'"},
    {"2026-12-14 07:40:29,782 - root - INFO - from the root logger",
     true, kPythonTime, Level::kInfo, "root", "from the root logger"},
};

constexpr Expected kSpdlogLines[] = {
    {"[2026-12-14 07:40:31.852] [planner] [trace] cycle finished, ms 12",
     true, kSpdlogTime, Level::kTrace, "planner", "cycle finished, ms 12"},
    {"[2026-12-14 07:40:31.852] [planner] [debug] frame queue depth 3",
     true, kSpdlogTime, Level::kDebug, "planner", "frame queue depth 3"},
    {"[2026-12-14 07:40:31.852] [planner] [info] published batch 9",
     true, kSpdlogTime, Level::kInfo, "planner", "published batch 9"},
    {"[2026-12-14 07:40:31.852] [planner] [warning] retrying request 2",
     true, kSpdlogTime, Level::kWarn, "planner", "retrying request 2"},
    {"[2026-12-14 07:40:31.852] [planner] [error] checksum mismatch [on] packet 7",
     true, kSpdlogTime, Level::kError, "planner", "checksum mismatch [on] packet 7"},
    {"[2026-12-14 07:40:31.852] [planner] [critical] giving up",
     true, kSpdlogTime, Level::kFatal, "planner", "giving up"},
    // A call site that gave its location: it stays at the front of the message.
    {"[2026-12-14 07:40:31.852] [planner] [info] [spd.cpp:10] with a source location",
     true, kSpdlogTime, Level::kInfo, "planner", "[spd.cpp:10] with a source location"},
    // A logger with no name writes no bracket for it.
    {"[2026-12-14 07:40:31.852] [info] from a logger with no name",
     true, kSpdlogTime, Level::kInfo, "", "from a logger with no name"},
    // The colour sink wraps the level in escape sequences.
    {"[2026-12-14 07:40:31.852] [camera] [\x1b[32minfo\x1b[m] coloured info",
     true, kSpdlogTime, Level::kInfo, "camera", "coloured info"},
    {"[2026-12-14 07:40:31.852] [camera] [\x1b[33m\x1b[1mwarning\x1b[m] coloured warning",
     true, kSpdlogTime, Level::kWarn, "camera", "coloured warning"},
    {"[2026-12-14 07:40:31.852] [camera] [\x1b[31m\x1b[1merror\x1b[m] coloured error",
     true, kSpdlogTime, Level::kError, "camera", "coloured error"},
};

constexpr Expected kRcutilsLines[] = {
    {"[DEBUG] [1797234031.909206712] [planner]: cycle finished, ms 12",
     true, 1'797'234'031'909'206'712, Level::kDebug, "planner", "cycle finished, ms 12"},
    {"[INFO] [1797234031.909229900] [camera_front]: frame queue depth 3",
     true, 1'797'234'031'909'229'900, Level::kInfo, "camera_front", "frame queue depth 3"},
    {"[WARN] [1797234031.909231969] [planner.route]: retrying request 2",
     true, 1'797'234'031'909'231'969, Level::kWarn, "planner.route", "retrying request 2"},
    {"[ERROR] [1797234031.909233048] [planner]: checksum mismatch: [on] packet 7",
     true, 1'797'234'031'909'233'048, Level::kError, "planner", "checksum mismatch: [on] packet 7"},
    {"[FATAL] [1797234031.909234014] [planner]: giving up",
     true, 1'797'234'031'909'234'014, Level::kFatal, "planner", "giving up"},
    // No name given: rcutils writes the brackets with nothing in them.
    {"[INFO] [1797234031.909234940] []: no name given",
     true, 1'797'234'031'909'234'940, Level::kInfo, "", "no name given"},
    // A message of two lines: the second is written bare.
    {"[INFO] [1797234031.909235833] [planner]: two", true, 1'797'234'031'909'235'833, Level::kInfo, "planner", "two"},
    {"lines", false, 0, Level::kNone, "", "lines"},
    // With RCUTILS_COLORIZED_OUTPUT=1 the whole line is wrapped.
    {"\x1b[32m[DEBUG] [1797234031.910672900] [planner]: cycle finished, ms 12\x1b[0m",
     true, 1'797'234'031'910'672'900, Level::kDebug, "planner", "cycle finished, ms 12"},
    {"\x1b[0m[INFO] [1797234031.910692743] [camera_front]: frame queue depth 3\x1b[0m",
     true, 1'797'234'031'910'692'743, Level::kInfo, "camera_front", "frame queue depth 3"},
    {"\x1b[33m[WARN] [1797234031.910694752] [planner.route]: retrying request 2\x1b[0m",
     true, 1'797'234'031'910'694'752, Level::kWarn, "planner.route", "retrying request 2"},
};

constexpr Expected kIsoLines[] = {
    {"2023-11-14T22:13:20.123+00:00 INFO planner message with words",
     true, 1'700'000'000'123'000'000, Level::kInfo, "planner", "message with words"},
    {"2023-11-14T22:13:20.123+01:00 error camera lens cap on",
     true, 1'699'996'400'123'000'000, Level::kError, "camera", "lens cap on"},
    {"2023-11-14T22:13:20Z WARN planner ", true, 1'700'000'000'000'000'000, Level::kWarn, "planner", ""},
    // A timestamp begins a record whatever follows it. With no level after
    // it there is no telling a name from the message, so it is all message.
    {"2023-11-14T22:13:20Z starting up", true, 1'700'000'000'000'000'000, Level::kNone, "", "starting up"},
    {"2023-11-14T22:13:20Z", true, 1'700'000'000'000'000'000, Level::kNone, "", ""},
    {"2023-11-14T22:13:20Z INFO", true, 1'700'000'000'000'000'000, Level::kNone, "", "INFO"},
    // Not a timestamp at the start: not a record.
    {"at 2023-11-14T22:13:20Z INFO planner x", false, 0, Level::kNone, "", "at 2023-11-14T22:13:20Z INFO planner x"},
    {"2023-11-14T22:13:20Zjunk", false, 0, Level::kNone, "", "2023-11-14T22:13:20Zjunk"},
};

// Each line is cleaned as the index cleans it, read, and held to the table.
void CheckLines(const Format& format, const Expected* lines, std::size_t count) {
    for (std::size_t i = 0; i < count; ++i) {
        const Expected& expected = lines[i];
        const std::string cleaned = taildex::text::StripEscapes(expected.line);

        const ParsedLine parsed = format.Parse(cleaned);

        INFO(cleaned);
        CHECK(parsed.starts_record == expected.starts_record);
        CHECK(parsed.time_nanos.has_value() == expected.starts_record);
        if (parsed.time_nanos) CHECK(*parsed.time_nanos == expected.time_nanos);
        CHECK(parsed.level == expected.level);
        CHECK(parsed.name == expected.name);
        CHECK(parsed.message == expected.message);
    }
}

template <std::size_t Count>
void CheckLines(const Format& format, const Expected (&lines)[Count]) {
    CheckLines(format, lines, Count);
}

}  // namespace

TEST_CASE("Python logging's lines are read as Python wrote them") {
    const std::unique_ptr<Format> format = taildex::format::PythonLoggingFormat(0s);

    CheckLines(*format, kPythonLines);
}

TEST_CASE("spdlog's lines are read as spdlog wrote them") {
    const std::unique_ptr<Format> format = taildex::format::SpdlogFormat(0s);

    CheckLines(*format, kSpdlogLines);
}

TEST_CASE("rcutils' lines are read as rcutils wrote them") {
    const std::unique_ptr<Format> format = taildex::format::RcutilsFormat();

    CheckLines(*format, kRcutilsLines);
}

TEST_CASE("a line with an ISO timestamp, a level and a name is read") {
    const std::unique_ptr<Format> format = taildex::format::IsoLevelNameFormat(0s);

    CheckLines(*format, kIsoLines);
}

TEST_CASE("a line whose beginning is a record's is a record, even when the rest is out of reach") {
    // What a format is shown may be only the beginning of a long line. A line
    // that begins as a record does is one, and is not taken for more of the
    // record above it; what could not be read is left empty.
    const std::unique_ptr<Format> python = taildex::format::PythonLoggingFormat(0s);
    const std::unique_ptr<Format> rcutils = taildex::format::RcutilsFormat();

    const ParsedLine no_level_yet = python->Parse("2026-12-14 07:40:29,782 - a.very.long.logger.na");
    const ParsedLine no_message_yet = python->Parse("2026-12-14 07:40:29,782 - root - ERR");
    const ParsedLine no_name_end = rcutils->Parse("[ERROR] [1797234031.909233048] [a_very_long_node_na");

    CHECK(no_level_yet.starts_record);
    CHECK(no_level_yet.time_nanos == kPythonTime);
    CHECK(no_level_yet.level == Level::kNone);
    CHECK(no_level_yet.name.empty());
    CHECK(no_message_yet.starts_record);
    CHECK(no_message_yet.level == Level::kNone);
    CHECK(no_name_end.starts_record);
    CHECK(no_name_end.level == Level::kError);
    CHECK(no_name_end.name.empty());
}

TEST_CASE("a timestamp with no zone is read in the zone its format was told") {
    const std::unique_ptr<Format> utc = taildex::format::PythonLoggingFormat(0s);
    const std::unique_ptr<Format> ahead = taildex::format::PythonLoggingFormat(8h);
    const std::string_view line = "2026-12-14 07:40:29,782 - root - INFO - x";

    const ParsedLine in_utc = utc->Parse(line);
    const ParsedLine eight_ahead = ahead->Parse(line);

    REQUIRE(in_utc.time_nanos.has_value());
    REQUIRE(eight_ahead.time_nanos.has_value());
    CHECK(*in_utc.time_nanos - *eight_ahead.time_nanos == 8LL * 3600 * 1'000'000'000);
}

TEST_CASE("no format takes another logger's lines for its own") {
    const std::unique_ptr<Format> python = taildex::format::PythonLoggingFormat(0s);
    const std::unique_ptr<Format> spdlog = taildex::format::SpdlogFormat(0s);
    const std::unique_ptr<Format> rcutils = taildex::format::RcutilsFormat();

    for (const Expected& line : kPythonLines) {
        INFO(line.line);
        CHECK_FALSE(spdlog->Parse(line.line).starts_record);
        CHECK_FALSE(rcutils->Parse(line.line).starts_record);
    }
    for (const Expected& line : kSpdlogLines) {
        INFO(line.line);
        CHECK_FALSE(python->Parse(line.line).starts_record);
        CHECK_FALSE(rcutils->Parse(line.line).starts_record);
    }
    for (const Expected& line : kRcutilsLines) {
        INFO(line.line);
        CHECK_FALSE(python->Parse(line.line).starts_record);
        CHECK_FALSE(spdlog->Parse(line.line).starts_record);
    }
}

TEST_CASE("a stream two loggers write to is read by the first format that knows the line") {
    std::vector<std::unique_ptr<Format>> formats;
    formats.push_back(taildex::format::PythonLoggingFormat(0s));
    formats.push_back(taildex::format::RcutilsFormat());
    const std::unique_ptr<Format> either = taildex::format::FirstOf(std::move(formats));

    const ParsedLine from_python = either->Parse(kPythonLines[1].line);
    const ParsedLine from_rcutils = either->Parse(kRcutilsLines[1].line);
    const ParsedLine from_neither = either->Parse(kSpdlogLines[2].line);

    CHECK(from_python.name == "planner.route");
    CHECK(from_rcutils.name == "camera_front");
    CHECK_FALSE(from_neither.starts_record);
    CHECK(from_neither.message == kSpdlogLines[2].line);
}

TEST_CASE("a word in a message is not a level") {
    const std::unique_ptr<Format> format = taildex::format::PythonLoggingFormat(0s);

    const ParsedLine bare = format->Parse("ERROR: something went wrong");
    const ParsedLine info_about_an_error =
        format->Parse("2026-12-14 07:40:29,782 - root - INFO - no ERROR here, nor FATAL");

    CHECK_FALSE(bare.starts_record);
    CHECK(bare.level == Level::kNone);
    CHECK(info_about_an_error.level == Level::kInfo);
}

TEST_CASE("a level is known by the names the loggers write, in any case") {
    CHECK(LevelNamed("TRACE") == Level::kTrace);
    CHECK(LevelNamed("debug") == Level::kDebug);
    CHECK(LevelNamed("Info") == Level::kInfo);
    CHECK(LevelNamed("WARN") == Level::kWarn);
    CHECK(LevelNamed("warning") == Level::kWarn);
    CHECK(LevelNamed("ERROR") == Level::kError);
    CHECK(LevelNamed("FATAL") == Level::kFatal);
    CHECK(LevelNamed("critical") == Level::kFatal);
    CHECK(LevelNamed("Level 25") == Level::kNone);
    CHECK(LevelNamed("") == Level::kNone);
    CHECK(LevelNamed("errors") == Level::kNone);
    CHECK(LevelNamed("inf") == Level::kNone);
}

TEST_CASE("levels are ordered from least to most severe") {
    CHECK(Level::kNone < Level::kTrace);
    CHECK(Level::kTrace < Level::kDebug);
    CHECK(Level::kDebug < Level::kInfo);
    CHECK(Level::kInfo < Level::kWarn);
    CHECK(Level::kWarn < Level::kError);
    CHECK(Level::kError < Level::kFatal);
}

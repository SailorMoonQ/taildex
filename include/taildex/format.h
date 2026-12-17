// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// format.h - what one line of a log says about itself.
//
// A Format reads a line and answers the questions the rest of taildex asks of
// it: does this line begin a record, and when, how severe, from whom, saying
// what. It is a pure reading of the text it is given: no state between lines,
// no I/O, no clock.
//
// NOTHING IS GUESSED by the formats built in. A line one of them does not
// recognise is all message and begins no record. A line that names no level
// has none: a word like "error" in a message is not a level. A timestamp
// that cannot be read gives no time.
//
// A LINE THAT BEGINS NO RECORD carries on the record above it and is as
// severe as that record. Where there is none to carry on (a stream that
// stamps nothing, the lines past what a record may hold) it is a record by
// itself, and then it is as severe as the format says it is. The formats
// built in say nothing, so it has no level. A format of the caller's that
// knows what its program prints without a logger, and how to tell a failure
// among it, may say.
//
// The text a format is given has had terminal escape sequences removed
// already, and may be only the beginning of a long line.
//
// THE BUILT-IN FORMATS, each written from what its logger writes; the lines
// the tests hold them to were produced by the loggers themselves.
//
//   Rcutils         rcutils' default console format, what a ROS 2 node prints:
//                     [INFO] [1700000000.123456789] [planner]: message
//   PythonLogging   Python logging with the format string its HOWTO
//                   configures, "%(asctime)s - %(name)s - %(levelname)s -
//                   %(message)s":
//                     2023-11-14 22:13:20,123 - planner - INFO - message
//   IsoLevelName    an ISO 8601 timestamp, then a level and a name with
//                   spaces between, as hand-written loggers write:
//                     2023-11-14T22:13:20.123+00:00 INFO planner message
//   Spdlog          spdlog's default pattern; the name is absent for a logger
//                   that has none:
//                     [2023-11-14 22:13:20.123] [planner] [info] message
//
// Python's and spdlog's timestamps carry no zone: both write the local time
// of the machine they ran on. So their formats are told how far ahead of UTC
// that clock was, once, by whoever knows; a zone changing in the middle of a
// log (daylight saving) is not followed.
//
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace taildex {

// How severe a record says it is, least severe first. kNone is a record that
// names no level, and is not the same as any of the others.
//
// The numbers are fixed: a level crosses a wire as its number (exchange.h),
// and counts and filters are indexed by it.
enum class Level : std::uint8_t {
    kNone = 0,
    kTrace = 1,
    kDebug = 2,
    kInfo = 3,
    kWarn = 4,
    kError = 5,
    kFatal = 6,
};

inline constexpr std::size_t kLevelCount = 7;

// Where `level` is in what is kept by level: Counts::by_level and
// Filter::levels (rows.h).
[[nodiscard]] constexpr std::size_t LevelIndex(Level level) { return static_cast<std::size_t>(level); }

// The level a logger means by `word`, whatever its case: trace, debug, info,
// warn or warning, error, and fatal or critical. kNone for any other word.
[[nodiscard]] Level LevelNamed(std::string_view word);

// One line, read. The two views point into the text that was parsed.
struct ParsedLine {
    // The line is the first of a record. Otherwise it carries on the record
    // above it, or is a line on its own, and everything below is empty but
    // the message and, if the format has something to say of such a line,
    // the level.
    bool starts_record = false;
    // Nanoseconds since 1970-01-01T00:00:00Z.
    std::optional<std::int64_t> time_nanos;
    // Of a line that begins a record, the record's. Of one that does not,
    // how severe it is if it turns out to be a record by itself: it is not
    // used when the line carries a record on.
    Level level = Level::kNone;
    // Who logged it: a logger, a node. Empty when the line names nobody.
    std::string_view name;
    // What it says: the rest of the line, up to its end. The whole line when
    // the format did not recognise it.
    std::string_view message;
};

// A format for another logger is a class that implements this.
//
// Parse() is called on every line as it is indexed, with the beginning of the
// line (its first 512 bytes), and again with the whole text of a row that is
// read. So it must be a reading of the text and nothing else: the same text
// gives the same answer, and a line whose beginning says it starts a record
// says so however it goes on. timestamp.h reads the two usual spellings of a
// time.
class Format {
 public:
    virtual ~Format() = default;

    Format(const Format&) = delete;
    Format& operator=(const Format&) = delete;

    [[nodiscard]] virtual ParsedLine Parse(std::string_view line) const = 0;

 protected:
    Format() = default;
};

[[nodiscard]] std::unique_ptr<Format> RcutilsFormat();
[[nodiscard]] std::unique_ptr<Format> PythonLoggingFormat(std::chrono::seconds utc_offset);
[[nodiscard]] std::unique_ptr<Format> IsoLevelNameFormat(std::chrono::seconds utc_offset);
[[nodiscard]] std::unique_ptr<Format> SpdlogFormat(std::chrono::seconds utc_offset);

// The first of `formats` that takes the line for the start of a record: for a
// stream more than one logger writes to, as a program's output is when a
// library in it logs for itself.
[[nodiscard]] std::unique_ptr<Format> FirstOf(std::vector<std::unique_ptr<Format>> formats);

}  // namespace taildex

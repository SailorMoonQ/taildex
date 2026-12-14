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
// NOTHING IS GUESSED. A line a format does not recognise is all message and
// begins no record. A line that names no level has none: a word like "error"
// in a message is not a level. A timestamp that cannot be read gives no time.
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
#include <cstdint>
#include <memory>
#include <optional>
#include <string_view>
#include <vector>

namespace taildex::format {

// How severe a record says it is, least severe first. kNone is a record that
// names no level, and is not the same as any of the others.
enum class Level : std::uint8_t {
    kNone,
    kTrace,
    kDebug,
    kInfo,
    kWarn,
    kError,
    kFatal,
};

// The level a logger means by `word`, whatever its case: trace, debug, info,
// warn or warning, error, and fatal or critical. kNone for any other word.
[[nodiscard]] Level LevelNamed(std::string_view word);

// One line, read. The two views point into the text that was parsed.
struct ParsedLine {
    // The line is the first of a record. Otherwise it carries on the record
    // above it, or is a line on its own, and everything below is empty but
    // the message.
    bool starts_record = false;
    // Nanoseconds since 1970-01-01T00:00:00Z.
    std::optional<std::int64_t> time_nanos;
    Level level = Level::kNone;
    // Who logged it: a logger, a node. Empty when the line names nobody.
    std::string_view name;
    // What it says. The whole line when the format did not recognise it.
    std::string_view message;
};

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

}  // namespace taildex::format

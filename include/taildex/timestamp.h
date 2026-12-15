// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// timestamp.h - the instant a timestamp at the start of a line names.
//
// For whoever writes a Format (format.h): the built-in formats read their
// timestamps with these, and a format for another logger can too.
//
// Two spellings are read, the two the built-in formats write:
//
//   1700000000.123456789            seconds since the epoch, a '.', and one
//                                   to nine digits of fraction
//   2023-11-14 22:13:20,123         a calendar date and a time of day, with
//   2023-11-14T22:13:20.123+01:00   'T' or a space between them, an optional
//   2023-11-14T22:13:20Z            fraction after '.' or ',', and an
//                                   optional zone: "Z", "+HH:MM" or "+HHMM"
//
// NOTHING IS GUESSED. A date that is not one (a thirteenth month, February
// 30th), a time that is not one, a fraction longer than nanoseconds, an
// instant that does not fit in the result: each gives nothing, never a
// nearby instant.
//
// A calendar time with no zone names an instant only once somebody says where
// the clock that wrote it stood. That is a parameter here and never the zone
// of this machine: the log may have been written on another.
//
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace taildex {

struct ParsedTime {
    // Nanoseconds since 1970-01-01T00:00:00Z.
    std::int64_t nanos = 0;
    // How many characters of the text the timestamp took.
    std::size_t length = 0;
};

// The epoch-seconds timestamp `text` starts with, or nothing.
[[nodiscard]] std::optional<ParsedTime> ParseEpochSeconds(std::string_view text);

// The calendar timestamp `text` starts with, or nothing. `utc_offset` is how
// far ahead of UTC the writer's clock was, and is used only when the
// timestamp carries no zone of its own.
[[nodiscard]] std::optional<ParsedTime> ParseCalendarTime(
    std::string_view text,
    std::chrono::seconds utc_offset);

}  // namespace taildex

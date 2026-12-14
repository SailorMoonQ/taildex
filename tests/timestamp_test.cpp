// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The instants expected here were worked out with Python's datetime, not
// with the code under test.
//
#include <chrono>
#include <cstdint>
#include <optional>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "format/timestamp.h"

using taildex::format::ParseCalendarTime;
using taildex::format::ParsedTime;
using taildex::format::ParseEpochSeconds;

namespace {

using namespace std::chrono_literals;

constexpr std::chrono::seconds kUtc = 0s;

struct CalendarCase {
    std::string_view text;
    std::chrono::seconds utc_offset;
    std::int64_t nanos;
    std::size_t length;
};

constexpr CalendarCase kCalendarCases[] = {
    {"2023-11-14T22:13:20Z", kUtc, 1'700'000'000'000'000'000, 20},
    {"2023-11-14 22:13:20,123", kUtc, 1'700'000'000'123'000'000, 23},
    {"2023-11-14T22:13:20.123+01:00", kUtc, 1'699'996'400'123'000'000, 29},
    {"2023-11-14T22:13:20.5-0730", kUtc, 1'700'027'000'500'000'000, 26},
    // No zone in the text: the writer's clock was eight hours ahead of UTC.
    {"2023-11-14 22:13:20", 8h, 1'699'971'200'000'000'000, 19},
    // A zone in the text wins over the one the caller assumes.
    {"2023-11-14T22:13:20Z", 8h, 1'700'000'000'000'000'000, 20},
    {"2024-02-29T00:00:00Z", kUtc, 1'709'164'800'000'000'000, 20},
    {"1969-12-31T23:59:59.999999999Z", kUtc, -1, 30},
    {"2000-01-01T00:00:00.000000001Z", kUtc, 946'684'800'000'000'001, 30},
    // The last and the first second that fit.
    {"2262-04-11T23:47:15Z", kUtc, 9'223'372'035'000'000'000, 20},
    {"1677-09-21T00:12:45Z", kUtc, -9'223'372'035'000'000'000, 20},
    // What follows the timestamp is not read.
    {"2023-11-14 22:13:20,123 - planner - INFO - x", kUtc, 1'700'000'000'123'000'000, 23},
    {"2023-11-14T22:13:20 +nonsense", kUtc, 1'700'000'000'000'000'000, 19},
};

constexpr std::string_view kNotCalendarTimes[] = {
    "",
    "2023-11-14",
    "2023-11-14T22:13",
    "2023-13-14T22:13:20",    // no thirteenth month
    "2023-00-14T22:13:20",
    "2023-02-29T22:13:20",    // 2023 is not a leap year
    "2100-02-29T00:00:00",    // nor is 2100
    "2023-04-31T22:13:20",
    "2023-11-00T22:13:20",
    "2023-11-14T24:00:00",
    "2023-11-14T22:60:00",
    "2023-11-14T22:13:60",    // no leap seconds
    "2023-11-14T22:13:20.",   // a point with no fraction
    "2023-11-14T22:13:20.1234567890",    // finer than nanoseconds
    "2023/11/14 22:13:20",
    "2023-11-14_22:13:20",
    "20231114T221320",
    " 2023-11-14T22:13:20",
    "2262-04-11T23:47:17Z",   // past what fits
    "9999-12-31T23:59:59Z",
    "0001-01-01T00:00:00Z",
    "abcd-11-14T22:13:20",
};

}  // namespace

TEST_CASE("a calendar timestamp names the instant Python says it does") {
    for (const CalendarCase& expected : kCalendarCases) {
        const std::optional<ParsedTime> parsed = ParseCalendarTime(expected.text, expected.utc_offset);

        INFO(expected.text);
        REQUIRE(parsed.has_value());
        CHECK(parsed->nanos == expected.nanos);
        CHECK(parsed->length == expected.length);
    }
}

TEST_CASE("what is not a date and a time gives no instant") {
    for (const std::string_view text : kNotCalendarTimes) {
        INFO(text);
        CHECK_FALSE(ParseCalendarTime(text, kUtc).has_value());
    }
}

TEST_CASE("seconds since the epoch with a fraction name that instant") {
    const std::optional<ParsedTime> nine_digits = ParseEpochSeconds("1797234031.909206712] [planner]");
    const std::optional<ParsedTime> one_digit = ParseEpochSeconds("1700000000.5");
    const std::optional<ParsedTime> zero = ParseEpochSeconds("0.000000001");

    REQUIRE(nine_digits.has_value());
    CHECK(nine_digits->nanos == 1'797'234'031'909'206'712);
    CHECK(nine_digits->length == 20);
    REQUIRE(one_digit.has_value());
    CHECK(one_digit->nanos == 1'700'000'000'500'000'000);
    REQUIRE(zero.has_value());
    CHECK(zero->nanos == 1);
}

TEST_CASE("what is not seconds and a fraction gives no instant") {
    constexpr std::string_view kNotEpochSeconds[] = {
        "",
        "1700000000",              // no fraction
        "1700000000.",
        ".5",
        "1700000000.1234567890",   // finer than nanoseconds
        "9223372036.0",            // past what fits
        "99999999999.0",
        "-1.5",
        "17000x0000.5",
    };

    for (const std::string_view text : kNotEpochSeconds) {
        INFO(text);
        CHECK_FALSE(ParseEpochSeconds(text).has_value());
    }
}

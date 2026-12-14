// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "format/timestamp.h"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string_view>

namespace taildex::format {
namespace {

constexpr std::int64_t kNanosPerSecond = 1'000'000'000;
constexpr std::int64_t kSecondsPerDay = 86'400;
constexpr std::size_t kFractionDigits = 9;

// The seconds an int64 of nanoseconds can hold, either side of the epoch.
constexpr std::int64_t kMaxSeconds = 9'223'372'035;
constexpr std::size_t kMaxEpochDigits = 10;

bool IsDigit(char c) { return c >= '0' && c <= '9'; }

// What a run of digits at the start of `text` is worth, and how long it is.
struct Digits {
    std::int64_t value = 0;
    std::size_t length = 0;
};

Digits LeadingDigits(std::string_view text, std::size_t at_most) {
    Digits digits;
    while (digits.length < text.size() && digits.length < at_most && IsDigit(text[digits.length])) {
        digits.value = digits.value * 10 + (text[digits.length] - '0');
        ++digits.length;
    }

    return digits;
}

// Exactly `width` digits at `position`, or nothing.
std::optional<int> FixedDigits(std::string_view text, std::size_t position, std::size_t width) {
    if (position + width > text.size()) return std::nullopt;

    const Digits digits = LeadingDigits(text.substr(position), width);
    if (digits.length != width) return std::nullopt;

    return static_cast<int>(digits.value);
}

// A fraction of a second written as `digits`, in nanoseconds: "5" is half a
// second, "005" five milliseconds.
std::int64_t FractionNanos(const Digits& digits) {
    std::int64_t nanos = digits.value;
    for (std::size_t i = digits.length; i < kFractionDigits; ++i) nanos *= 10;

    return nanos;
}

bool IsLeapYear(int year) { return (year % 4 == 0 && year % 100 != 0) || year % 400 == 0; }

int DaysInMonth(int year, int month) {
    constexpr int kDays[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (month == 2 && IsLeapYear(year)) return 29;

    return kDays[month - 1];
}

// Days from 1970-01-01 to a date of the proleptic Gregorian calendar (Howard
// Hinnant's days_from_civil).
std::int64_t DaysFromCivil(int year, int month, int day) {
    const std::int64_t y = month <= 2 ? year - 1 : year;
    const std::int64_t era = (y >= 0 ? y : y - 399) / 400;
    const std::int64_t year_of_era = y - era * 400;
    const std::int64_t day_of_year = (153 * (month > 2 ? month - 3 : month + 9) + 2) / 5 + day - 1;
    const std::int64_t day_of_era = year_of_era * 365 + year_of_era / 4 - year_of_era / 100 + day_of_year;
    return era * 146'097 + day_of_era - 719'468;
}

// `seconds` and a fraction of one as nanoseconds since the epoch, or nothing
// when that does not fit.
std::optional<std::int64_t> ToNanos(std::int64_t seconds, std::int64_t fraction_nanos) {
    if (seconds > kMaxSeconds || seconds < -kMaxSeconds) return std::nullopt;

    return seconds * kNanosPerSecond + fraction_nanos;
}

// A zone at `position`: 'Z', "+HH:MM" or "+HHMM", with '-' for behind UTC.
struct Zone {
    std::chrono::seconds offset{0};
    std::size_t length = 0;
};

std::optional<Zone> ZoneAt(std::string_view text, std::size_t position) {
    if (position >= text.size()) return std::nullopt;

    if (text[position] == 'Z') return Zone{std::chrono::seconds{0}, 1};
    if (text[position] != '+' && text[position] != '-') return std::nullopt;

    const std::optional<int> hours = FixedDigits(text, position + 1, 2);
    if (!hours) return std::nullopt;

    const bool colon = position + 3 < text.size() && text[position + 3] == ':';
    const std::optional<int> minutes = FixedDigits(text, position + (colon ? 4 : 3), 2);
    if (!minutes || *hours > 23 || *minutes > 59) return std::nullopt;

    const std::chrono::seconds ahead = std::chrono::hours{*hours} + std::chrono::minutes{*minutes};
    return Zone{text[position] == '-' ? -ahead : ahead, colon ? std::size_t{6} : std::size_t{5}};
}

}  // namespace

std::optional<ParsedTime> ParseEpochSeconds(std::string_view text) {
    const Digits seconds = LeadingDigits(text, kMaxEpochDigits + 1);
    if (seconds.length == 0 || seconds.length > kMaxEpochDigits) return std::nullopt;
    if (seconds.length >= text.size() || text[seconds.length] != '.') return std::nullopt;

    const std::string_view after_point = text.substr(seconds.length + 1);
    const Digits fraction = LeadingDigits(after_point, kFractionDigits + 1);
    if (fraction.length == 0 || fraction.length > kFractionDigits) return std::nullopt;

    const std::optional<std::int64_t> nanos = ToNanos(seconds.value, FractionNanos(fraction));
    if (!nanos) return std::nullopt;

    return ParsedTime{*nanos, seconds.length + 1 + fraction.length};
}

std::optional<ParsedTime> ParseCalendarTime(std::string_view text, std::chrono::seconds utc_offset) {
    // YYYY-MM-DDxHH:MM:SS, nineteen characters with x a 'T' or a space.
    constexpr std::size_t kDateTimeLength = 19;
    if (text.size() < kDateTimeLength) return std::nullopt;
    if (text[4] != '-' || text[7] != '-' || text[13] != ':' || text[16] != ':') return std::nullopt;
    if (text[10] != 'T' && text[10] != ' ') return std::nullopt;

    const std::optional<int> year = FixedDigits(text, 0, 4);
    const std::optional<int> month = FixedDigits(text, 5, 2);
    const std::optional<int> day = FixedDigits(text, 8, 2);
    const std::optional<int> hour = FixedDigits(text, 11, 2);
    const std::optional<int> minute = FixedDigits(text, 14, 2);
    const std::optional<int> second = FixedDigits(text, 17, 2);
    if (!year || !month || !day || !hour || !minute || !second) return std::nullopt;

    if (*month < 1 || *month > 12 || *day < 1 || *day > DaysInMonth(*year, *month)) return std::nullopt;
    if (*hour > 23 || *minute > 59 || *second > 59) return std::nullopt;

    std::size_t length = kDateTimeLength;
    std::int64_t fraction_nanos = 0;
    if (length < text.size() && (text[length] == '.' || text[length] == ',')) {
        const Digits fraction = LeadingDigits(text.substr(length + 1), kFractionDigits + 1);
        if (fraction.length == 0 || fraction.length > kFractionDigits) return std::nullopt;

        fraction_nanos = FractionNanos(fraction);
        length += 1 + fraction.length;
    }

    std::chrono::seconds ahead_of_utc = utc_offset;
    if (const std::optional<Zone> zone = ZoneAt(text, length)) {
        ahead_of_utc = zone->offset;
        length += zone->length;
    }

    const std::int64_t seconds = DaysFromCivil(*year, *month, *day) * kSecondsPerDay + *hour * 3600 +
                                 *minute * 60 + *second - ahead_of_utc.count();
    const std::optional<std::int64_t> nanos = ToNanos(seconds, fraction_nanos);
    if (!nanos) return std::nullopt;

    return ParsedTime{*nanos, length};
}

}  // namespace taildex::format

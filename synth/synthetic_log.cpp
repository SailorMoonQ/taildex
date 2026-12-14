// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "synth/synthetic_log.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace taildex::synth {
namespace {

constexpr int kFloodStampedPerSecond = 5;
constexpr int kFloodRawPerSecond = 500;
constexpr int kFloodEmptyPercent = 5;
constexpr int kSteadyStampedPerSecond = 60;

constexpr std::int64_t kSecondsPerDay = 86'400;
constexpr int kMillisPerSecond = 1000;
constexpr int kNanosPerMilli = 1'000'000;

enum class Level { kDebug, kInfo, kWarn, kError };

// One level in a hundred lines, as an ordinary log has them: mostly INFO.
constexpr int kDebugBelow = 10;
constexpr int kInfoBelow = 90;
constexpr int kWarnBelow = 97;

constexpr std::array<std::string_view, 4> kShortLevelNames = {"DEBUG", "INFO", "WARN", "ERROR"};
constexpr std::array<std::string_view, 4> kPythonLevelNames = {"DEBUG", "INFO", "WARNING", "ERROR"};
constexpr std::array<std::string_view, 4> kSpdlogLevelNames = {"debug", "info", "warning", "error"};

// Who logs.
constexpr std::array<std::string_view, 4> kLoggerNames = {
    "planner",
    "camera",
    "storage",
    "network",
};

constexpr std::array<std::string_view, 6> kMessages = {
    "cycle finished, ms",
    "frame queue depth",
    "retrying request",
    "temperature reading",
    "waiting for transform, attempt",
    "published batch",
};

// What a process prints with no logger in between. One phrase is indented
// like a stack frame, and the last three hold characters that take two, three
// and four bytes in UTF-8, because real output is all of these.
constexpr std::array<std::string_view, 7> kRawPhrases = {
    "retry",
    "    at step",
    "checksum mismatch on packet",
    "waiting for lock, holder",
    "délai dépassé, essai",
    "読み込み失敗、回数",
    "status 🟢 tick",
};

constexpr int kMessageNumberBelow = 1000;
constexpr int kRawNumberBelow = 64;

struct UtcTime {
    std::int64_t year = 0;
    int month = 0;
    int day = 0;
    int hour = 0;
    int minute = 0;
    int second = 0;
};

// One stamped line before it is spelled in a format.
struct Record {
    std::int64_t epoch_seconds = 0;
    int millis = 0;
    Level level = Level::kInfo;
    std::string_view name;
    std::string message;
};

Spec Normalized(Spec spec) {
    spec.seconds = std::max(spec.seconds, 0);
    spec.stamped_lines_per_second = std::max(spec.stamped_lines_per_second, 0);
    spec.raw_lines_per_second = std::max(spec.raw_lines_per_second, 0);
    spec.empty_raw_line_percent = std::clamp(spec.empty_raw_line_percent, 0, 100);
    return spec;
}

// The calendar date and time of day of an epoch second, in UTC. The date is
// Howard Hinnant's civil_from_days, which is exact for every day an int64
// second can name, so nothing here can fail the way gmtime() can.
UtcTime UtcOf(std::int64_t epoch_seconds) {
    std::int64_t days = epoch_seconds / kSecondsPerDay;
    std::int64_t second_of_day = epoch_seconds % kSecondsPerDay;
    if (second_of_day < 0) {
        second_of_day += kSecondsPerDay;
        --days;
    }

    const std::int64_t shifted = days + 719'468;
    const std::int64_t era = (shifted >= 0 ? shifted : shifted - 146'096) / 146'097;
    const std::int64_t day_of_era = shifted - era * 146'097;
    const std::int64_t year_of_era =
        (day_of_era - day_of_era / 1460 + day_of_era / 36'524 - day_of_era / 146'096) / 365;
    const std::int64_t day_of_year =
        day_of_era - (365 * year_of_era + year_of_era / 4 - year_of_era / 100);
    const std::int64_t month_from_march = (5 * day_of_year + 2) / 153;

    UtcTime time;
    time.day = static_cast<int>(day_of_year - (153 * month_from_march + 2) / 5 + 1);
    time.month = static_cast<int>(month_from_march < 10 ? month_from_march + 3
                                                         : month_from_march - 9);
    time.year = year_of_era + era * 400 + (time.month <= 2 ? 1 : 0);
    time.hour = static_cast<int>(second_of_day / 3600);
    time.minute = static_cast<int>(second_of_day % 3600 / 60);
    time.second = static_cast<int>(second_of_day % 60);
    return time;
}

// `value` in decimal, zero-filled on the left to `width` digits.
std::string Padded(std::int64_t value, std::size_t width) {
    const std::string digits = std::to_string(value);
    if (digits.size() >= width) return digits;

    return std::string(width - digits.size(), '0') + digits;
}

// 2023-11-14
std::string DateText(const UtcTime& time) {
    return Padded(time.year, 4) + "-" + Padded(time.month, 2) + "-" + Padded(time.day, 2);
}

// 22:13:20
std::string ClockText(const UtcTime& time) {
    return Padded(time.hour, 2) + ":" + Padded(time.minute, 2) + ":" + Padded(time.second, 2);
}

Level LevelFor(int roll_of_hundred) {
    if (roll_of_hundred < kDebugBelow) return Level::kDebug;
    if (roll_of_hundred < kInfoBelow) return Level::kInfo;
    if (roll_of_hundred < kWarnBelow) return Level::kWarn;

    return Level::kError;
}

std::string_view LevelName(LineFormat format, Level level) {
    const auto index = static_cast<std::size_t>(level);

    switch (format) {
        case LineFormat::kRcutils:
        case LineFormat::kIsoLevelName:
            return kShortLevelNames[index];
        case LineFormat::kPythonLogging:
            return kPythonLevelNames[index];
        case LineFormat::kSpdlog:
            return kSpdlogLevelNames[index];
    }

    return {};
}

// `record` as `format`'s logger would have written it, without the newline.
std::string Spelled(LineFormat format, const Record& record) {
    const UtcTime time = UtcOf(record.epoch_seconds);
    const std::string level(LevelName(format, record.level));
    const std::string name(record.name);
    const std::string millis = Padded(record.millis, 3);

    switch (format) {
        case LineFormat::kRcutils:
            return "[" + level + "] [" + std::to_string(record.epoch_seconds) + "." +
                   Padded(std::int64_t{record.millis} * kNanosPerMilli, 9) + "] [" + name +
                   "]: " + record.message;
        case LineFormat::kPythonLogging:
            return DateText(time) + " " + ClockText(time) + "," + millis + " - " + name + " - " +
                   level + " - " + record.message;
        case LineFormat::kIsoLevelName:
            return DateText(time) + "T" + ClockText(time) + "." + millis + "+00:00 " + level +
                   " " + name + " " + record.message;
        case LineFormat::kSpdlog:
            return "[" + DateText(time) + " " + ClockText(time) + "." + millis + "] [" + name +
                   "] [" + level + "] " + record.message;
    }

    return {};
}

}  // namespace

Spec FloodSpec(int seconds) {
    Spec spec;
    spec.seconds = seconds;
    spec.stamped_lines_per_second = kFloodStampedPerSecond;
    spec.raw_lines_per_second = kFloodRawPerSecond;
    spec.empty_raw_line_percent = kFloodEmptyPercent;
    return spec;
}

Spec SteadySpec(int seconds) {
    Spec spec;
    spec.seconds = seconds;
    spec.stamped_lines_per_second = kSteadyStampedPerSecond;
    return spec;
}

SyntheticLog::SyntheticLog(const Spec& spec)
    : spec_(Normalized(spec)), random_state_(spec.seed) {}

std::string SyntheticLog::NextSecond() {
    if (Done()) return {};

    // The raw lines come in as many runs as there are stamped lines, one run
    // after each, so the stamped lines are spread evenly through the second.
    const int stamped = spec_.stamped_lines_per_second;
    const int raw = spec_.raw_lines_per_second;
    const int runs = std::max(stamped, 1);

    std::string text;
    for (int run = 0; run < runs; ++run) {
        if (run < stamped) text += StampedLine(run) + '\n';

        const int raw_in_run = raw / runs + (run < raw % runs ? 1 : 0);
        for (int line = 0; line < raw_in_run; ++line) text += RawLine() + '\n';
    }

    ++second_;
    return text;
}

bool SyntheticLog::Done() const { return second_ >= spec_.seconds; }

LineCounts SyntheticLog::Written() const { return written_; }

// SplitMix64 (Sebastiano Vigna, public domain). Written out instead of taken
// from <random> because a standard distribution may give different numbers
// under another standard library, and the same Spec must give the same bytes
// everywhere.
std::uint64_t SyntheticLog::NextRandom() {
    random_state_ += 0x9E37'79B9'7F4A'7C15ULL;

    std::uint64_t mixed = random_state_;
    mixed = (mixed ^ (mixed >> 30)) * 0xBF58'476D'1CE4'E5B9ULL;
    mixed = (mixed ^ (mixed >> 27)) * 0x94D0'49BB'1331'11EBULL;
    return mixed ^ (mixed >> 31);
}

// Every NextRandom() below is its own statement: two calls in one expression
// run in an order the compiler picks, and the bytes would then depend on it.
std::string SyntheticLog::StampedLine(int index_in_second) {
    const std::uint64_t name_roll = NextRandom();
    const std::uint64_t level_roll = NextRandom();
    const std::uint64_t message_roll = NextRandom();
    const std::uint64_t number_roll = NextRandom();

    Record record;
    record.epoch_seconds = spec_.start_epoch_seconds + second_;
    record.millis = index_in_second * kMillisPerSecond / spec_.stamped_lines_per_second;
    record.level = LevelFor(static_cast<int>(level_roll % 100));
    record.name = kLoggerNames[name_roll % kLoggerNames.size()];
    record.message = std::string(kMessages[message_roll % kMessages.size()]) + " " +
                     std::to_string(number_roll % kMessageNumberBelow);

    ++written_.stamped;
    ++written_.total;
    return Spelled(spec_.format, record);
}

std::string SyntheticLog::RawLine() {
    const std::uint64_t empty_roll = NextRandom();
    const std::uint64_t phrase_roll = NextRandom();
    const std::uint64_t number_roll = NextRandom();

    ++written_.raw;
    ++written_.total;

    if (empty_roll % 100 < static_cast<std::uint64_t>(spec_.empty_raw_line_percent)) {
        ++written_.empty;
        return {};
    }

    return std::string(kRawPhrases[phrase_roll % kRawPhrases.size()]) + " " +
           std::to_string(number_roll % kRawNumberBelow);
}

GeneratedLog Generate(const Spec& spec) {
    SyntheticLog log(spec);

    GeneratedLog generated;
    while (!log.Done()) generated.text += log.NextSecond();

    generated.counts = log.Written();
    return generated;
}

}  // namespace taildex::synth

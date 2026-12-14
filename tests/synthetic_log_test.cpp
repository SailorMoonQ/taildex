// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <algorithm>
#include <cstdint>
#include <regex>
#include <string>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "synth/synthetic_log.h"

namespace {

using taildex::synth::FloodSpec;
using taildex::synth::Generate;
using taildex::synth::GeneratedLog;
using taildex::synth::LineFormat;
using taildex::synth::Spec;
using taildex::synth::SteadySpec;
using taildex::synth::SyntheticLog;

// The lines of `text`, which must end every one of them with '\n'.
std::vector<std::string> LinesOf(const std::string& text) {
    std::vector<std::string> lines;

    std::size_t begin = 0;
    while (begin < text.size()) {
        const std::size_t end = text.find('\n', begin);
        REQUIRE(end != std::string::npos);

        lines.push_back(text.substr(begin, end - begin));
        begin = end + 1;
    }

    return lines;
}

// One second holding one stamped line and nothing else, in `format`.
std::string OneStampedLine(LineFormat format) {
    Spec spec;
    spec.format = format;
    spec.seconds = 1;
    spec.stamped_lines_per_second = 1;

    const std::vector<std::string> lines = LinesOf(Generate(spec).text);
    REQUIRE(lines.size() == 1);
    return lines.front();
}

}  // namespace

TEST_CASE("the same spec gives the same bytes") {
    const Spec spec = FloodSpec(3);

    const GeneratedLog first = Generate(spec);
    const GeneratedLog second = Generate(spec);

    CHECK(first.text == second.text);
}

TEST_CASE("another seed gives another log") {
    Spec seeded = FloodSpec(3);
    seeded.seed = 2;

    const GeneratedLog first = Generate(FloodSpec(3));
    const GeneratedLog second = Generate(seeded);

    CHECK(first.text != second.text);
}

TEST_CASE("a flood is five stamped lines and 500 raw ones a second") {
    const GeneratedLog flood = Generate(FloodSpec(3));

    CHECK(flood.counts.stamped == 15);
    CHECK(flood.counts.raw == 1500);
    CHECK(flood.counts.total == 1515);
}

TEST_CASE("the counts are the lines of the text") {
    const GeneratedLog flood = Generate(FloodSpec(5));

    const std::vector<std::string> lines = LinesOf(flood.text);
    const auto empty = std::count(lines.begin(), lines.end(), std::string());

    CHECK(static_cast<std::int64_t>(lines.size()) == flood.counts.total);
    CHECK(empty == flood.counts.empty);
    CHECK(flood.counts.empty > 0);
    CHECK(flood.counts.empty < flood.counts.raw);
}

TEST_CASE("stamped lines are spread through the second") {
    Spec spec;
    spec.seconds = 1;
    spec.stamped_lines_per_second = 2;
    spec.raw_lines_per_second = 5;

    const std::vector<std::string> lines = LinesOf(Generate(spec).text);

    // Stamped, three raw, stamped, two raw: the odd raw line goes to the first run.
    const std::regex stamped(R"(^\d{4}-\d{2}-\d{2} .*)");
    REQUIRE(lines.size() == 7);
    CHECK(std::regex_match(lines[0], stamped));
    CHECK(std::regex_match(lines[4], stamped));
    CHECK(lines[0].find(",000 - ") != std::string::npos);
    CHECK(lines[4].find(",500 - ") != std::string::npos);
}

TEST_CASE("a steady log has no raw lines") {
    const GeneratedLog steady = Generate(SteadySpec(2));

    CHECK(steady.counts.stamped == 120);
    CHECK(steady.counts.raw == 0);
}

TEST_CASE("a log with no stamped lines is all raw") {
    Spec spec;
    spec.seconds = 2;
    spec.stamped_lines_per_second = 0;
    spec.raw_lines_per_second = 7;

    const GeneratedLog raw = Generate(spec);

    CHECK(raw.counts.stamped == 0);
    CHECK(raw.counts.raw == 14);
    CHECK(LinesOf(raw.text).size() == 14);
}

TEST_CASE("every raw line is empty at a hundred percent and none at zero") {
    Spec all_empty;
    all_empty.seconds = 1;
    all_empty.stamped_lines_per_second = 0;
    all_empty.raw_lines_per_second = 50;
    all_empty.empty_raw_line_percent = 100;
    Spec none_empty = all_empty;
    none_empty.empty_raw_line_percent = 0;

    const GeneratedLog empty = Generate(all_empty);
    const GeneratedLog full = Generate(none_empty);

    CHECK(empty.counts.empty == 50);
    CHECK(empty.text == std::string(50, '\n'));
    CHECK(full.counts.empty == 0);
}

TEST_CASE("the first second is the spec's start, in UTC") {
    // 1700000000 is 2023-11-14T22:13:20Z.
    CHECK(OneStampedLine(LineFormat::kPythonLogging).rfind("2023-11-14 22:13:20,000 - ", 0) == 0);
    CHECK(OneStampedLine(LineFormat::kIsoLevelName).rfind("2023-11-14T22:13:20.000+00:00 ", 0) == 0);
    CHECK(OneStampedLine(LineFormat::kSpdlog).rfind("[2023-11-14 22:13:20.000] [", 0) == 0);
    CHECK(OneStampedLine(LineFormat::kRcutils).find("] [1700000000.000000000] [") !=
          std::string::npos);
}

TEST_CASE("dates before 1970 and on a leap day are spelled right") {
    Spec before_epoch;
    before_epoch.seconds = 1;
    before_epoch.stamped_lines_per_second = 1;
    before_epoch.start_epoch_seconds = -1;
    Spec leap_day = before_epoch;
    leap_day.start_epoch_seconds = 1'709'164'800;

    const std::string last_second_of_1969 = Generate(before_epoch).text;
    const std::string february_29 = Generate(leap_day).text;

    CHECK(last_second_of_1969.rfind("1969-12-31 23:59:59,000 - ", 0) == 0);
    CHECK(february_29.rfind("2024-02-29 00:00:00,000 - ", 0) == 0);
}

TEST_CASE("each format is its logger's layout") {
    const std::string level = "(DEBUG|INFO|WARN|ERROR)";

    CHECK(std::regex_match(
        OneStampedLine(LineFormat::kRcutils),
        std::regex(R"(\[)" + level + R"(\] \[\d{10}\.\d{9}\] \[[a-z_]+\]: .+)")));
    CHECK(std::regex_match(
        OneStampedLine(LineFormat::kPythonLogging),
        std::regex(R"(\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2},\d{3} - [a-z_]+ - (DEBUG|INFO|WARNING|ERROR) - .+)")));
    CHECK(std::regex_match(
        OneStampedLine(LineFormat::kIsoLevelName),
        std::regex(R"(\d{4}-\d{2}-\d{2}T\d{2}:\d{2}:\d{2}\.\d{3}\+00:00 )" + level + R"( [a-z_]+ .+)")));
    CHECK(std::regex_match(
        OneStampedLine(LineFormat::kSpdlog),
        std::regex(R"(\[\d{4}-\d{2}-\d{2} \d{2}:\d{2}:\d{2}\.\d{3}\] \[[a-z_]+\] \[(debug|info|warning|error)\] .+)")));
}

TEST_CASE("a spent log hands out nothing more") {
    SyntheticLog log(SteadySpec(1));
    const std::string only_second = log.NextSecond();

    const std::string after = log.NextSecond();

    CHECK(!only_second.empty());
    CHECK(log.Done());
    CHECK(after.empty());
    CHECK(log.Written().total == 60);
}

TEST_CASE("negative counts read as zero") {
    Spec spec;
    spec.seconds = -3;
    spec.stamped_lines_per_second = -1;
    spec.raw_lines_per_second = -1;

    const GeneratedLog nothing = Generate(spec);

    CHECK(nothing.text.empty());
    CHECK(nothing.counts.total == 0);
}

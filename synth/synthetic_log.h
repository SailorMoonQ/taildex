// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// synthetic_log.h - log text made up from a seed, for tests and benchmarks.
//
// taildex is measured and tested against logs nobody recorded: the same Spec
// gives the same bytes on every machine, so a test can say exactly what it
// read and a benchmark can be repeated. No recorded log is ever checked in.
//
// A log is written one second at a time. A second holds `stamped` lines, each
// a complete record in one of the formats below, spread evenly through
// `raw` lines that carry no timestamp at all: what a program prints when it
// writes straight to stdout. Some of the raw lines are empty.
//
#include <cstdint>
#include <string>

namespace taildex::synth {

// How a stamped line is written, shown here for 2023-11-14T22:13:20.123Z.
enum class LineFormat {
    // rcutils' default console format, which is what a ROS 2 node prints:
    //   [INFO] [1700000000.123000000] [planner]: message
    kRcutils,
    // Python logging with the format string its own HOWTO configures,
    // "%(asctime)s - %(name)s - %(levelname)s - %(message)s":
    //   2023-11-14 22:13:20,123 - planner - INFO - message
    kPythonLogging,
    // No one logger's default: an ISO 8601 timestamp, then level, name and
    // message with a space between them, the way hand-rolled loggers write.
    //   2023-11-14T22:13:20.123+00:00 INFO planner message
    kIsoLevelName,
    // spdlog's default pattern for a named logger:
    //   [2023-11-14 22:13:20.123] [planner] [info] message
    kSpdlog,
};

// What to write. A negative count reads as zero and the percentage is clamped
// to 0..100.
struct Spec {
    LineFormat format = LineFormat::kPythonLogging;
    // The first second of the log, in UTC. The default is 2023-11-14T22:13:20Z.
    std::int64_t start_epoch_seconds = 1'700'000'000;
    int seconds = 60;
    int stamped_lines_per_second = 2;
    int raw_lines_per_second = 0;
    int empty_raw_line_percent = 0;
    std::uint64_t seed = 1;
};

// A flood: five stamped lines a second and 500 raw ones between them, five in
// a hundred of those empty. One process printing an error in a tight loop
// while the rest of the system logs normally; the shape that makes a viewer
// holding every line in memory run out of it.
[[nodiscard]] Spec FloodSpec(int seconds);

// An ordinary busy log: sixty stamped lines a second and nothing else.
[[nodiscard]] Spec SteadySpec(int seconds);

// How many lines were written. `raw` counts the empty ones too.
struct LineCounts {
    std::int64_t stamped = 0;
    std::int64_t raw = 0;
    std::int64_t empty = 0;
    std::int64_t total = 0;
};

// Writes the log a Spec describes, one second per call, so a benchmark can
// stream gigabytes of it without holding them.
class SyntheticLog {
 public:
    explicit SyntheticLog(const Spec& spec);

    // The next second of the log, every line ending in '\n'. Empty once the
    // spec's seconds are spent.
    [[nodiscard]] std::string NextSecond();

    [[nodiscard]] bool Done() const;

    // What NextSecond() has handed out so far.
    [[nodiscard]] LineCounts Written() const;

 private:
    [[nodiscard]] std::uint64_t NextRandom();
    [[nodiscard]] std::string StampedLine(int index_in_second);
    [[nodiscard]] std::string RawLine();

    Spec spec_;
    int second_ = 0;
    std::uint64_t random_state_;
    LineCounts written_;
};

// A whole log and what is in it.
struct GeneratedLog {
    std::string text;
    LineCounts counts;
};

// The whole of `spec`'s log in one string. For tests; a benchmark streams
// SyntheticLog::NextSecond() instead.
[[nodiscard]] GeneratedLog Generate(const Spec& spec);

}  // namespace taildex::synth

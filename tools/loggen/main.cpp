// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-loggen - write a synthetic log to stdout.
//
//   taildex-loggen --shape flood --seconds 3600 > flood.log
//
#include <array>
#include <charconv>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <utility>

#include "synth/synthetic_log.h"

namespace {

using taildex::synth::LineFormat;
using taildex::synth::Spec;

constexpr int kExitOk = 0;
constexpr int kExitWriteFailed = 1;
constexpr int kExitUsage = 2;

constexpr int kDefaultSeconds = 60;

constexpr std::string_view kUsage =
    "usage: taildex-loggen [options]\n"
    "\n"
    "Writes a synthetic log to stdout. The same options always give the same bytes.\n"
    "\n"
    "  --shape flood|steady   start from a named shape (default: steady)\n"
    "                           flood   5 stamped and 500 raw lines a second\n"
    "                           steady  60 stamped lines a second\n"
    "  --format rcutils|python|iso|spdlog\n"
    "                         how a stamped line is written (default: python)\n"
    "  --seconds N            how many seconds of log to write (default: 60)\n"
    "  --stamped N            stamped lines a second\n"
    "  --raw N                lines without a timestamp a second\n"
    "  --empty-percent N      how many raw lines in a hundred are empty\n"
    "  --start EPOCH          the first second, as UTC epoch seconds\n"
    "  --seed N               the random seed (default: 1)\n"
    "  --help                 print this and exit\n";

// The options that set one int of the spec.
struct IntOption {
    std::string_view name;
    int Spec::* field;
};

constexpr std::array<IntOption, 4> kIntOptions = {{
    {"--seconds", &Spec::seconds},
    {"--stamped", &Spec::stamped_lines_per_second},
    {"--raw", &Spec::raw_lines_per_second},
    {"--empty-percent", &Spec::empty_raw_line_percent},
}};

// What the command line asked for: a spec to write, the usage text, or
// neither because it could not be read (`error` then says why).
struct Request {
    Spec spec;
    bool help = false;
    std::string error;
};

// The whole of `text` as a number, or nothing.
template <typename Number>
std::optional<Number> ParseNumber(std::string_view text) {
    Number number{};
    const char* const end = text.data() + text.size();
    const std::from_chars_result parsed = std::from_chars(text.data(), end, number);
    if (parsed.ec != std::errc() || parsed.ptr != end) return std::nullopt;

    return number;
}

std::optional<LineFormat> ParseFormat(std::string_view text) {
    if (text == "rcutils") return LineFormat::kRcutils;
    if (text == "python") return LineFormat::kPythonLogging;
    if (text == "iso") return LineFormat::kIsoLevelName;
    if (text == "spdlog") return LineFormat::kSpdlog;

    return std::nullopt;
}

Request Failed(const Request& request, std::string error) {
    Request failed = request;
    failed.error = std::move(error);
    return failed;
}

Request BadValue(const Request& request, std::string_view option, std::string_view value) {
    return Failed(request, "bad value for " + std::string(option) + ": " + std::string(value));
}

// The shape named on the command line, wherever it is: it is the starting
// point the other options then change, so `--raw 10 --shape flood` and
// `--shape flood --raw 10` mean the same thing.
Request StartingPoint(int argc, char** argv) {
    Request request;
    request.spec = taildex::synth::SteadySpec(kDefaultSeconds);

    for (int i = 1; i + 1 < argc; ++i) {
        if (std::string_view(argv[i]) != "--shape") continue;

        const std::string_view shape = argv[i + 1];
        if (shape == "flood") {
            request.spec = taildex::synth::FloodSpec(kDefaultSeconds);
        } else if (shape == "steady") {
            request.spec = taildex::synth::SteadySpec(kDefaultSeconds);
        } else {
            return BadValue(request, "--shape", shape);
        }
    }

    return request;
}

// `request` with one option applied, or with the reason it could not be.
Request WithOption(const Request& request, std::string_view option, std::string_view value) {
    Request changed = request;

    for (const IntOption& known : kIntOptions) {
        if (option != known.name) continue;

        const std::optional<int> number = ParseNumber<int>(value);
        if (!number) return BadValue(request, option, value);

        changed.spec.*known.field = *number;
        return changed;
    }

    if (option == "--format") {
        const std::optional<LineFormat> format = ParseFormat(value);
        if (!format) return BadValue(request, option, value);

        changed.spec.format = *format;
        return changed;
    }

    if (option == "--start") {
        const std::optional<std::int64_t> start = ParseNumber<std::int64_t>(value);
        if (!start) return BadValue(request, option, value);

        changed.spec.start_epoch_seconds = *start;
        return changed;
    }

    if (option == "--seed") {
        const std::optional<std::uint64_t> seed = ParseNumber<std::uint64_t>(value);
        if (!seed) return BadValue(request, option, value);

        changed.spec.seed = *seed;
        return changed;
    }

    // StartingPoint() has read it already.
    if (option == "--shape") return changed;

    return Failed(request, "unknown option: " + std::string(option));
}

Request ParseArgs(int argc, char** argv) {
    Request request = StartingPoint(argc, argv);

    for (int i = 1; i < argc && request.error.empty(); i += 2) {
        const std::string_view option = argv[i];
        if (option == "--help") {
            request.help = true;
            return request;
        }

        if (i + 1 >= argc) return Failed(request, "missing value for " + std::string(option));

        request = WithOption(request, option, argv[i + 1]);
    }

    return request;
}

// False when stdout did not take all of `text`.
bool WriteAll(std::string_view text) {
    return std::fwrite(text.data(), 1, text.size(), stdout) == text.size();
}

int WriteFailed() {
    std::fprintf(stderr, "taildex-loggen: writing to stdout failed\n");
    return kExitWriteFailed;
}

}  // namespace

int main(int argc, char** argv) {
    const Request request = ParseArgs(argc, argv);
    if (!request.error.empty()) {
        std::fprintf(stderr, "taildex-loggen: %s\n\n", request.error.c_str());
        std::fwrite(kUsage.data(), 1, kUsage.size(), stderr);
        return kExitUsage;
    }

    if (request.help) {
        if (!WriteAll(kUsage)) return WriteFailed();
        return kExitOk;
    }

    taildex::synth::SyntheticLog log(request.spec);
    while (!log.Done()) {
        if (!WriteAll(log.NextSecond())) return WriteFailed();
    }

    if (std::fflush(stdout) != 0) return WriteFailed();

    return kExitOk;
}

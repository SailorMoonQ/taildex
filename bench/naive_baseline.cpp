// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-bench-naive - what holding every line of a flood in memory costs.
//
// The baseline the index is measured against: read the log, keep each line as
// a std::string. It prints how many bytes that holds per line, which is the
// number a viewer built this way pays for as long as the log grows.
//
//   taildex-bench-naive [seconds of flood, default 3600]
//
#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "synth/synthetic_log.h"

namespace {

constexpr int kDefaultSeconds = 3600;
constexpr int kExitUsage = 2;
constexpr double kBytesPerMebibyte = 1024.0 * 1024.0;

// What one line costs a std::vector<std::string>: the string object itself,
// plus its heap block when the text does not fit inside the object.
std::size_t HeldBytes(const std::string& line) {
    const std::size_t inline_capacity = std::string().capacity();
    const std::size_t heap = line.capacity() > inline_capacity ? line.capacity() + 1 : 0;
    return sizeof(std::string) + heap;
}

struct Baseline {
    std::int64_t lines = 0;
    std::size_t text_bytes = 0;
    std::size_t held_bytes = 0;
    double seconds = 0;
};

Baseline HoldEveryLine(int flood_seconds) {
    taildex::synth::SyntheticLog log(taildex::synth::FloodSpec(flood_seconds));
    std::vector<std::string> held;
    Baseline baseline;

    const auto started = std::chrono::steady_clock::now();
    while (!log.Done()) {
        const std::string second = log.NextSecond();
        baseline.text_bytes += second.size();

        std::size_t begin = 0;
        while (begin < second.size()) {
            const std::size_t end = second.find('\n', begin);
            held.emplace_back(second, begin, end - begin);
            baseline.held_bytes += HeldBytes(held.back());
            begin = end + 1;
        }
    }
    const std::chrono::duration<double> elapsed = std::chrono::steady_clock::now() - started;

    baseline.lines = static_cast<std::int64_t>(held.size());
    baseline.held_bytes += held.capacity() * sizeof(std::string) - held.size() * sizeof(std::string);
    baseline.seconds = elapsed.count();
    return baseline;
}

}  // namespace

int main(int argc, char** argv) {
    int flood_seconds = kDefaultSeconds;
    if (argc > 1) {
        const std::string_view text = argv[1];
        const char* const end = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data(), end, flood_seconds);
        if (argc > 2 || parsed.ec != std::errc() || parsed.ptr != end || flood_seconds < 0) {
            std::fprintf(stderr, "usage: taildex-bench-naive [seconds of flood]\n");
            return kExitUsage;
        }
    }

    const Baseline baseline = HoldEveryLine(flood_seconds);
    const double lines = static_cast<double>(baseline.lines);

    std::printf("flood_seconds        %d\n", flood_seconds);
    std::printf("lines                %lld\n", static_cast<long long>(baseline.lines));
    std::printf("text_mib             %.1f\n", static_cast<double>(baseline.text_bytes) / kBytesPerMebibyte);
    std::printf("held_mib             %.1f\n", static_cast<double>(baseline.held_bytes) / kBytesPerMebibyte);
    std::printf("held_bytes_per_line  %.1f\n", lines > 0 ? static_cast<double>(baseline.held_bytes) / lines : 0.0);
    std::printf("wall_seconds         %.2f  (generating included)\n", baseline.seconds);
    return 0;
}

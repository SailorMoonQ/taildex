// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-bench-index - what indexing a flood costs, and what it buys.
//
//   taildex-bench-index [packed|plain] [seconds of flood, default 3600]
//
// It writes the flood to a file of its own under the temporary directory, so
// that the text is on disk and not in this process, and then measures one of
// two ways of remembering where the lines are:
//
//   packed   taildex's index: strides in blocks, about two bytes a line
//   plain    an eight-byte offset and a flag byte for every line, in two
//            std::vector, which is what the packing is compared with
//
// One way a run, because the resident memory of the second would be measured
// on a heap the first had already grown.
//
#include <stdlib.h>
#include <unistd.h>

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "index/line_index.h"
#include "synth/synthetic_log.h"
#include "taildex/file_source.h"
#include "taildex/source.h"

namespace {

using taildex::FileSource;
using taildex::index::LineIndex;
using taildex::index::LineSpan;

constexpr int kDefaultSeconds = 3600;
constexpr int kExitFailed = 1;
constexpr int kExitUsage = 2;
constexpr double kBytesPerMebibyte = 1024.0 * 1024.0;
constexpr std::size_t kAdvanceBudgetBytes = 1024 * 1024;
constexpr int kLookups = 1'000'000;
constexpr int kScreens = 20'000;
constexpr std::uint64_t kScreenLines = 40;
// How far apart checkpoints would be in an index that keeps only some line
// starts and finds the rest by reading forward from the nearest one.
constexpr std::uint64_t kCheckpointEvery = 64;
constexpr double kSecondsPerDay = 86'400.0;

using Clock = std::chrono::steady_clock;

double SecondsSince(Clock::time_point start) {
    return std::chrono::duration<double>(Clock::now() - start).count();
}

// The memory this process has in RAM now.
std::size_t ResidentBytes() {
    std::ifstream statm("/proc/self/statm");
    std::size_t total_pages = 0;
    std::size_t resident_pages = 0;
    statm >> total_pages >> resident_pages;
    return resident_pages * static_cast<std::size_t>(::sysconf(_SC_PAGESIZE));
}

// The cheapest generator that will do for picking lines to look up.
class Picker {
 public:
    std::uint64_t Below(std::uint64_t limit) {
        state_ ^= state_ << 13;
        state_ ^= state_ >> 7;
        state_ ^= state_ << 17;
        return state_ % limit;
    }

 private:
    std::uint64_t state_ = 0x2545'F491'4F6C'DD1DULL;
};

// A file of this run's own, removed when the run ends.
class FloodFile {
 public:
    explicit FloodFile(int flood_seconds) {
        std::string pattern = (std::filesystem::temp_directory_path() / "taildex-bench-XXXXXX").string();
        const int fd = ::mkstemp(pattern.data());
        if (fd < 0) return;
        ::close(fd);
        path_ = pattern;

        taildex::synth::SyntheticLog log(taildex::synth::FloodSpec(flood_seconds));
        std::ofstream file(path_, std::ios::binary | std::ios::trunc);
        while (!log.Done()) {
            const std::string second = log.NextSecond();
            file.write(second.data(), static_cast<std::streamsize>(second.size()));
            bytes_ += second.size();
        }
        lines_ = static_cast<std::uint64_t>(log.Written().total);
        written_ = file.good();
    }

    ~FloodFile() {
        std::error_code ignored;
        if (!path_.empty()) std::filesystem::remove(path_, ignored);
    }

    FloodFile(const FloodFile&) = delete;
    FloodFile& operator=(const FloodFile&) = delete;

    [[nodiscard]] bool Written() const { return written_; }
    [[nodiscard]] const std::string& Path() const { return path_; }
    [[nodiscard]] std::uint64_t Lines() const { return lines_; }
    [[nodiscard]] std::size_t Bytes() const { return bytes_; }

 private:
    std::string path_;
    std::uint64_t lines_ = 0;
    std::size_t bytes_ = 0;
    bool written_ = false;
};

void PrintMemory(const char* what, std::size_t bytes, std::uint64_t lines, double lines_per_second) {
    const double per_line = static_cast<double>(bytes) / static_cast<double>(lines);
    std::printf("%-26s %8.1f MiB  %6.2f bytes/line  %8.1f MiB for a day of this flood\n",
                what,
                static_cast<double>(bytes) / kBytesPerMebibyte,
                per_line,
                per_line * lines_per_second * kSecondsPerDay / kBytesPerMebibyte);
}

// Reads forward from `checkpoint`'s start to the start of the line `ahead`
// lines later, the way an index with only some line starts would.
std::uint64_t ScanForward(FileSource& source, std::uint64_t offset, std::uint64_t ahead) {
    constexpr std::size_t kReadBytes = 4096;

    std::uint64_t lines_left = ahead;
    while (lines_left > 0) {
        const taildex::Chunk chunk = source.Read(offset, kReadBytes);
        if (chunk.bytes.empty()) break;

        std::size_t position = 0;
        while (lines_left > 0 && position < chunk.bytes.size()) {
            const void* const found =
                std::memchr(chunk.bytes.data() + position, '\n', chunk.bytes.size() - position);
            if (found == nullptr) {
                position = chunk.bytes.size();
                break;
            }

            position = static_cast<std::size_t>(static_cast<const char*>(found) - chunk.bytes.data()) + 1;
            --lines_left;
        }
        offset += position;
    }

    return offset;
}

int MeasurePacked(const FloodFile& flood, double lines_per_second) {
    FileSource source(flood.Path());
    LineIndex index(source, taildex::index::IndexOptions{});
    const std::size_t resident_before = ResidentBytes();

    const Clock::time_point started = Clock::now();
    while (true) {
        const taildex::index::Advanced advanced = index.Advance(kAdvanceBudgetBytes);
        if (!advanced.error.empty()) {
            std::fprintf(stderr, "taildex-bench-index: %s\n", advanced.error.c_str());
            return kExitFailed;
        }
        if (advanced.caught_up) break;
    }
    const double indexing_seconds = SecondsSince(started);
    const std::size_t resident_after = ResidentBytes();

    if (index.LineCount() != flood.Lines()) {
        std::fprintf(stderr, "taildex-bench-index: indexed %llu lines of %llu\n",
                     static_cast<unsigned long long>(index.LineCount()),
                     static_cast<unsigned long long>(flood.Lines()));
        return kExitFailed;
    }

    std::printf("indexing                   %8.1f MiB/s  %6.1f million lines/s\n",
                static_cast<double>(flood.Bytes()) / kBytesPerMebibyte / indexing_seconds,
                static_cast<double>(flood.Lines()) / 1e6 / indexing_seconds);
    PrintMemory("packed, by its own count", index.MemoryBytes(), flood.Lines(), lines_per_second);
    PrintMemory("packed, resident", resident_after - resident_before, flood.Lines(), lines_per_second);

    Picker picker;
    std::uint64_t checksum = 0;

    const Clock::time_point lookups_started = Clock::now();
    for (int i = 0; i < kLookups; ++i) checksum += index.Line(picker.Below(index.LineCount())).offset;
    std::printf("finding one line           %8.0f ns\n", SecondsSince(lookups_started) * 1e9 / kLookups);

    const Clock::time_point screens_started = Clock::now();
    for (int i = 0; i < kScreens; ++i) {
        const std::uint64_t first = picker.Below(index.LineCount() - kScreenLines);
        for (std::uint64_t line = first; line < first + kScreenLines; ++line) {
            const LineSpan span = index.Line(line);
            checksum += source.Read(span.offset, span.length).bytes.size();
        }
    }
    std::printf("reading a screen of %llu      %8.1f us  (the file is in the page cache)\n",
                static_cast<unsigned long long>(kScreenLines),
                SecondsSince(screens_started) * 1e6 / kScreens);

    // What keeping only every kCheckpointEvery-th line start would cost to
    // look up: on average half that many lines read forward from a checkpoint.
    const Clock::time_point scans_started = Clock::now();
    for (int i = 0; i < kScreens; ++i) {
        const std::uint64_t line = picker.Below(index.LineCount());
        const std::uint64_t checkpoint = line - line % kCheckpointEvery;
        checksum += ScanForward(source, index.Line(checkpoint).offset, line - checkpoint);
    }
    std::printf("finding one line by reading forward from a checkpoint every %llu lines: %.0f ns\n",
                static_cast<unsigned long long>(kCheckpointEvery),
                SecondsSince(scans_started) * 1e9 / kScreens);

    std::printf("(checksum %llu)\n", static_cast<unsigned long long>(checksum));
    return 0;
}

int MeasurePlain(const FloodFile& flood, double lines_per_second) {
    const std::size_t resident_before = ResidentBytes();

    std::vector<std::uint64_t> offsets;
    std::vector<std::uint8_t> flags;
    for (std::uint64_t line = 0; line < flood.Lines(); ++line) {
        offsets.push_back(line);
        flags.push_back(0);
    }
    const std::size_t resident_after = ResidentBytes();

    PrintMemory("plain, as sized", flood.Lines() * (sizeof(std::uint64_t) + 1), flood.Lines(), lines_per_second);
    PrintMemory("plain, as allocated",
                offsets.capacity() * sizeof(std::uint64_t) + flags.capacity(),
                flood.Lines(),
                lines_per_second);
    PrintMemory("plain, resident", resident_after - resident_before, flood.Lines(), lines_per_second);
    return 0;
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view way = argc > 1 ? argv[1] : "packed";
    int flood_seconds = kDefaultSeconds;
    if (argc > 2) {
        const std::string_view text = argv[2];
        const char* const end = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data(), end, flood_seconds);
        if (parsed.ec != std::errc() || parsed.ptr != end) flood_seconds = 0;
    }
    if (argc > 3 || flood_seconds <= 0 || (way != "packed" && way != "plain")) {
        std::fprintf(stderr, "usage: taildex-bench-index [packed|plain] [seconds of flood]\n");
        return kExitUsage;
    }

    const FloodFile flood(flood_seconds);
    if (!flood.Written()) {
        std::fprintf(stderr, "taildex-bench-index: could not write the flood file\n");
        return kExitFailed;
    }

    const double lines_per_second = static_cast<double>(flood.Lines()) / flood_seconds;
    std::printf("flood                      %8.1f MiB  %llu lines  %.0f lines/s\n",
                static_cast<double>(flood.Bytes()) / kBytesPerMebibyte,
                static_cast<unsigned long long>(flood.Lines()),
                lines_per_second);

    return way == "packed" ? MeasurePacked(flood, lines_per_second) : MeasurePlain(flood, lines_per_second);
}

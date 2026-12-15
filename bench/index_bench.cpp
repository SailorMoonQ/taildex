// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-bench-index - what indexing a log costs, and what it buys.
//
//   taildex-bench-index [packed|plain|streams|open|merged|filter|exchange] [seconds, default 3600] [flood|steady]
//
// It writes the log to a file of its own under the temporary directory, so
// that the text is on disk and not in this process, and then measures one
// thing:
//
//   packed   taildex's index: strides in blocks, about two bytes a line;
//            then the same with a format reading every line into records,
//            and what keeping a time for every record would cost against
//            reading it back from the line
//   plain    an eight-byte offset and a flag byte for every line, in two
//            std::vector, which is what the packing is compared with
//   streams  what a stream costs before its first line: many small logs, each
//            with a source and an index of its own, once just indexed and
//            once after an idle look
//
//   open     what opening a log through a session costs: how long until the
//            first screen can be read and until the whole log is in the
//            view, with the file in the page cache and again after the
//            kernel was asked to drop it, which is what "index only while
//            somebody is looking" pays every time somebody starts to look
//
//   merged   what a view of several streams costs on top of their indexes:
//            four logs of the given shape written over the same seconds, so
//            that their records interleave as finely as records can, and
//            then one flood beside three steady logs
//
//   filter   what filtering a log that is already in a session costs: how
//            long a view takes to fill and what it holds, by level, by a
//            word that some records have, and by a word that none has
//
//   exchange what looking at a view through a mirror costs, with both ends in
//            this process: a tick's question and answer, a screen of rows
//            read at the end and after a jump to anywhere, and what the
//            mirror holds
//
// One thing a run, because the resident memory of the second would be
// measured on a heap the first had already grown.
//
#include <fcntl.h>
#include <stdlib.h>
#include <unistd.h>

#include <charconv>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <system_error>
#include <vector>

#include "index/line_index.h"
#include "synth/synthetic_log.h"
#include "taildex/exchange.h"
#include "taildex/file_source.h"
#include "taildex/format.h"
#include "taildex/matcher.h"
#include "taildex/mirror.h"
#include "taildex/responder.h"
#include "taildex/session.h"
#include "taildex/source.h"
#include "taildex/view.h"
#include "text/line_text.h"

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
constexpr int kIdleStreams = 100;
constexpr int kIdleStreamSeconds = 60;
constexpr std::size_t kNoBudget = static_cast<std::size_t>(-1);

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

// A log in a file of this run's own, removed when the run ends.
class LogFile {
 public:
    explicit LogFile(const taildex::synth::Spec& spec) {
        std::string pattern = (std::filesystem::temp_directory_path() / "taildex-bench-XXXXXX").string();
        const int fd = ::mkstemp(pattern.data());
        if (fd < 0) return;
        ::close(fd);
        path_ = pattern;

        taildex::synth::SyntheticLog log(spec);
        std::ofstream file(path_, std::ios::binary | std::ios::trunc);
        while (!log.Done()) {
            const std::string second = log.NextSecond();
            file.write(second.data(), static_cast<std::streamsize>(second.size()));
            bytes_ += second.size();
        }
        lines_ = static_cast<std::uint64_t>(log.Written().total);
        written_ = file.good();
    }

    ~LogFile() {
        std::error_code ignored;
        if (!path_.empty()) std::filesystem::remove(path_, ignored);
    }

    LogFile(const LogFile&) = delete;
    LogFile& operator=(const LogFile&) = delete;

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
    std::printf("%-26s %8.1f MiB  %6.2f bytes/line  %8.1f MiB for a day of this log\n",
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

int MeasurePacked(const LogFile& flood, double lines_per_second) {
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

    std::printf("indexing, lines only       %8.1f MiB/s  %6.1f million lines/s\n",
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

int MeasurePlain(const LogFile& flood, double lines_per_second) {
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

// What the times of `times.size()` records take when kept in blocks of 256:
// the first whole, and after it the distance from each to the next in the
// fewest bytes that hold the longest distance of the block.
std::size_t PackedTimeBytes(const std::vector<std::int64_t>& times) {
    constexpr std::size_t kBlock = 256;

    std::size_t bytes = 0;
    for (std::size_t begin = 0; begin < times.size(); begin += kBlock) {
        const std::size_t end = std::min(begin + kBlock, times.size());

        std::uint64_t longest = 0;
        for (std::size_t i = begin + 1; i < end; ++i) {
            const std::int64_t distance = times[i] - times[i - 1];
            longest = std::max(longest, static_cast<std::uint64_t>(distance < 0 ? -distance : distance) * 2);
        }

        std::size_t width = 8;
        if (longest <= 0xFF) width = 1;
        else if (longest <= 0xFFFF) width = 2;
        else if (longest <= 0xFFFF'FFFF) width = 4;

        bytes += sizeof(std::int64_t) + (end - begin - 1) * width;
    }

    return bytes;
}

// The same log indexed with a format reading every line, and the two ways of
// knowing when a record was written.
int MeasureRecords(const LogFile& log, double lines_per_second) {
    using namespace std::chrono_literals;
    const std::unique_ptr<taildex::Format> format = taildex::PythonLoggingFormat(0s);

    FileSource source(log.Path());
    taildex::index::IndexOptions options;
    options.format = format.get();
    LineIndex index(source, options);

    const Clock::time_point started = Clock::now();
    while (!index.Advance(kAdvanceBudgetBytes).caught_up) {
    }
    const double indexing_seconds = SecondsSince(started);
    std::printf("indexing, with records     %8.1f MiB/s  %6.1f million lines/s  (Python logging's format)\n",
                static_cast<double>(log.Bytes()) / kBytesPerMebibyte / indexing_seconds,
                static_cast<double>(log.Lines()) / 1e6 / indexing_seconds);

    // Every record's time, read back from its first line.
    std::vector<std::int64_t> times;
    const Clock::time_point reading_started = Clock::now();
    for (std::uint64_t line = 0; line < index.LineCount(); ++line) {
        if (!index.Line(line).starts_record) continue;

        const taildex::text::LineText text = taildex::text::ReadLineText(source, index, line);
        const taildex::ParsedLine parsed = format->Parse(text.text);
        if (parsed.time_nanos) times.push_back(*parsed.time_nanos);
    }
    const double reading_seconds = SecondsSince(reading_started);
    if (times.empty()) return 0;

    const double records = static_cast<double>(times.size());
    const double records_per_day = records / static_cast<double>(log.Lines()) * lines_per_second * kSecondsPerDay;
    const double plain = sizeof(std::int64_t);
    const double packed = static_cast<double>(PackedTimeBytes(times)) / records;
    std::printf("records with a time        %8.0f  (%.1f lines a record)\n", records,
                static_cast<double>(log.Lines()) / records);
    std::printf("a time a record, plain     %8.2f bytes/record  %8.1f MiB for a day of this log\n", plain,
                plain * records_per_day / kBytesPerMebibyte);
    std::printf("a time a record, packed    %8.2f bytes/record  %8.1f MiB for a day of this log\n", packed,
                packed * records_per_day / kBytesPerMebibyte);
    std::printf("reading a time back from its line instead: %.0f ns a record\n",
                reading_seconds * 1e9 / records);
    return 0;
}

// Many small logs, each with a source and an index of its own.
int MeasureStreams() {
    std::vector<std::unique_ptr<LogFile>> files;
    for (int i = 0; i < kIdleStreams; ++i) {
        files.push_back(std::make_unique<LogFile>(taildex::synth::SteadySpec(kIdleStreamSeconds)));
        if (!files.back()->Written()) {
            std::fprintf(stderr, "taildex-bench-index: could not write a log file\n");
            return kExitFailed;
        }
    }

    const std::size_t resident_before = ResidentBytes();
    std::vector<std::unique_ptr<FileSource>> sources;
    std::vector<std::unique_ptr<LineIndex>> indexes;
    for (const std::unique_ptr<LogFile>& file : files) {
        sources.push_back(std::make_unique<FileSource>(file->Path()));
        indexes.push_back(std::make_unique<LineIndex>(*sources.back(), taildex::index::IndexOptions{}));
        indexes.back()->Advance(kNoBudget);
    }
    const std::size_t resident_indexed = ResidentBytes();

    // Nothing new to read: what a stream that is only watched goes on costing.
    // Two looks, because a source gives its long-read buffer back on the look
    // after a round that did not need it.
    for (int look = 0; look < 2; ++look) {
        for (const std::unique_ptr<LineIndex>& index : indexes) index->Advance(kNoBudget);
    }
    const std::size_t resident_idle = ResidentBytes();

    std::printf("%d streams of %llu lines each\n", kIdleStreams,
                static_cast<unsigned long long>(files.front()->Lines()));
    std::printf("just indexed               %8.1f KiB a stream, resident\n",
                static_cast<double>(resident_indexed - resident_before) / 1024.0 / kIdleStreams);
    std::printf("after two idle looks       %8.1f KiB a stream, resident\n",
                static_cast<double>(resident_idle - resident_before) / 1024.0 / kIdleStreams);
    return 0;
}

// Opens `log` through a session and reads it to its end.
int OpenOnce(const LogFile& log, const char* what) {
    using namespace std::chrono_literals;
    constexpr std::size_t kPollBudgetBytes = 1024 * 1024;

    const std::size_t resident_before = ResidentBytes();
    taildex::Session session;
    taildex::StreamOptions options;
    options.format = taildex::PythonLoggingFormat(0s);
    session.AddStream("log", std::make_unique<FileSource>(log.Path()), options);

    const Clock::time_point started = Clock::now();
    taildex::ViewState state = session.Poll(kPollBudgetBytes);
    const std::size_t first_screen = session.ReadRows(state.generation, 0, kScreenLines).rows.size();
    const double first_screen_seconds = SecondsSince(started);

    int polls = 1;
    while (!state.caught_up) {
        state = session.Poll(kPollBudgetBytes);
        ++polls;
    }
    const double whole_seconds = SecondsSince(started);
    const std::size_t resident_after = ResidentBytes();

    if (state.end_row != log.Lines() || first_screen == 0) {
        std::fprintf(stderr, "taildex-bench-index: the view has %llu rows of %llu\n",
                     static_cast<unsigned long long>(state.end_row),
                     static_cast<unsigned long long>(log.Lines()));
        return kExitFailed;
    }

    std::printf("%-26s first screen after %6.1f ms; whole log after %7.2f s in %d polls of 1 MiB (%.0f MiB/s)\n",
                what, first_screen_seconds * 1e3, whole_seconds, polls,
                static_cast<double>(log.Bytes()) / kBytesPerMebibyte / whole_seconds);
    std::printf("%-26s %8.1f MiB resident, %.2f bytes/row\n", "",
                static_cast<double>(resident_after - resident_before) / kBytesPerMebibyte,
                static_cast<double>(resident_after - resident_before) / static_cast<double>(log.Lines()));
    return 0;
}

// Several logs in one view, read to the end.
int MergeOnce(const std::vector<taildex::synth::Spec>& specs, const char* what) {
    using namespace std::chrono_literals;
    constexpr std::size_t kPollBudgetBytes = 1024 * 1024;

    std::vector<std::unique_ptr<LogFile>> files;
    std::uint64_t lines = 0;
    std::size_t bytes = 0;
    for (const taildex::synth::Spec& spec : specs) {
        files.push_back(std::make_unique<LogFile>(spec));
        if (!files.back()->Written()) {
            std::fprintf(stderr, "taildex-bench-index: could not write a log file\n");
            return kExitFailed;
        }
        lines += files.back()->Lines();
        bytes += files.back()->Bytes();
    }

    const std::size_t resident_before = ResidentBytes();
    taildex::Session session;
    for (const std::unique_ptr<LogFile>& file : files) {
        taildex::StreamOptions options;
        options.format = taildex::PythonLoggingFormat(0s);
        session.AddStream("log", std::make_unique<FileSource>(file->Path()), options);
    }

    const Clock::time_point started = Clock::now();
    taildex::ViewState state = session.Poll(kPollBudgetBytes);
    while (!state.caught_up) state = session.Poll(kPollBudgetBytes);
    const double seconds = SecondsSince(started);
    const std::size_t resident_after = ResidentBytes();

    if (state.end_row != lines) {
        std::fprintf(stderr, "taildex-bench-index: the view has %llu rows of %llu\n",
                     static_cast<unsigned long long>(state.end_row), static_cast<unsigned long long>(lines));
        return kExitFailed;
    }

    const double rows = static_cast<double>(lines);
    std::printf("%-28s %zu streams, %.1f MiB, %llu rows, in the view after %.2f s (%.0f MiB/s)\n", what,
                specs.size(), static_cast<double>(bytes) / kBytesPerMebibyte,
                static_cast<unsigned long long>(lines), seconds,
                static_cast<double>(bytes) / kBytesPerMebibyte / seconds);
    std::printf("%-28s %.2f bytes/row by its own count, %.2f resident\n", "",
                static_cast<double>(session.MemoryBytes()) / rows,
                static_cast<double>(resident_after - resident_before) / rows);
    return 0;
}

int MeasureMerged(int seconds, std::string_view shape) {
    const taildex::synth::Spec one =
        shape == "flood" ? taildex::synth::FloodSpec(seconds) : taildex::synth::SteadySpec(seconds);

    // The same seconds in every log, and another seed in each so that they
    // are not the same text.
    std::vector<taildex::synth::Spec> alike(4, one);
    for (std::size_t i = 0; i < alike.size(); ++i) alike[i].seed = i + 1;
    const int interleaved = MergeOnce(alike, "four alike, interleaved");
    if (interleaved != 0) return interleaved;

    std::vector<taildex::synth::Spec> mixed(4, taildex::synth::SteadySpec(seconds));
    mixed[0] = taildex::synth::FloodSpec(seconds);
    for (std::size_t i = 0; i < mixed.size(); ++i) mixed[i].seed = i + 1;
    return MergeOnce(mixed, "a flood beside three steady");
}

// Asks the kernel to forget the file's pages, so that the next read of it
// comes from the disk. False when it could not be asked.
bool DropFromPageCache(const std::string& path) {
    const int fd = ::open(path.c_str(), O_RDONLY | O_CLOEXEC);
    if (fd < 0) return false;

    // Pages still waiting to be written cannot be dropped.
    const bool asked = ::fsync(fd) == 0 && ::posix_fadvise(fd, 0, 0, POSIX_FADV_DONTNEED) == 0;
    ::close(fd);
    return asked;
}

// Fills a view with `filter` over a session that has read its log, and says
// how long that took and what the view holds.
void FillOnce(taildex::Session& session, const LogFile& log, taildex::Filter filter, const char* what) {
    constexpr std::size_t kAdvanceBudget = 1024 * 1024;

    taildex::View view(session, std::move(filter));
    const Clock::time_point started = Clock::now();
    int calls = 1;
    while (!view.Advance(kAdvanceBudget).caught_up) ++calls;
    const double seconds = SecondsSince(started);

    const double rows = static_cast<double>(log.Lines());
    std::printf("%-26s %8.0f ms in %5d calls  (%.0f million rows/s, %.0f MiB/s of the log)\n", what, seconds * 1e3,
                calls, rows / 1e6 / seconds, static_cast<double>(log.Bytes()) / kBytesPerMebibyte / seconds);
    std::printf("%-26s %llu rows pass; the view holds %.1f KiB, %.3f bytes a row of the log\n", "",
                static_cast<unsigned long long>(view.State().end_row),
                static_cast<double>(view.MemoryBytes()) / 1024.0, static_cast<double>(view.MemoryBytes()) / rows);
}

// The least a matcher can do with a line: look for a run of characters in it,
// as written. What the bench says of it is the cost of asking a matcher at
// all; a matcher that does more costs more.
class SubstringMatcher final : public taildex::Matcher {
 public:
    explicit SubstringMatcher(std::string_view wanted) : wanted_(wanted) {}

    void Begin() override {}
    bool Take(std::string_view line) override { return line.find(wanted_) != std::string_view::npos; }

 private:
    std::string wanted_;
};

int MeasureFilter(const LogFile& log) {
    using namespace std::chrono_literals;

    taildex::Session session;
    taildex::StreamOptions options;
    options.format = taildex::PythonLoggingFormat(0s);
    session.AddStream("log", std::make_unique<FileSource>(log.Path()), options);
    while (!session.Poll(kAdvanceBudgetBytes).caught_up) {
    }

    FillOnce(session, log, taildex::Filter{}, "no filter");

    taildex::Filter errors;
    errors.levels.fill(false);
    errors.levels[taildex::LevelIndex(taildex::Level::kError)] = true;
    FillOnce(session, log, errors, "errors only");

    // In about one stamped line in fifty.
    taildex::Filter some_word;
    some_word.words = {"depth 7"};
    FillOnce(session, log, some_word, "a word some records have");

    // In very many records, and its capital hardly anywhere: what somebody
    // types first.
    taildex::Filter common_word;
    common_word.words = {"camera"};
    FillOnce(session, log, common_word, "a word many records have");

    taildex::Filter absent_word;
    absent_word.words = {"no such words anywhere"};
    FillOnce(session, log, absent_word, "a word no record has");

    session.AddMatcher("substring", [](std::string_view argument) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<SubstringMatcher>(argument);
        return made;
    });
    taildex::Filter absent_by_matcher;
    absent_by_matcher.matcher = "substring";
    absent_by_matcher.matcher_argument = "no such words anywhere";
    FillOnce(session, log, absent_by_matcher, "the same, by a matcher");

    // A word filter reads the whole log again, every time it is set. This is
    // what that costs when the log is no longer in memory.
    if (DropFromPageCache(log.Path())) {
        FillOnce(session, log, absent_word, "the same, file dropped first");
    }
    return 0;
}

// Looks at the log through a mirror whose responder is in this process, as a
// list on a screen would: a tick, then the rows it shows.
int MeasureExchange(const LogFile& log) {
    using namespace std::chrono_literals;
    constexpr std::size_t kScreenRows = 40;
    constexpr int kRounds = 2000;

    taildex::Session session;
    taildex::StreamOptions options;
    options.format = taildex::PythonLoggingFormat(0s);
    session.AddStream("log", std::make_unique<FileSource>(log.Path()), options);
    taildex::Responder responder(session);
    taildex::ViewMirror mirror(1, taildex::MirrorOptions{}, [&responder](const taildex::Question& question) {
        return responder.Reply(question);
    });

    const taildex::DriveBudget budget{kAdvanceBudgetBytes, kAdvanceBudgetBytes};
    const auto tick = [&] {
        responder.Drive(budget);
        if (const std::optional<taildex::Question> question = mirror.TakeQuestion()) {
            mirror.Accept(responder.Reply(*question));
        }
    };
    const Clock::time_point opened = Clock::now();
    tick();
    while (!mirror.State().caught_up) tick();
    const double open_seconds = SecondsSince(opened);
    const taildex::ViewState state = mirror.State();

    // A tick with nothing new, the list at the end: the question, the answer
    // with the rows at the end, and taking it.
    const Clock::time_point idle_started = Clock::now();
    for (int round = 0; round < kRounds; ++round) tick();
    const double idle_seconds = SecondsSince(idle_started);

    // A screen at the end, which the tick has already brought.
    std::size_t rows_read = 0;
    const Clock::time_point end_started = Clock::now();
    for (int round = 0; round < kRounds; ++round) {
        rows_read += mirror.Rows(state.generation, state.end_row - kScreenRows, kScreenRows).rows.size();
    }
    const double end_seconds = SecondsSince(end_started);

    // A screen somewhere else every time: nothing of it is held, so each is a
    // question and an answer of a block or two.
    std::uint64_t random = 0x9E3779B97F4A7C15ULL;
    const Clock::time_point jump_started = Clock::now();
    for (int round = 0; round < kRounds; ++round) {
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        const std::uint64_t first_row = random % (state.end_row - kScreenRows);
        rows_read += mirror.Rows(state.generation, first_row, kScreenRows).rows.size();
    }
    const double jump_seconds = SecondsSince(jump_started);

    std::printf("%-28s %.2f s until the mirror has the whole log, %llu rows\n", "through a mirror",
                open_seconds, static_cast<unsigned long long>(state.end_row));
    std::printf("%-28s %.1f microseconds\n", "a tick with nothing new", idle_seconds * 1e6 / kRounds);
    std::printf("%-28s %.1f microseconds\n", "a screen of 40 at the end", end_seconds * 1e6 / kRounds);
    std::printf("%-28s %.1f microseconds\n", "a screen of 40 after a jump", jump_seconds * 1e6 / kRounds);
    std::printf("%-28s %.1f KiB (%zu rows read)\n", "the mirror holds",
                static_cast<double>(mirror.MemoryBytes()) / 1024.0, rows_read);
    return 0;
}

int MeasureOpen(const LogFile& log) {
    const int warm = OpenOnce(log, "open, file in page cache");
    if (warm != 0) return warm;

    if (!DropFromPageCache(log.Path())) {
        std::printf("open, file not in cache    not measured: the kernel could not be asked to drop the file\n");
        return 0;
    }

    return OpenOnce(log, "open, file dropped first");
}

}  // namespace

int main(int argc, char** argv) {
    const std::string_view way = argc > 1 ? argv[1] : "packed";
    const std::string_view shape = argc > 3 ? argv[3] : "flood";
    int flood_seconds = kDefaultSeconds;
    if (argc > 2) {
        const std::string_view text = argv[2];
        const char* const end = text.data() + text.size();
        const std::from_chars_result parsed = std::from_chars(text.data(), end, flood_seconds);
        if (parsed.ec != std::errc() || parsed.ptr != end) flood_seconds = 0;
    }
    const bool known_way = way == "packed" || way == "plain" || way == "streams" || way == "open" ||
                           way == "merged" || way == "filter" || way == "exchange";
    const bool known_shape = shape == "flood" || shape == "steady";
    if (argc > 4 || flood_seconds <= 0 || !known_way || !known_shape) {
        std::fprintf(stderr,
                     "usage: taildex-bench-index [packed|plain|streams|open|merged|filter|exchange] [seconds] [flood|steady]\n");
        return kExitUsage;
    }

    if (way == "streams") return MeasureStreams();
    if (way == "merged") return MeasureMerged(flood_seconds, shape);

    const LogFile flood(shape == "flood" ? taildex::synth::FloodSpec(flood_seconds)
                                         : taildex::synth::SteadySpec(flood_seconds));
    if (!flood.Written()) {
        std::fprintf(stderr, "taildex-bench-index: could not write the log file\n");
        return kExitFailed;
    }

    const double lines_per_second = static_cast<double>(flood.Lines()) / flood_seconds;
    std::printf("%-26s %8.1f MiB  %llu lines  %.0f lines/s\n",
                std::string(shape).c_str(),
                static_cast<double>(flood.Bytes()) / kBytesPerMebibyte,
                static_cast<unsigned long long>(flood.Lines()),
                lines_per_second);

    if (way == "plain") return MeasurePlain(flood, lines_per_second);
    if (way == "open") return MeasureOpen(flood);
    if (way == "filter") return MeasureFilter(flood);
    if (way == "exchange") return MeasureExchange(flood);

    const int packed = MeasurePacked(flood, lines_per_second);
    return packed != 0 ? packed : MeasureRecords(flood, lines_per_second);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// timeline.h - which line of which stream each row of a view is.
//
// A view's rows are lines of its streams, put in one order. The timeline is
// that order and nothing else: for a row number, the stream and the line.
//
// IT ONLY GROWS AT ITS END, and a stream's lines enter it in the stream's own
// order with none left out. So a row number names the same line for as long as
// the timeline is not cleared, what has changed since somebody last looked is
// how much longer it is, and a line never has to be named: it is the next one
// of its stream.
//
// It is kept as RUNS, a count of consecutive lines of one stream. The rows of
// a stream that nothing interleaves with are one run however long the stream
// grows. Runs are kept in blocks of kRunsPerBlock; a full block is packed with
// the narrowest widths that hold its stream numbers and its counts, and
// carries how many lines of each stream came before it, eight bytes a stream.
//
// WHAT THAT COSTS depends on how many streams there are. A run of one line is
// two bytes, and a block's account of what came before it is spread over its
// 256 runs: with records alternating line by line, 2.2 bytes a row for four
// streams, 2.6 for sixteen, 4.1 for sixty-four and 12.5 for three hundred.
// This is made for tens of streams. For hundreds the account would have to be
// kept every so many blocks instead of in each.
//
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace taildex::session {

inline constexpr std::size_t kRunsPerBlock = 256;

// Where a row is: a line of a stream.
struct Place {
    std::uint32_t stream = 0;
    std::uint64_t line = 0;
};

// The rows around a row that are consecutive lines of the same stream.
struct RunOfRows {
    std::uint64_t first_row = 0;
    std::uint64_t row_count = 0;
    Place first;
};

class Timeline {
 public:
    class Walk;

    // `line_count` more rows at the end: the next lines of `stream`.
    void Append(std::uint32_t stream, std::uint64_t line_count);

    [[nodiscard]] std::uint64_t RowCount() const;

    // Where `row` is; it must be below RowCount().
    [[nodiscard]] Place At(std::uint64_t row) const;

    // The run `row` is in; it must be below RowCount(). Looked up from
    // nothing each time: whoever asks for row after row keeps a Walk.
    [[nodiscard]] RunOfRows RunAt(std::uint64_t row) const;

    // How many lines of `stream` are rows.
    [[nodiscard]] std::uint64_t LineCount(std::uint32_t stream) const;

    // The row that line `line` of `stream` is; `line` must be below
    // LineCount(stream).
    [[nodiscard]] std::uint64_t RowOf(std::uint32_t stream, std::uint64_t line) const;

    void Clear();

    // The bytes this holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    // A full block. `packed` holds, one after the other: for each of
    // `stream_count` streams, how many of its lines came before the block
    // (eight bytes each); kRunsPerBlock stream numbers of `stream_width`
    // bytes; kRunsPerBlock line counts of `count_width` bytes.
    struct Block {
        std::uint64_t first_row = 0;
        std::unique_ptr<std::uint8_t[]> packed;
        std::uint32_t stream_count = 0;
        std::uint8_t stream_width = 0;
        std::uint8_t count_width = 0;
    };

    struct Run {
        std::uint32_t stream = 0;
        std::uint64_t line_count = 0;
    };

    // A run as it is stored, with where it is.
    struct StoredRun {
        std::size_t block = 0;
        std::size_t index = 0;
        std::uint64_t first_row = 0;
        std::uint64_t first_line = 0;
        Run run;
    };

    [[nodiscard]] std::uint64_t FirstRow(std::size_t block) const;
    [[nodiscard]] Run RunIn(std::size_t block, std::size_t index) const;
    // How many lines of `stream` came before `block`.
    [[nodiscard]] std::uint64_t LinesBefore(std::size_t block, std::uint32_t stream) const;
    [[nodiscard]] StoredRun Find(std::uint64_t row) const;
    void Seal();

    std::vector<Block> sealed_;
    std::size_t packed_bytes_ = 0;

    // The block still being filled, unpacked, and how many lines of each
    // stream came before it.
    std::vector<Run> open_;
    std::uint64_t open_first_row_ = 0;
    std::vector<std::uint64_t> open_lines_before_;

    // How many lines of each stream are rows.
    std::vector<std::uint64_t> lines_placed_;
    std::uint64_t row_count_ = 0;
    // How many times it was cleared: a Walk made before is nowhere in it.
    std::uint64_t clear_count_ = 0;
};

// The run a row is in, for somebody who asks about rows in order.
//
// It stays at the run it was last asked about and knows how many lines of
// every stream came before that run. A row in the same run, or in one a
// little further on, is then reached by going from run to run, where
// Timeline::RunAt looks through a block of runs for every row it is asked
// about: with streams whose records alternate line by line that was half a
// microsecond a row. A row before the run, or far after it, is looked up.
//
// It answers what Timeline::RunAt answers, always: the timeline may grow or
// be cleared between two questions. It must not outlive the timeline.
class Timeline::Walk {
 public:
    explicit Walk(const Timeline& timeline);

    // The run `row` is in; it must be below the timeline's RowCount().
    [[nodiscard]] RunOfRows RunAt(std::uint64_t row);

    // The bytes this holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    void LookUp(std::uint64_t row);
    void GoToTheNextRun(const Run& run);

    const Timeline& timeline_;

    // Where it is: a stored run, the row it begins at, and how many lines of
    // each stream came before it. Not how long the run is: the timeline's
    // last run grows.
    bool is_somewhere_ = false;
    std::uint64_t clear_count_ = 0;
    std::size_t block_ = 0;
    std::size_t index_ = 0;
    std::uint64_t first_row_ = 0;
    std::vector<std::uint64_t> lines_before_;
};

}  // namespace taildex::session

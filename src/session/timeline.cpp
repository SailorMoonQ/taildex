// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "session/timeline.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <utility>

namespace taildex::session {
namespace {

constexpr std::size_t kCursorBytes = sizeof(std::uint64_t);

// The fewest bytes, of one, two, four and eight, that hold `largest`.
std::uint8_t WidthFor(std::uint64_t largest) {
    if (largest <= std::numeric_limits<std::uint8_t>::max()) return 1;
    if (largest <= std::numeric_limits<std::uint16_t>::max()) return 2;
    if (largest <= std::numeric_limits<std::uint32_t>::max()) return 4;

    return 8;
}

// A number in `width` bytes, lowest first.
void Store(std::uint8_t* at, std::uint8_t width, std::uint64_t value) {
    for (std::uint8_t i = 0; i < width; ++i) at[i] = static_cast<std::uint8_t>(value >> (8 * i));
}

std::uint64_t Load(const std::uint8_t* at, std::uint8_t width) {
    std::uint64_t value = 0;
    for (std::uint8_t i = 0; i < width; ++i) value |= std::uint64_t{at[i]} << (8 * i);

    return value;
}

}  // namespace

void Timeline::Append(std::uint32_t stream, std::uint64_t line_count) {
    if (line_count == 0) return;

    if (stream >= lines_placed_.size()) lines_placed_.resize(std::size_t{stream} + 1, 0);

    // More lines of the stream the open block ends with are the same run,
    // longer.
    if (!open_.empty() && open_.back().stream == stream) {
        open_.back().line_count += line_count;
    } else {
        if (open_.size() == kRunsPerBlock) Seal();
        open_.push_back({stream, line_count});
    }

    lines_placed_[stream] += line_count;
    row_count_ += line_count;
}

std::uint64_t Timeline::RowCount() const { return row_count_; }

Place Timeline::At(std::uint64_t row) const {
    const StoredRun found = Find(row);

    Place place;
    place.stream = found.run.stream;
    place.line = found.first_line + (row - found.first_row);
    return place;
}

RunOfRows Timeline::RunAt(std::uint64_t row) const {
    // A stored run is a whole one. Two next to each other are of two streams,
    // across the end of a block as within one: more lines of the stream a
    // block ends with make its last run longer, full or not, and only a run
    // of another stream begins the next block.
    const StoredRun found = Find(row);

    RunOfRows rows;
    rows.first_row = found.first_row;
    rows.row_count = found.run.line_count;
    rows.first.stream = found.run.stream;
    rows.first.line = found.first_line;
    return rows;
}

std::uint64_t Timeline::LineCount(std::uint32_t stream) const {
    return stream < lines_placed_.size() ? lines_placed_[stream] : 0;
}

std::uint64_t Timeline::RowOf(std::uint32_t stream, std::uint64_t line) const {
    // The last block before which no more than `line` lines of the stream
    // came: the line is in it, or the stream has no line in it and the line is
    // in a later one, which the search below rules out by taking the last.
    std::size_t block = sealed_.size();
    if (line < LinesBefore(sealed_.size(), stream)) {
        std::size_t low = 0;
        std::size_t high = sealed_.size();
        while (high - low > 1) {
            const std::size_t middle = low + (high - low) / 2;
            if (LinesBefore(middle, stream) <= line) {
                low = middle;
            } else {
                high = middle;
            }
        }
        block = low;
    }

    std::uint64_t row = FirstRow(block);
    std::uint64_t lines_before = LinesBefore(block, stream);
    for (std::size_t index = 0;; ++index) {
        const Run run = RunIn(block, index);
        if (run.stream == stream) {
            if (line < lines_before + run.line_count) return row + (line - lines_before);

            lines_before += run.line_count;
        }
        row += run.line_count;
    }
}

void Timeline::Clear() {
    sealed_.clear();
    packed_bytes_ = 0;
    open_.clear();
    open_first_row_ = 0;
    open_lines_before_.clear();
    lines_placed_.clear();
    row_count_ = 0;
    ++clear_count_;
}

std::size_t Timeline::MemoryBytes() const {
    return sealed_.capacity() * sizeof(Block) + packed_bytes_ + open_.capacity() * sizeof(Run) +
           (open_lines_before_.capacity() + lines_placed_.capacity()) * kCursorBytes;
}

std::uint64_t Timeline::FirstRow(std::size_t block) const {
    return block < sealed_.size() ? sealed_[block].first_row : open_first_row_;
}

Timeline::Run Timeline::RunIn(std::size_t block, std::size_t index) const {
    if (block == sealed_.size()) return open_[index];

    const Block& sealed = sealed_[block];
    const std::uint8_t* const streams = sealed.packed.get() + sealed.stream_count * kCursorBytes;
    const std::uint8_t* const counts = streams + kRunsPerBlock * sealed.stream_width;

    Run run;
    run.stream = static_cast<std::uint32_t>(Load(streams + index * sealed.stream_width, sealed.stream_width));
    run.line_count = Load(counts + index * sealed.count_width, sealed.count_width);
    return run;
}

std::uint64_t Timeline::LinesBefore(std::size_t block, std::uint32_t stream) const {
    if (block == sealed_.size()) return stream < open_lines_before_.size() ? open_lines_before_[stream] : 0;

    // A stream first seen after the block was made had no lines before it.
    const Block& sealed = sealed_[block];
    if (stream >= sealed.stream_count) return 0;

    return Load(sealed.packed.get() + std::size_t{stream} * kCursorBytes, kCursorBytes);
}

Timeline::StoredRun Timeline::Find(std::uint64_t row) const {
    // The last block that begins at or before the row.
    std::size_t block = sealed_.size();
    if (row < open_first_row_) {
        const auto after = std::upper_bound(
            sealed_.begin(),
            sealed_.end(),
            row,
            [](std::uint64_t wanted, const Block& sealed) { return wanted < sealed.first_row; });
        block = static_cast<std::size_t>(after - sealed_.begin()) - 1;
    }

    // Through the block's runs to the one that holds the row, counting the
    // lines of every stream on the way: the run's first line is how many of
    // its stream's lines came before it.
    StoredRun found;
    found.block = block;
    found.first_row = FirstRow(block);
    for (found.index = 0;; ++found.index) {
        found.run = RunIn(block, found.index);
        if (row < found.first_row + found.run.line_count) break;

        found.first_row += found.run.line_count;
    }

    found.first_line = LinesBefore(block, found.run.stream);
    for (std::size_t index = 0; index < found.index; ++index) {
        const Run earlier = RunIn(block, index);
        if (earlier.stream == found.run.stream) found.first_line += earlier.line_count;
    }

    return found;
}

void Timeline::Seal() {
    std::uint32_t largest_stream = 0;
    std::uint64_t largest_count = 0;
    for (const Run& run : open_) {
        largest_stream = std::max(largest_stream, run.stream);
        largest_count = std::max(largest_count, run.line_count);
    }

    Block block;
    block.first_row = open_first_row_;
    block.stream_count = static_cast<std::uint32_t>(open_lines_before_.size());
    block.stream_width = WidthFor(largest_stream);
    block.count_width = WidthFor(largest_count);

    const std::size_t cursor_bytes = block.stream_count * kCursorBytes;
    const std::size_t size = cursor_bytes + kRunsPerBlock * (block.stream_width + block.count_width);
    block.packed = std::make_unique<std::uint8_t[]>(size);

    std::uint8_t* const cursors = block.packed.get();
    std::uint8_t* const streams = cursors + cursor_bytes;
    std::uint8_t* const counts = streams + kRunsPerBlock * block.stream_width;
    for (std::size_t stream = 0; stream < block.stream_count; ++stream) {
        Store(cursors + stream * kCursorBytes, kCursorBytes, open_lines_before_[stream]);
    }
    for (std::size_t index = 0; index < kRunsPerBlock; ++index) {
        Store(streams + index * block.stream_width, block.stream_width, open_[index].stream);
        Store(counts + index * block.count_width, block.count_width, open_[index].line_count);
    }

    packed_bytes_ += size;
    sealed_.push_back(std::move(block));

    // The next block begins where this one ended. The stream whose lines are
    // being appended has not been counted yet, which is what is wanted: they
    // are the next block's.
    open_.clear();
    open_first_row_ = row_count_;
    open_lines_before_ = lines_placed_;
}

Timeline::Walk::Walk(const Timeline& timeline) : timeline_(timeline) {}

RunOfRows Timeline::Walk::RunAt(std::uint64_t row) {
    const bool can_go_on = is_somewhere_ && clear_count_ == timeline_.clear_count_ && row >= first_row_;
    if (!can_go_on) LookUp(row);

    // On through the runs to the one that holds the row.
    Run run = timeline_.RunIn(block_, index_);
    for (std::size_t steps = 0; row >= first_row_ + run.line_count; ++steps) {
        if (steps == kRunsPerBlock) {
            LookUp(row);
            run = timeline_.RunIn(block_, index_);
            break;
        }

        GoToTheNextRun(run);
        run = timeline_.RunIn(block_, index_);
    }

    // A stream first seen here had no lines before.
    if (run.stream >= lines_before_.size()) lines_before_.resize(std::size_t{run.stream} + 1, 0);

    RunOfRows rows;
    rows.first_row = first_row_;
    rows.row_count = run.line_count;
    rows.first.stream = run.stream;
    rows.first.line = lines_before_[run.stream];
    return rows;
}

std::size_t Timeline::Walk::MemoryBytes() const { return lines_before_.capacity() * kCursorBytes; }

void Timeline::Walk::LookUp(std::uint64_t row) {
    const StoredRun found = timeline_.Find(row);

    is_somewhere_ = true;
    clear_count_ = timeline_.clear_count_;
    block_ = found.block;
    index_ = found.index;
    first_row_ = found.first_row;

    // The lines of every stream before the run: the ones before its block,
    // and the ones of the block's runs before it.
    lines_before_.assign(timeline_.lines_placed_.size(), 0);
    for (std::size_t stream = 0; stream < lines_before_.size(); ++stream) {
        lines_before_[stream] = timeline_.LinesBefore(block_, static_cast<std::uint32_t>(stream));
    }
    for (std::size_t index = 0; index < index_; ++index) {
        const Run earlier = timeline_.RunIn(block_, index);
        lines_before_[earlier.stream] += earlier.line_count;
    }
}

void Timeline::Walk::GoToTheNextRun(const Run& run) {
    if (run.stream >= lines_before_.size()) lines_before_.resize(std::size_t{run.stream} + 1, 0);

    lines_before_[run.stream] += run.line_count;
    first_row_ += run.line_count;

    // A block that has a run after its last one is full and sealed, whether
    // or not it was when the walk came to it.
    ++index_;
    if (index_ == kRunsPerBlock) {
        ++block_;
        index_ = 0;
    }
}

}  // namespace taildex::session

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "session/timeline.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>

namespace taildex::session {

void Timeline::Append(std::uint32_t stream, std::uint64_t first_line, std::uint64_t line_count) {
    if (line_count == 0) return;

    // More of the lines the last run ends with are the same run, longer.
    const bool carries_on = !runs_.empty() && runs_.back().stream == stream &&
                            runs_.back().first_line + runs_.back().line_count == first_line;
    if (carries_on) {
        runs_.back().line_count += line_count;
    } else {
        Run run;
        run.first_row = row_count_;
        run.first_line = first_line;
        run.line_count = line_count;
        run.stream = stream;
        runs_.push_back(run);
    }

    row_count_ += line_count;
}

std::uint64_t Timeline::RowCount() const { return row_count_; }

Place Timeline::At(std::uint64_t row) const {
    const Run& run = RunHolding(row);

    Place place;
    place.stream = run.stream;
    place.line = run.first_line + (row - run.first_row);
    return place;
}

RunOfRows Timeline::RunAt(std::uint64_t row) const {
    const Run& run = RunHolding(row);

    RunOfRows rows;
    rows.first_row = run.first_row;
    rows.row_count = run.line_count;
    rows.first.stream = run.stream;
    rows.first.line = run.first_line;
    return rows;
}

void Timeline::Clear() {
    runs_.clear();
    row_count_ = 0;
}

std::size_t Timeline::MemoryBytes() const { return runs_.capacity() * sizeof(Run); }

const Timeline::Run& Timeline::RunHolding(std::uint64_t row) const {
    // The last run that begins at or before the row.
    const auto after = std::upper_bound(
        runs_.begin(),
        runs_.end(),
        row,
        [](std::uint64_t wanted, const Run& run) { return wanted < run.first_row; });
    return *(after - 1);
}

}  // namespace taildex::session

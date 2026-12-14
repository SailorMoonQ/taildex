// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// timeline.h - which line of which stream each row of a view is.
//
// A view's rows are lines of its streams, put in one order. The timeline is
// that order and nothing else: for a row number, the stream and the line.
//
// IT ONLY GROWS AT ITS END. Rows are never put in between rows and never
// moved, so a row number names the same line for as long as the timeline is
// not cleared, and what has changed since somebody last looked is how much
// longer it is.
//
// It is kept as RUNS, a count of consecutive lines of one stream, so the rows
// of a stream that nothing interleaves with cost nothing: a view of one stream
// is one run however long the stream grows.
//
#include <cstddef>
#include <cstdint>
#include <vector>

namespace taildex::session {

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
    // `line_count` more rows at the end: the lines of `stream` from
    // `first_line` on.
    void Append(std::uint32_t stream, std::uint64_t first_line, std::uint64_t line_count);

    [[nodiscard]] std::uint64_t RowCount() const;

    // Where `row` is; it must be below RowCount().
    [[nodiscard]] Place At(std::uint64_t row) const;

    // The run `row` is in; it must be below RowCount().
    [[nodiscard]] RunOfRows RunAt(std::uint64_t row) const;

    void Clear();

    // The bytes this holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    struct Run {
        std::uint64_t first_row = 0;
        std::uint64_t first_line = 0;
        std::uint64_t line_count = 0;
        std::uint32_t stream = 0;
    };

    [[nodiscard]] const Run& RunHolding(std::uint64_t row) const;

    std::vector<Run> runs_;
    std::uint64_t row_count_ = 0;
};

}  // namespace taildex::session

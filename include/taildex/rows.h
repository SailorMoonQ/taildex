// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// rows.h - what a view of a log is, as plain data.
//
// A view is rows: lines of one or more streams, in one order. Everything
// here is data that says something about a view. It is what a Session and a
// View hand out (session.h, view.h), and what passes between the two ends of
// an exchange (exchange.h), so it is all that whoever only looks at a view
// from somewhere else has to know.
//
// A VIEW ONLY CHANGES AT ITS ENDS. Rows arrive at the end and are never put
// between rows or moved, so within a GENERATION a row number names the same
// line for good. Everything that could change a view in the middle starts a
// new generation instead: the view empties and fills again from the start.
//
// So where a view stands is three numbers, ViewState, and what has changed
// since somebody last looked is the difference between two of them:
//
//   another generation      forget every row; the view starts again
//   a larger end_row        the rows in between were added at the end
//   a larger first_row      the rows before it are gone (nothing removes
//                           rows yet; the number is here so that nothing
//                           has to change when something does)
//
// Whoever is given rows is told which generation they are of, so an answer
// that arrives late is known for what it is. Whether a list sticks to its
// last row as rows arrive is the business of whoever draws it.
//
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "taildex/format.h"
#include "taildex/source.h"

namespace taildex {

// Which stream of a session: the first one added is 0, the next 1.
using StreamId = std::uint32_t;

// Where a view stands; see the top of this file.
struct ViewState {
    std::uint64_t generation = 0;
    std::uint64_t first_row = 0;
    std::uint64_t end_row = 0;
    // Everything the streams held when they were last looked at is in the view.
    bool caught_up = false;
};

struct Row {
    std::uint64_t row = 0;
    // Which line of which stream it is.
    StreamId stream = 0;
    std::uint64_t line = 0;
    // It is the first row of its record; otherwise it carries one on.
    bool starts_record = false;
    // Its line was cut and the next row carries straight on from it.
    bool cut = false;
    // How severe its record is.
    Level level = Level::kNone;
    // Its line, with escape sequences removed and well-formed UTF-8.
    std::string text;
    // What its stream's format reads off the text when the row begins a
    // record: when, from whom, and where in `text` the message begins.
    std::optional<std::int64_t> time_nanos;
    std::string name;
    std::size_t message_offset = 0;
    // Why, when the text could not be read; the rest is still what is known
    // of the row.
    std::string error;
};

struct RowsRead {
    // The view as it was when the rows were read.
    ViewState state;
    // The generation asked for is not the view's any more. No rows: their
    // numbers would mean other lines.
    bool stale = false;
    std::vector<Row> rows;
};

// The rows of one record.
struct RecordRows {
    std::uint64_t first_row = 0;
    std::uint64_t row_count = 0;
};

// A line of a stream, by their numbers: what a row is whatever view it is in,
// and whatever generation the view is at.
struct LineOfStream {
    StreamId stream = 0;
    std::uint64_t line = 0;
};

inline bool operator==(const LineOfStream& a, const LineOfStream& b) { return a.stream == b.stream && a.line == b.line; }

// Where a line of a stream is in a view.
struct RowOfLine {
    // The row the line is, when it is in the view. When it is not (a filter
    // leaves its record out), the first row that comes after where it would
    // be, which is the view's end when none does. So whoever was looking at
    // the line, and now looks at a view without it, has the nearest place to
    // look at instead.
    std::uint64_t row = 0;
    bool is_in_view = false;
};

// How many records are in a session's view. A record is counted when its
// first line becomes a row, whatever any filter makes of it.
struct Counts {
    // Which view state the counts are of.
    std::uint64_t generation = 0;
    std::uint64_t end_row = 0;
    // By Level, and by stream.
    std::array<std::uint64_t, kLevelCount> by_level = {};
    std::vector<std::uint64_t> by_stream;
};

struct StreamState {
    StreamId id = 0;
    std::string name;
    // What its source was when it was last looked at, and why when unreadable.
    SourceCondition condition = SourceCondition::kAbsent;
    std::string error;
    std::uint64_t line_count = 0;
    bool caught_up = false;
};

// How Filter::stream_names is read. The numbers are fixed: a filter crosses a
// wire (exchange.h).
enum class StreamNames {
    // The streams of these names are left out, and every other is shown.
    kLeftOut = 0,
    // Only the streams of these names are shown. With no name, none is.
    kOnly = 1,
};

// Which records a view shows. It is applied to a record as a whole: every
// row of the record is in the view or none is. The conditions must all hold;
// view.h says exactly how each is decided.
struct Filter {
    // Which levels are let through, by Level. All, unless told.
    std::array<bool, kLevelCount> levels = {true, true, true, true, true, true, true};
    // The streams left out, by number. A stream added later is let through.
    std::vector<StreamId> streams_left_out;
    // Streams chosen by name, the way `names_are` says. A name is every
    // stream that has it, one added later included: whoever shows "these and
    // no others" need not hear of a stream before it can be left out, and a
    // writer that starts again under its name is shown where its name is.
    StreamNames names_are = StreamNames::kLeftOut;
    std::vector<std::string> stream_names;
    // The words that must all be in a record's text. None lets every record
    // through; an empty word is in every text.
    std::vector<std::string> words;
    // The caller's own rule, by the name it was given to the session under
    // (matcher.h), and the argument for it. No name is no such rule.
    std::string matcher;
    std::string matcher_argument;
};

// Why a filter cannot be applied. The numbers are fixed: a fault crosses a
// wire inside a refusal (exchange.h).
enum class FilterFault {
    // The session has no matcher of that name.
    kUnknownMatcher = 0,
    // The matcher does not take that argument.
    kBadMatcherArgument = 1,
    // The matcher threw while it was shown a record. It is not asked again.
    kMatcherFailed = 2,
};

struct FilterProblem {
    FilterFault fault = FilterFault::kUnknownMatcher;
    // What the matcher's maker said of the argument, when it said anything.
    std::string detail;
};

// What Filter::levels is for "this level and worse": `lowest` and every more
// severe level let through, the rest left out. Records of no level are below
// every level, so only LevelsFrom(Level::kNone) lets them through.
[[nodiscard]] inline std::array<bool, kLevelCount> LevelsFrom(Level lowest) {
    std::array<bool, kLevelCount> levels = {};
    for (std::size_t level = LevelIndex(lowest); level < kLevelCount; ++level) levels[level] = true;
    return levels;
}

inline bool operator==(const Filter& a, const Filter& b) {
    return a.levels == b.levels && a.streams_left_out == b.streams_left_out && a.names_are == b.names_are &&
           a.stream_names == b.stream_names && a.words == b.words && a.matcher == b.matcher &&
           a.matcher_argument == b.matcher_argument;
}

inline bool operator!=(const Filter& a, const Filter& b) { return !(a == b); }

}  // namespace taildex

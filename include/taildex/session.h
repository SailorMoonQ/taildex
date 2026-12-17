// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// session.h - log streams, and one view of their rows.
//
// A session is given streams and is driven: Poll() reads what is new in them,
// within a budget, and returns. Between polls it answers questions about the
// view by row number. It starts no thread, reads no clock and prints nothing.
//
// THE VIEW ONLY CHANGES AT ITS ENDS, and where it stands is a ViewState: a
// generation and two row numbers (rows.h). Rows are added at the end; a
// stream found to be another stream than the one that was read (cut shorter,
// replaced, deleted) starts a new generation.
//
// Nothing is kept for whoever is looking. Any number of them can look at one
// view, each at its own pace, in this process or across a wire, and one that
// goes away leaves nothing behind.
//
// For that reason a session cannot know that nobody is looking any more.
// Dropping one that is idle, which is what bounds what it holds, is for
// whoever made it. And somebody may go on looking across that: they meet the
// next session with row numbers of the last one in hand. A generation tells
// the two apart only if no two sessions they can meet start at the same one,
// so a session is told where to start (SessionOptions::first_generation); a
// counter its maker keeps, or the time it was made, will do. A session and
// the Views that stand on it (view.h) take their generations from one count,
// and LastGeneration() says how far it got: a session that takes another's
// place starts above that.
//
// SEVERAL STREAMS IN ONE VIEW are put in order of time, a record at a time: a
// record and the lines under it stay together, and a record goes before
// another when its time is earlier, or the same and its stream was added
// first. A stream keeps its own order whatever its times say. A record that
// gave no time goes with the record before it in its stream, so a stream that
// never writes a time comes before the ones that do.
//
// That is the order of what was there to be read. Whatever is on disk when a
// session starts comes out in that order however the reading is cut into
// polls: a row is placed only once every stream has been read far enough to
// know nothing of it belongs earlier. Once the streams are read up and still
// growing, rows are placed as they come, and a line that turns up late (a
// stream read after the others, the last lines of a record written a moment
// after its first) goes at the end. The view only changes at its ends.
//
// So a stream that is far behind holds the others back: their rows wait until
// it has been read up to their time. A poll spends its budget on the stream
// the order is waiting for, a slice at a time, so no more than a slice of any
// stream is ever read ahead of the view.
//
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "taildex/format.h"
#include "taildex/matcher.h"
#include "taildex/rows.h"
#include "taildex/source.h"

namespace taildex {

struct StreamOptions {
    // What reads the stream's lines into records. With none, every line is a
    // record by itself and has no level, time or name.
    std::shared_ptr<const Format> format;
    // The longest a line may be before it is cut.
    std::uint32_t max_line_bytes = 32 * 1024;
    // How many lines a record may have.
    std::uint32_t max_record_lines = 256;
};

struct SessionOptions {
    // The generation the view starts at; see the top of this file. Each later
    // generation is one more.
    std::uint64_t first_generation = 1;
};

class View;

class Session {
 public:
    Session();
    explicit Session(const SessionOptions& options);
    ~Session();

    Session(const Session&) = delete;
    Session& operator=(const Session&) = delete;

    // One more stream in the view. A stream added to a view that has rows
    // joins at its end: what it holds is placed as it is read.
    StreamId AddStream(std::string name, std::unique_ptr<Source> source, StreamOptions options);

    // A rule of the caller's own for filters to name (matcher.h). Given
    // before the views that use it: a view takes its matcher when it is made
    // and when its filter is set. A name given again replaces the maker for
    // views made or filtered afterwards, and given with an empty maker is
    // taken away. One given under the empty name is never asked: in a filter
    // that name means none.
    void AddMatcher(std::string name, MatcherMaker maker);

    // Why `filter` cannot be applied here, if it cannot: it names a matcher
    // this session was not given, or an argument that matcher does not take.
    [[nodiscard]] std::optional<FilterProblem> ProblemWith(const Filter& filter) const;

    // Look at every stream and read up to `budget_bytes` of what is new.
    ViewState Poll(std::size_t budget_bytes);

    [[nodiscard]] ViewState State() const;

    // Polling again now would read nothing: as of the last poll every stream
    // was read up, could not be read, or gave nothing when it was read. That
    // is not the same as having caught up: a stream that cannot be read has
    // not been.
    [[nodiscard]] bool HasNothingToRead() const;

    // Up to `max_rows` rows of generation `generation` from `first_row` on;
    // fewer when the view ends first.
    [[nodiscard]] RowsRead ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows);

    // The record `row` is in. Nothing when `generation` is not the view's or
    // the view has no such row.
    [[nodiscard]] std::optional<RecordRows> RecordOf(std::uint64_t generation, std::uint64_t row) const;

    // The row a line of a stream is. Nothing when `generation` is not the
    // view's, there is no such stream, or the line is not a row yet.
    [[nodiscard]] std::optional<RowOfLine> RowOf(std::uint64_t generation, const LineOfStream& line) const;

    [[nodiscard]] std::vector<StreamState> Streams() const;

    [[nodiscard]] Counts CountsSoFar() const;

    // The highest generation this session has given out, to its own view or
    // to a View on it. The next session its maker makes should start above it.
    [[nodiscard]] std::uint64_t LastGeneration() const;

    // The bytes the session holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    // A View stands on a session and reads what the session holds.
    friend class View;

    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace taildex

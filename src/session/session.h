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
// THE VIEW ONLY CHANGES AT ITS ENDS. Rows arrive at the end and are never put
// between rows or moved, so within a GENERATION a row number names the same
// line for good. Everything that could change a view in the middle starts a
// new generation instead: the view empties and fills again from the start.
// Today that is one thing, a stream found to be another stream than the one
// that was read (cut shorter, replaced, deleted).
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
// Nothing is kept for whoever is looking. Any number of them can look at one
// view, each at its own pace, in this process or across a wire, and one that
// goes away leaves nothing behind. An answer says which generation it is of,
// so one that arrives late is known for what it is. Whether a list sticks to
// its last row as rows arrive is the business of whoever draws it.
//
// For the same reason a session cannot know that nobody is looking any more.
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
#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "format/format.h"
#include "index/line_index.h"
#include "session/timeline.h"
#include "taildex/source.h"

namespace taildex::session {

using StreamId = std::uint32_t;

struct StreamOptions {
    // What reads the stream's lines into records. With none, every line is a
    // record by itself and has no level, time or name.
    std::shared_ptr<const format::Format> format;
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

inline constexpr std::size_t kLevelCount = 7;

// How many records are in the session's view. A record is counted when its
// first line becomes a row, whatever any filter makes of it.
struct Counts {
    // Which view state the counts are of.
    std::uint64_t generation = 0;
    std::uint64_t end_row = 0;
    // By format::Level, and by stream.
    std::array<std::uint64_t, kLevelCount> by_level = {};
    std::vector<std::uint64_t> by_stream;
};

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
    format::Level level = format::Level::kNone;
    // Its line, with escape sequences removed and well-formed.
    std::string text;
    // What its stream's format reads off the text when the row begins a
    // record: when, from whom, and where in `text` the message begins.
    std::optional<std::int64_t> time_nanos;
    std::string name;
    std::size_t message_offset = 0;
    // Why, when the text could not be read; the rest is still what the
    // index knows of the row.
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

struct StreamState {
    StreamId id = 0;
    std::string name;
    // What its source was when it was last looked at, and why when unreadable.
    SourceCondition condition = SourceCondition::kAbsent;
    std::string error;
    std::uint64_t line_count = 0;
    bool caught_up = false;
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

    [[nodiscard]] std::vector<StreamState> Streams() const;

    [[nodiscard]] Counts CountsSoFar() const;

    // The highest generation this session has given out, to its own view or
    // to a View on it. The next session its maker makes should start above it.
    [[nodiscard]] std::uint64_t LastGeneration() const;

    // The bytes the session holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    // A View stands on a session and reads it through the few things below.
    friend class View;

    struct Stream;

    // A generation no session view and no View of this session has had.
    [[nodiscard]] std::uint64_t TakeGeneration();
    [[nodiscard]] const Timeline& Rows() const;
    [[nodiscard]] const index::LineIndex& IndexOf(StreamId stream) const;
    [[nodiscard]] Source& SourceOf(StreamId stream);

    void StartNewGeneration();
    [[nodiscard]] Row ReadRow(std::uint64_t row);
    // Look at `stream` and read up to `budget_bytes` of it. True when it was
    // found to be another stream, and the generation was started over.
    bool ReadStream(Stream& stream, std::size_t budget_bytes);
    // The stream to read next, or nothing when none needs reading.
    [[nodiscard]] Stream* NextToRead();
    // Place every row whose place is known.
    void PlaceRows();

    std::vector<std::unique_ptr<Stream>> streams_;
    Timeline timeline_;
    std::uint64_t generation_ = 1;
    // The last generation given out, to the session's view or to a View.
    std::uint64_t last_generation_ = 1;
    Counts counts_;
};

}  // namespace taildex::session

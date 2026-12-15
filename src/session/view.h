// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// view.h - some of a session's rows, chosen by a filter.
//
// WHAT IT IS. A session shows every row of its streams. A View shows the ones
// a Filter chooses, in the same order. Several views can be made on one
// session; the session does no extra work for them and is not changed by
// them.
//
// WHOSE IT IS. A view remembers which rows it chose, so unlike a session it
// holds something on behalf of one user. Whoever constructs it owns it and
// destroys it when it is no longer needed. It refers to its session and must
// be destroyed first.
//
// HOW IT WORKS. Advance() examines rows the session has placed, in order, up
// to a budget, and returns. Until it has examined them all the view is
// incomplete but usable. The budget is separate from the one given to
// Session::Poll().
//
// HOW IT CHANGES. Rows are only added at the end. The view reports a
// ViewState exactly as a session does. SetFilter(), and the session starting
// a new generation, each give the view a new generation and empty it.
// Generation numbers are drawn from the session, which never repeats one.
//
// WHAT A FILTER DOES. It is applied to a record as a whole: either every row
// of the record is in the view or none is. The three conditions must all
// hold.
//
//   levels             Filter::levels[level of the record] is true.
//   streams_left_out   The record's stream is not in the list. Streams not in
//                      the list are shown, including ones added afterwards.
//   words              Each entry occurs in the text of at least one row of
//                      the record. Text means what ReadRows() returns. An
//                      entry is matched literally; the comparison ignores
//                      the case of the letters A to Z and of no others.
//
// THE RECORD AT THE END. The session may still add rows to its last record.
// A view cannot remove or insert rows, so:
//
//   - if that record already satisfies the filter, its rows are in the view
//     and later rows of it are added;
//   - if it does not, the view does not decide yet. It decides when the
//     record can no longer grow, or when a new row makes it satisfy the
//     filter, in which case all its rows are added together.
//
// Rows of a record that the session placed away from the rest of it (see
// session.h) are treated as a separate record by the filter.
//
#include <array>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "format/format.h"
#include "index/line_index.h"
#include "session/session.h"
#include "session/timeline.h"

namespace taildex::session {

struct Filter {
    // Which levels are let through, by format::Level. All, unless told.
    std::array<bool, kLevelCount> levels = {true, true, true, true, true, true, true};
    // The streams left out. A stream added later is let through.
    std::vector<StreamId> streams_left_out;
    // The words that must all be in a record's text. None lets every record
    // through; an empty word is in every text.
    std::vector<std::string> words;
};

inline bool operator==(const Filter& a, const Filter& b) {
    return a.levels == b.levels && a.streams_left_out == b.streams_left_out && a.words == b.words;
}

inline bool operator!=(const Filter& a, const Filter& b) { return !(a == b); }

class View {
 public:
    // `session` is borrowed and must outlive the view.
    View(Session& session, Filter filter);

    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // Look at rows the session has placed, spending up to `budget`: one for
    // each row looked at and one for each byte of text read. A record is
    // looked at whole, so a call may spend one record more than its budget.
    ViewState Advance(std::size_t budget);

    // Another filter: a new generation, filled again from the front.
    void SetFilter(Filter filter);

    [[nodiscard]] ViewState State() const;

    // Advancing again now would look at nothing: every row the session has
    // placed was looked at, bar a last record that waits for more of itself.
    [[nodiscard]] bool HasLookedAtAll() const;

    // As Session::ReadRows, of this view's rows. Row::row is the number in
    // this view.
    [[nodiscard]] RowsRead ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows);

    // As Session::RecordOf, of this view's rows.
    [[nodiscard]] std::optional<RecordRows> RecordOf(std::uint64_t generation, std::uint64_t row) const;

    // The bytes the view holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    // The record at the end of the session's view that does not pass yet and
    // may still grow: how much of it has been read for the words, and which
    // of them were found.
    struct Undecided {
        std::uint64_t first_row = 0;
        std::uint64_t rows_read = 0;
        std::vector<bool> words_found;
    };

    // What looking at one record did.
    struct Looked {
        // What it cost of the budget.
        std::size_t cost = 0;
        // The record does not pass and may still grow; nothing more can be
        // looked at until it does or another record follows it.
        bool waits = false;
    };

    void StartOver();
    [[nodiscard]] bool LetsThrough(StreamId stream, format::Level level) const;
    // Which words are found, and what finding out cost.
    struct WordsRead {
        std::vector<bool> found;
        std::size_t bytes_read = 0;
    };

    // What the index says of line `line` of `stream`.
    [[nodiscard]] index::LineSpan LineAt(StreamId stream, std::uint64_t line);
    // Reads lines of `stream` for the words not yet in `found_before`,
    // stopping once all are found.
    [[nodiscard]] WordsRead ReadForWords(
        StreamId stream,
        std::uint64_t first_line,
        std::uint64_t end_line,
        std::vector<bool> found_before);
    // Looks at the record that begins at looked_at_.
    [[nodiscard]] Looked LookAtNext();

    Session& session_;
    Filter filter_;
    // The words in lower case, as they are compared.
    std::vector<std::string> words_;

    std::uint64_t generation_ = 0;
    // The session's generation the rows are of.
    std::uint64_t session_generation_ = 0;

    // Which of the session's rows pass. A timeline of two streams: the rows
    // left out and the rows let through, in the session's order.
    Timeline rows_;
    // How many of the session's rows are in rows_.
    std::uint64_t looked_at_ = 0;
    // The record that ends at looked_at_ passed and may still grow.
    bool last_passed_and_open_ = false;
    Undecided undecided_;

    // Lines of one stream's index, kept while they are gone through in order.
    std::vector<index::LineSpan> lines_;
    StreamId lines_stream_ = 0;
    std::uint64_t lines_first_ = 0;
};

}  // namespace taildex::session

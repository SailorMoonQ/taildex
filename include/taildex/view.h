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
// WHAT A FILTER DOES. A Filter (rows.h) is applied to a record as a whole:
// either every row of the record is in the view or none is. The
// conditions must all hold.
//
//   levels             Filter::levels[level of the record] is true.
//   streams_left_out   The record's stream is not in the list. Streams not in
//                      the list are shown, including ones added afterwards.
//   stream_names       The name of the record's stream is not among them
//                      (StreamNames::kLeftOut), or is (kOnly). Decided of a
//                      stream when its first record is looked at, so one
//                      added afterwards is shown or not by its name.
//   words              Each entry occurs in the text of at least one row of
//                      the record. Text means what ReadRows() returns. An
//                      entry is matched literally; the comparison ignores
//                      the case of the letters A to Z and of no others.
//   matcher            The caller's own rule, when the filter names one
//                      (matcher.h), lets the record through. It is shown the
//                      record's rows one at a time, as text.
//
// A filter that names a matcher the session was not given, or an argument
// its matcher does not take, cannot be applied: the view shows nothing, and
// Problem() says why.
//
// THE RECORD AT THE END. The session may still add rows to its last record.
// A view cannot remove or insert rows, so:
//
//   - if that record already satisfies the filter, its rows are in the view
//     and later rows of it are added;
//   - if it does not, the view does not decide yet. It decides when the
//     record can no longer grow, or when a new row makes it satisfy the
//     filter, in which case all its rows are added together. A matcher that
//     decides of a record as a whole is asked only then.
//
// Rows of a record that the session placed away from the rest of it (see
// session.h) are treated as a separate record by the filter.
//
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>

#include "taildex/rows.h"

namespace taildex {

class Session;

class View {
 public:
    // `session` is borrowed and must outlive the view.
    View(Session& session, Filter filter);

    ~View();

    View(const View&) = delete;
    View& operator=(const View&) = delete;

    // Look at rows the session has placed, spending up to `budget`: one for
    // each row looked at and one for each byte of text read. A record is
    // looked at whole, so a call may spend one record more than its budget.
    ViewState Advance(std::size_t budget);

    // Another filter: a new generation, filled again from the front.
    //
    // When the filter lets through nothing the one before did not (fewer
    // levels, more streams left out, fewer names shown or more left out, more
    // words or longer ones, a matcher where there was none), the rows that one left out are not looked at
    // again, as far as it had looked. So a word typed a letter at a time is
    // each time filled from what the letter before left, which is soon
    // little. The view is the one a view made new with the filter would be.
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

    // Where a line of a stream is among this view's rows: its row, or when
    // the filter leaves it out the first row after where it would be
    // (rows.h). Nothing when `generation` is not the view's, when the session
    // has not made the line a row, and when the view has not looked as far as
    // the line yet: whoever asks while a view fills asks again. It costs a
    // look-up in what the view already keeps of its rows and no more memory.
    [[nodiscard]] std::optional<RowOfLine> RowOf(std::uint64_t generation, const LineOfStream& line) const;

    // The bytes the view holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

    // Why the filter cannot be applied, when it cannot: it names a matcher
    // the session was not given, or an argument that matcher does not take.
    // The view then shows nothing. Session::ProblemWith() says the same of a
    // filter before a view is made for it.
    [[nodiscard]] std::optional<FilterProblem> Problem() const;

 private:
    class Impl;
    std::unique_ptr<Impl> impl_;
};

}  // namespace taildex

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// responder.h - the end of an exchange that is beside the session.
//
// WHAT IT IS. A responder stands on a session, holds one View for each asker
// that has asked, and answers Questions about those views (exchange.h). It is
// also what drives them: Drive() polls the session and advances every view.
//
// WHAT IT KEEPS FOR AN ASKER. A view, which remembers the rows the asker's
// filter chose. Nothing else: not what the asker has seen, not what it asked
// for last. A question says everything it wants.
//
// WHEN A VIEW GOES. When its asker says Leave, or when the responder's maker
// drops it. An asker can vanish without a word, and a responder reads no
// clock, so it cannot tell a vanished asker from a quiet one. It counts
// instead: Views() says, for each view, how many Drive() calls have gone by
// since a question last arrived about it, and Drop() removes one. How many
// calls are too many is for the maker, who knows how often it drives and how
// often an asker should be heard from. A view dropped while its asker lives
// is made again by the asker's next question.
//
// WHAT ONE DRIVE COSTS. The session reads up to DriveBudget::poll_bytes, and
// then each view is advanced by up to DriveBudget::view_units of its own.
// The views do not share a budget, so one that is searching a whole log for a
// word takes nothing from another. The most a drive can do is bounded by the
// number of views, and that by ResponderOptions::max_views.
//
// WHAT ONE QUESTION CAN COST. A question comes from outside and may ask for
// anything. An answer carries at most max_rows_per_answer rows and stops
// adding rows once their text passes max_text_bytes_per_answer; a filter
// larger than the limits below is refused, and so is a new asker when
// max_views views are held.
//
// A FILTER THAT CANNOT BE APPLIED is refused before a view is made for it
// or given it: one that names a matcher the session was not given, or an
// argument that matcher does not take (matcher.h). The matcher's maker is
// run to find out, each time such a filter arrives.
//
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <vector>

#include "taildex/exchange.h"
#include "taildex/rows.h"

namespace taildex {

class Session;
class View;

struct ResponderOptions {
    std::size_t max_views = 64;

    std::size_t max_rows_per_answer = 512;
    // An answer always carries the first row it was asked for, however long.
    std::size_t max_text_bytes_per_answer = 1024 * 1024;

    std::size_t max_filter_words = 32;
    std::size_t max_filter_word_bytes = 1024;
    std::size_t max_filter_streams = 4096;
    std::size_t max_filter_stream_names = 4096;
    std::size_t max_filter_stream_name_bytes = 1024;
    std::size_t max_matcher_name_bytes = 64;
    std::size_t max_matcher_argument_bytes = 4096;

    // The most a refusal says of why, in bytes: what a matcher's maker says
    // of an argument is the caller's and may be any length.
    std::size_t max_refusal_detail_bytes = 1024;
};

struct DriveBudget {
    // What the session may read from its streams.
    std::size_t poll_bytes = 0;
    // What each view may spend; see View::Advance.
    std::size_t view_units = 0;
};

// A view the responder holds for an asker.
struct ViewHeld {
    AskerId asker = 0;
    // How many Drive() calls there have been since a question about it.
    std::uint64_t drives_since_asked = 0;
    std::size_t memory_bytes = 0;
};

class Responder {
 public:
    // `session` is borrowed and must outlive the responder.
    explicit Responder(Session& session);
    Responder(Session& session, const ResponderOptions& options);
    ~Responder();

    Responder(const Responder&) = delete;
    Responder& operator=(const Responder&) = delete;

    // Other limits, from the next question on. Nothing held is dropped by
    // it:
    //
    //   fewer views than are held   every view held stays and goes on being
    //                               answered; no new asker gets one until
    //                               fewer are held than may be.
    //   a smaller filter than a     that asker is refused from then on, since
    //   view held has               every question repeats its filter, and
    //                               its mirror empties. Its view stays,
    //                               counts as quiet, and goes when the maker
    //                               drops it.
    //   smaller answers             the next answer is that small.
    void SetOptions(const ResponderOptions& options);
    [[nodiscard]] const ResponderOptions& Options() const;

    [[nodiscard]] Answer Reply(const Question& question);

    // Polls the session and advances every view. Where the session's own
    // view stands afterwards.
    ViewState Drive(const DriveBudget& budget);

    // Driving again now would do nothing: the session has nothing to read
    // and every view has looked at all of its rows. Not the same as having
    // caught up; see Session::HasNothingToRead.
    [[nodiscard]] bool HasNothingToDo() const;

    [[nodiscard]] std::vector<ViewHeld> Views() const;

    // Drops the view held for `asker`, if there is one.
    void Drop(AskerId asker);

 private:
    struct Held;

    [[nodiscard]] Answer ReplyTo(const Look& look);
    [[nodiscard]] Answer ReplyTo(const Leave& leave);
    // The filter `look` carries is to be applied to the view held.
    [[nodiscard]] static bool IsAnotherFilter(const Look& look, const Held& held);
    [[nodiscard]] bool FilterIsTooLarge(const Filter& filter) const;
    // The refusal of `filter`, when the session cannot apply it.
    [[nodiscard]] std::optional<Answer> RefusalOf(const Filter& filter) const;
    [[nodiscard]] Answer RefusalFor(const FilterProblem& problem) const;
    [[nodiscard]] Held* Find(AskerId asker);
    // The rows of `view` that `look` asks for, as many as an answer takes.
    [[nodiscard]] std::vector<Row> RowsFor(View& view, const ViewState& state, const Look& look) const;

    Session& session_;
    ResponderOptions options_;
    std::vector<std::unique_ptr<Held>> views_;
};

}  // namespace taildex

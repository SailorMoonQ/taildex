// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/responder.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "taildex/exchange.h"
#include "taildex/rows.h"
#include "taildex/session.h"
#include "taildex/view.h"
#include "text/clean.h"

namespace taildex {
namespace {

// How many rows are read from a view at a time while an answer is filled.
constexpr std::size_t kRowsAtATime = 32;

// At most `max_bytes` of `text`, which is well-formed UTF-8, ending on a
// whole character.
std::string CutBetweenCharacters(std::string text, std::size_t max_bytes) {
    if (text.size() <= max_bytes) return text;

    text.resize(max_bytes);
    if (text::MissingAtEnd(text) == 0) return text;

    // The bytes of the character the cut fell in: the ones that carry it
    // on, then the one that began it.
    while (!text.empty() && (static_cast<unsigned char>(text.back()) & 0xC0) == 0x80) text.pop_back();
    if (!text.empty()) text.pop_back();
    return text;
}

Answer Refuse(Refusal why) {
    Answer answer;
    answer.what = Refused{why, {}};
    return answer;
}

// The rows at the end of a view that stands at `state` that `look` asks for:
// the last so many, or all when it has fewer, and of those the ones the
// asker does not say it holds.
RowRange RowsAtEnd(const ViewState& state, const Look& look) {
    const std::uint64_t at_end = std::min(look.rows_at_end, state.end_row - state.first_row);
    const std::uint64_t first_at_end = state.end_row - at_end;

    // What the asker holds, it holds of the generation it knows.
    const bool knows_the_generation = look.generation == state.generation;
    const std::uint64_t first_row = knows_the_generation ? std::max(first_at_end, look.rows_at_end_from) : first_at_end;

    // From there to the end, which is where adding rows stops.
    return RowRange{first_row, look.rows_at_end};
}

// The rows of one answer: each row once, and no more of them than an answer
// may carry.
class RowsOfAnswer {
 public:
    RowsOfAnswer(View& view, const ViewState& state, const ResponderOptions& options)
        : view_(view), state_(state), options_(options) {}

    // Adds the rows of `range` that the view has and the answer does not.
    void Add(const RowRange& range) {
        const std::uint64_t first_row = std::max(range.first_row, state_.first_row);
        if (first_row >= state_.end_row) return;

        const bool runs_past_the_end = range.row_count >= state_.end_row - range.first_row;
        const std::uint64_t end_row = runs_past_the_end ? state_.end_row : range.first_row + range.row_count;

        std::uint64_t row = first_row;
        while (row < end_row) {
            const std::size_t wanted = static_cast<std::size_t>(std::min<std::uint64_t>(end_row - row, kRowsAtATime));
            RowsRead read = view_.ReadRows(state_.generation, row, wanted);
            if (read.rows.empty()) return;

            for (Row& read_row : read.rows) {
                if (IsFull()) return;
                if (Has(read_row.row)) continue;

                text_bytes_ += read_row.text.size();
                rows_.push_back(std::move(read_row));
            }
            row += read.rows.size();
        }
    }

    [[nodiscard]] std::vector<Row> Take() { return std::move(rows_); }

 private:
    [[nodiscard]] bool IsFull() const {
        if (rows_.empty()) return false;

        return rows_.size() >= options_.max_rows_per_answer || text_bytes_ >= options_.max_text_bytes_per_answer;
    }

    [[nodiscard]] bool Has(std::uint64_t row) const {
        return std::any_of(rows_.begin(), rows_.end(), [row](const Row& held) { return held.row == row; });
    }

    View& view_;
    const ViewState& state_;
    const ResponderOptions& options_;
    std::vector<Row> rows_;
    std::size_t text_bytes_ = 0;
};

}  // namespace

struct Responder::Held {
    Held(AskerId asker_id, std::uint64_t serial, Session& session, const Filter& view_filter)
        : asker(asker_id), filter_serial(serial), filter(view_filter), view(session, view_filter) {}

    // Another filter for the view, and which of the asker's it is.
    void SetFilter(std::uint64_t serial, const Filter& view_filter) {
        filter_serial = serial;
        filter = view_filter;
        view.SetFilter(view_filter);
    }

    AskerId asker = 0;
    // Which of the asker's filters the view has, and the filter.
    std::uint64_t filter_serial = 0;
    Filter filter;
    View view;
    std::uint64_t drives_since_asked = 0;
};

Responder::Responder(Session& session) : Responder(session, ResponderOptions{}) {}

Responder::Responder(Session& session, const ResponderOptions& options) : session_(session), options_(options) {}

Responder::~Responder() = default;

void Responder::SetOptions(const ResponderOptions& options) { options_ = options; }

const ResponderOptions& Responder::Options() const { return options_; }

Answer Responder::Reply(const Question& question) {
    Answer answer = question.protocol == kProtocol
                        ? std::visit([this](const auto& what) { return ReplyTo(what); }, question.what)
                        : Refuse(Refusal::kUnknownProtocol);
    answer.id = question.id;
    return answer;
}

ViewState Responder::Drive(const DriveBudget& budget) {
    const ViewState state = session_.Poll(budget.poll_bytes);

    for (const std::unique_ptr<Held>& held : views_) {
        held->view.Advance(budget.view_units);
        ++held->drives_since_asked;
    }

    return state;
}

bool Responder::HasNothingToDo() const {
    if (!session_.HasNothingToRead()) return false;

    return std::all_of(views_.begin(), views_.end(), [](const std::unique_ptr<Held>& held) {
        return held->view.HasLookedAtAll();
    });
}

std::vector<ViewHeld> Responder::Views() const {
    std::vector<ViewHeld> views;
    for (const std::unique_ptr<Held>& held : views_) {
        ViewHeld view;
        view.asker = held->asker;
        view.drives_since_asked = held->drives_since_asked;
        view.memory_bytes = held->view.MemoryBytes();
        views.push_back(view);
    }

    return views;
}

void Responder::Drop(AskerId asker) {
    const auto is_askers = [asker](const std::unique_ptr<Held>& held) { return held->asker == asker; };
    views_.erase(std::remove_if(views_.begin(), views_.end(), is_askers), views_.end());
}

Answer Responder::ReplyTo(const Look& look) {
    if (FilterIsTooLarge(look.filter)) return Refuse(Refusal::kFilterTooLarge);

    Held* held = Find(look.asker);
    if (held == nullptr) {
        if (views_.size() >= options_.max_views) return Refuse(Refusal::kTooManyViews);
        if (std::optional<Answer> refusal = RefusalOf(look.filter)) return std::move(*refusal);

        views_.push_back(std::make_unique<Held>(look.asker, look.filter_serial, session_, look.filter));
        held = views_.back().get();

        // The asker may hold rows of a view some other responder made, on a
        // session that gave out the same generations as this one. A view it
        // is given new must not look like the one it holds.
        if (held->view.State().generation == look.generation) held->SetFilter(look.filter_serial, look.filter);
    } else if (IsAnotherFilter(look, *held)) {
        if (std::optional<Answer> refusal = RefusalOf(look.filter)) return std::move(*refusal);

        held->SetFilter(look.filter_serial, look.filter);
    }
    held->drives_since_asked = 0;

    // A view whose matcher threw is empty, and its asker is told why
    // instead of being shown an empty view.
    if (const std::optional<FilterProblem> problem = held->view.Problem()) return RefusalFor(*problem);

    Seen seen;
    seen.asker = look.asker;
    seen.filter_serial = held->filter_serial;
    seen.state = held->view.State();
    seen.rows = RowsFor(held->view, seen.state, look);

    // A row number means something only in the generation it was read in.
    const bool same_generation = look.generation == seen.state.generation;
    if (look.record_of && same_generation) {
        const std::optional<RecordRows> record = held->view.RecordOf(seen.state.generation, *look.record_of);
        if (record) seen.record = RecordFound{*look.record_of, *record};
    }

    // A line is the same line in every generation, so this one is answered
    // whatever generation the asker knew.
    if (look.row_of) {
        const std::optional<RowOfLine> where = held->view.RowOf(seen.state.generation, *look.row_of);
        if (where) seen.line = LineFound{*look.row_of, *where};
    }

    if (look.counts == Wanted::kYes) seen.counts = session_.CountsSoFar();
    if (look.streams == Wanted::kYes) seen.streams = session_.Streams();

    Answer answer;
    answer.what = std::move(seen);
    return answer;
}

Answer Responder::ReplyTo(const Leave& leave) {
    Drop(leave.asker);

    Answer answer;
    answer.what = Left{leave.asker};
    return answer;
}

bool Responder::IsAnotherFilter(const Look& look, const Held& held) {
    if (look.filter_serial != held.filter_serial) return look.filter_serial > held.filter_serial;

    // An asker counts its filters, so the same number is the same filter,
    // unless this is another asker that took the name: one that counts from
    // the start again and has come to the same number.
    return look.filter != held.filter;
}

bool Responder::FilterIsTooLarge(const Filter& filter) const {
    if (filter.words.size() > options_.max_filter_words) return true;
    if (filter.streams_left_out.size() > options_.max_filter_streams) return true;
    if (filter.stream_names.size() > options_.max_filter_stream_names) return true;
    if (filter.matcher.size() > options_.max_matcher_name_bytes) return true;
    if (filter.matcher_argument.size() > options_.max_matcher_argument_bytes) return true;

    const bool has_a_long_name = std::any_of(filter.stream_names.begin(), filter.stream_names.end(), [this](const std::string& name) {
        return name.size() > options_.max_filter_stream_name_bytes;
    });
    if (has_a_long_name) return true;

    return std::any_of(filter.words.begin(), filter.words.end(), [this](const std::string& word) {
        return word.size() > options_.max_filter_word_bytes;
    });
}

std::optional<Answer> Responder::RefusalOf(const Filter& filter) const {
    const std::optional<FilterProblem> problem = session_.ProblemWith(filter);
    if (!problem) return std::nullopt;

    return RefusalFor(*problem);
}

Answer Responder::RefusalFor(const FilterProblem& problem) const {
    Refused refused;
    switch (problem.fault) {
        case FilterFault::kUnknownMatcher:
            refused.why = Refusal::kUnknownMatcher;
            break;
        case FilterFault::kBadMatcherArgument:
            refused.why = Refusal::kBadMatcherArgument;
            break;
        case FilterFault::kMatcherFailed:
            refused.why = Refusal::kMatcherFailed;
            break;
    }

    // What a maker or a matcher said is the caller's text: well-formed
    // whatever it was, and as much of it as a refusal carries, cut between
    // characters.
    std::string detail = text::ToValidUtf8(problem.detail);
    refused.detail = CutBetweenCharacters(std::move(detail), options_.max_refusal_detail_bytes);

    Answer answer;
    answer.what = std::move(refused);
    return answer;
}

Responder::Held* Responder::Find(AskerId asker) {
    for (const std::unique_ptr<Held>& held : views_) {
        if (held->asker == asker) return held.get();
    }

    return nullptr;
}

std::vector<Row> Responder::RowsFor(View& view, const ViewState& state, const Look& look) const {
    RowsOfAnswer rows(view, state, options_);

    // The end first: whoever asked for it is looking at it.
    if (look.rows_at_end > 0) rows.Add(RowsAtEnd(state, look));

    // The numbers of the other rows are of the generation the asker knew. A
    // question lists no more ranges than an answer has rows.
    if (look.generation != state.generation) return rows.Take();

    const std::size_t ranges = std::min(look.rows.size(), options_.max_rows_per_answer);
    for (std::size_t range = 0; range < ranges; ++range) rows.Add(look.rows[range]);

    return rows.Take();
}

}  // namespace taildex

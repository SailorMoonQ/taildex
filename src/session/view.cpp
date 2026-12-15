// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/view.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <exception>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "index/line_index.h"
#include "session/session_impl.h"
#include "session/timeline.h"
#include "taildex/format.h"
#include "taildex/matcher.h"
#include "taildex/rows.h"
#include "taildex/session.h"
#include "taildex/source.h"
#include "text/clean.h"
#include "text/line_text.h"

namespace taildex {
namespace {

// The two streams of a view's timeline.
constexpr std::uint32_t kLeftOut = 0;
constexpr std::uint32_t kLetThrough = 1;

// How many lines of an index are fetched at a time while going through it.
constexpr std::size_t kLinesAtATime = 1024;

// How much text is read at a time when a record is searched for words.
constexpr std::size_t kTextAtATimeBytes = 1024 * 1024;

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string Lowered(std::string_view text) {
    std::string lowered(text);
    std::transform(lowered.begin(), lowered.end(), lowered.begin(), LowerAscii);
    return lowered;
}

// Bytes that are text as they stand: nothing to remove and nothing to replace.
bool IsPlain(std::string_view bytes) {
    return std::all_of(bytes.begin(), bytes.end(), [](char c) {
        return static_cast<unsigned char>(c) < 0x80 && c != text::kEscape;
    });
}

}  // namespace

class View::Impl {
 public:
    Impl(Session::Impl& session, Filter filter);

    // What View does; see taildex/view.h.
    ViewState Advance(std::size_t budget);
    void SetFilter(Filter filter);
    [[nodiscard]] ViewState State() const;
    [[nodiscard]] bool HasLookedAtAll() const;
    [[nodiscard]] RowsRead ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows);
    [[nodiscard]] std::optional<RecordRows> RecordOf(std::uint64_t generation, std::uint64_t row) const;
    [[nodiscard]] std::size_t MemoryBytes() const;
    [[nodiscard]] std::optional<FilterProblem> Problem() const;

 private:
    // What is known of a record from the text of its lines read so far.
    struct TextSeen {
        // Which of the filter's words were found, and how many were not.
        std::vector<bool> words_found;
        std::size_t words_missing = 0;
        // The filter's matcher said the record passes. True when the filter
        // names none.
        bool matcher_passed = true;
    };

    // The record at the end of the session's view that does not pass yet and
    // may still grow: how much of it has been read, and what that showed. The
    // matcher has been shown those lines and still holds what it made of
    // them.
    struct Undecided {
        std::uint64_t first_row = 0;
        std::uint64_t rows_read = 0;
        TextSeen seen;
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
    // The matcher threw: the view empties and says so.
    void FailTheMatcher(std::string detail);
    [[nodiscard]] bool LetsThrough(StreamId stream, Level level) const;
    // What reading some of a record's lines showed, and what it cost.
    struct TextRead {
        TextSeen seen;
        std::size_t bytes_read = 0;
    };

    // What the index says of line `line` of `stream`.
    [[nodiscard]] index::LineSpan LineAt(StreamId stream, std::uint64_t line);
    // Every word is found and the matcher has passed: no more text is needed.
    [[nodiscard]] static bool IsSettled(const TextSeen& seen);
    // `seen` with one more line of the record, its clean text, taken in.
    [[nodiscard]] TextSeen WithLine(std::string_view text, TextSeen seen);
    // Reads lines of `stream` for the words and the matcher, from what
    // `seen_before` already holds, stopping once no more text is needed.
    [[nodiscard]] TextRead ReadText(
        StreamId stream,
        std::uint64_t first_line,
        std::uint64_t end_line,
        TextSeen seen_before);
    // Looks at the record that begins at looked_at_.
    [[nodiscard]] Looked LookAtNext();

    Session::Impl& session_;
    Filter filter_;
    // The words in lower case, as they are compared.
    std::vector<std::string> words_;
    // The matcher the filter names, if it names one, or why there is none.
    std::unique_ptr<Matcher> matcher_;
    std::optional<FilterProblem> problem_;

    std::uint64_t generation_ = 0;
    // The session's generation the rows are of.
    std::uint64_t session_generation_ = 0;

    // Which of the session's rows pass. A timeline of two streams: the rows
    // left out and the rows let through, in the session's order.
    session::Timeline rows_;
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

View::Impl::Impl(Session::Impl& session, Filter filter) : session_(session) { SetFilter(std::move(filter)); }

ViewState View::Impl::Advance(std::size_t budget) {
    if (session_.State().generation != session_generation_) StartOver();

    // A matcher is the caller's code. What it throws does not leave here: a
    // view half way through a record could not be gone on with.
    try {
        std::size_t spent = 0;
        while (spent < budget && looked_at_ < session_.Rows().RowCount()) {
            const Looked looked = LookAtNext();
            spent += looked.cost;
            if (looked.waits) break;
        }
    } catch (const std::exception& thrown) {
        FailTheMatcher(thrown.what());
    } catch (...) {
        FailTheMatcher("the matcher threw");
    }

    return State();
}

void View::Impl::FailTheMatcher(std::string detail) {
    matcher_.reset();
    problem_ = FilterProblem{FilterFault::kMatcherFailed, std::move(detail)};

    // What the view showed was chosen by a matcher that can no longer be
    // asked: it shows nothing, in another generation.
    StartOver();
}

void View::Impl::SetFilter(Filter filter) {
    filter_ = std::move(filter);

    words_.clear();
    for (const std::string& word : filter_.words) words_.push_back(Lowered(word));

    Session::Impl::MatcherFor made = session_.MakeMatcher(filter_);
    matcher_ = std::move(made.matcher);
    problem_ = std::move(made.problem);

    StartOver();
}

ViewState View::Impl::State() const {
    ViewState state;
    state.generation = generation_;
    state.end_row = rows_.LineCount(kLetThrough);
    state.caught_up = session_.State().caught_up && HasLookedAtAll();
    return state;
}

bool View::Impl::HasLookedAtAll() const {
    // A session that started over has rows this view has not begun on.
    if (session_.State().generation != session_generation_) return false;

    // Nothing left to look at: every row is decided, or the only ones that
    // are not are a record that waits for more of itself.
    const std::uint64_t session_rows = session_.Rows().RowCount();
    const bool waits_for_more = undecided_.rows_read > 0 && undecided_.first_row == looked_at_ &&
                                looked_at_ + undecided_.rows_read == session_rows;
    return looked_at_ == session_rows || waits_for_more;
}

RowsRead View::Impl::ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) {
    RowsRead read;
    read.state = State();

    // The rows are numbered in a generation of the session too. When that is
    // gone and the view has not been advanced since, they are rows of
    // nothing.
    if (generation != generation_ || session_.State().generation != session_generation_) {
        read.stale = true;
        return read;
    }

    for (std::uint64_t row = first_row; row < read.state.end_row && read.rows.size() < max_rows; ++row) {
        Row session_row = session_.ReadRow(rows_.RowOf(kLetThrough, row));
        session_row.row = row;
        read.rows.push_back(std::move(session_row));
    }

    return read;
}

std::optional<RecordRows> View::Impl::RecordOf(std::uint64_t generation, std::uint64_t row) const {
    const std::uint64_t end_row = rows_.LineCount(kLetThrough);
    if (generation != generation_ || session_.State().generation != session_generation_ || row >= end_row) {
        return std::nullopt;
    }

    const std::uint64_t session_row = rows_.RowOf(kLetThrough, row);
    const std::optional<RecordRows> in_session = session_.RecordOf(session_generation_, session_row);
    if (!in_session) return std::nullopt;

    // A record passes whole, so its rows are next to each other here as they
    // are in the session; of one that is still growing, as many as the view
    // has taken.
    RecordRows record;
    record.first_row = row - (session_row - in_session->first_row);
    record.row_count = std::min(in_session->row_count, end_row - record.first_row);
    return record;
}

std::optional<FilterProblem> View::Impl::Problem() const { return problem_; }

std::size_t View::Impl::MemoryBytes() const {
    return rows_.MemoryBytes() + lines_.capacity() * sizeof(index::LineSpan);
}

void View::Impl::StartOver() {
    rows_.Clear();
    looked_at_ = 0;
    last_passed_and_open_ = false;
    undecided_ = Undecided{};
    lines_.clear();

    generation_ = session_.TakeGeneration();
    session_generation_ = session_.State().generation;
}

bool View::Impl::LetsThrough(StreamId stream, Level level) const {
    // A filter that cannot be applied shows nothing.
    if (problem_) return false;
    if (!filter_.levels[LevelIndex(level)]) return false;

    return std::find(filter_.streams_left_out.begin(), filter_.streams_left_out.end(), stream) ==
           filter_.streams_left_out.end();
}

index::LineSpan View::Impl::LineAt(StreamId stream, std::uint64_t line) {
    // Lines are gone through in order, so the ones just after the last one
    // asked for are kept. What an index says of a line never changes.
    const bool kept = stream == lines_stream_ && line >= lines_first_ && line - lines_first_ < lines_.size();
    if (!kept) {
        lines_ = session_.IndexOf(stream).Lines(line, kLinesAtATime);
        lines_stream_ = stream;
        lines_first_ = line;
    }

    return lines_[static_cast<std::size_t>(line - lines_first_)];
}

bool View::Impl::IsSettled(const TextSeen& seen) { return seen.matcher_passed && seen.words_missing == 0; }

View::Impl::TextSeen View::Impl::WithLine(std::string_view text, TextSeen seen) {
    if (seen.words_missing > 0) {
        const std::string lowered = Lowered(text);
        for (std::size_t word = 0; word < words_.size(); ++word) {
            if (seen.words_found[word] || lowered.find(words_[word]) == std::string::npos) continue;

            seen.words_found[word] = true;
            --seen.words_missing;
        }
    }

    // Once it has said the record passes, a matcher is shown no more of it.
    if (!seen.matcher_passed) seen.matcher_passed = matcher_->Take(text);

    return seen;
}

View::Impl::TextRead View::Impl::ReadText(
    StreamId stream,
    std::uint64_t first_line,
    std::uint64_t end_line,
    TextSeen seen_before) {
    Source& source = session_.SourceOf(stream);
    const index::LineIndex& index = session_.IndexOf(stream);
    TextRead read;
    read.seen = std::move(seen_before);

    std::uint64_t line = first_line;
    while (line < end_line && !IsSettled(read.seen)) {
        const index::LineSpan first = LineAt(stream, line);

        // A line that was cut, or follows one that was, is read the way a row
        // is: the cut may have fallen inside a character.
        const bool follows_cut = line > 0 && index.Line(line - 1).cut;
        if (first.cut || follows_cut) {
            const text::LineText text = text::ReadLineText(source, index, line);
            read.seen = WithLine(text.text, std::move(read.seen));
            read.bytes_read += first.length;
            ++line;
            continue;
        }

        // Whole lines up to the next cut one, read in one go.
        std::uint64_t batch_end = line + 1;
        std::uint64_t bytes_end = first.offset + first.length;
        while (batch_end < end_line && bytes_end - first.offset < kTextAtATimeBytes) {
            const index::LineSpan next = LineAt(stream, batch_end);
            if (next.cut) break;

            bytes_end = next.offset + next.length;
            ++batch_end;
        }

        const text::BytesRead bytes = text::ReadBytes(source, first.offset, static_cast<std::size_t>(bytes_end - first.offset));
        read.bytes_read += static_cast<std::size_t>(bytes_end - first.offset);
        for (; line < batch_end; ++line) {
            if (IsSettled(read.seen)) continue;

            const index::LineSpan span = LineAt(stream, line);
            const std::uint64_t begin = span.offset - first.offset;
            if (begin + span.length > bytes.bytes.size()) continue;

            // Bytes that are text as they stand are most lines, and are not
            // copied to be cleaned.
            const std::string_view raw = std::string_view(bytes.bytes).substr(static_cast<std::size_t>(begin), span.length);
            if (IsPlain(raw)) {
                read.seen = WithLine(raw, std::move(read.seen));
            } else {
                read.seen = WithLine(text::ToValidUtf8(text::StripEscapes(raw)), std::move(read.seen));
            }
        }
    }

    return read;
}

View::Impl::Looked View::Impl::LookAtNext() {
    const session::Timeline& session_rows = session_.Rows();
    const session::RunOfRows run = session_rows.RunAt(looked_at_);
    const StreamId stream = run.first.stream;
    const std::uint64_t first_line = run.first.line + (looked_at_ - run.first_row);
    const std::uint64_t run_end_line = run.first.line + run.row_count;
    const index::LineSpan first = LineAt(stream, first_line);

    // The record's lines, or what is left of them: up to the next line that
    // begins a record, within the run.
    std::uint64_t end_line = first_line + 1;
    while (end_line < run_end_line && !LineAt(stream, end_line).starts_record) ++end_line;
    const std::uint64_t row_count = end_line - first_line;
    const bool may_grow = looked_at_ + row_count == session_rows.RowCount();

    Looked looked;

    // More of a record that passed.
    const bool carries_on = last_passed_and_open_ && !first.starts_record && looked_at_ > run.first_row;
    if (carries_on) {
        rows_.Append(kLetThrough, row_count);
        looked_at_ += row_count;
        last_passed_and_open_ = may_grow;
        looked.cost = static_cast<std::size_t>(row_count);
        return looked;
    }

    // What was read of the record before, when it waited, is not read again
    // and not paid for again.
    const bool read_before = undecided_.first_row == looked_at_ && undecided_.rows_read > 0;
    const std::uint64_t rows_read = read_before ? undecided_.rows_read : 0;
    looked.cost = static_cast<std::size_t>(row_count - rows_read);

    bool passes = LetsThrough(stream, first.level);
    const bool needs_text = !words_.empty() || matcher_ != nullptr;
    if (passes && needs_text) {
        TextSeen seen;
        if (read_before) {
            seen = std::move(undecided_.seen);
        } else {
            seen.words_found.assign(words_.size(), false);
            seen.words_missing = words_.size();
            seen.matcher_passed = matcher_ == nullptr;
            if (matcher_ != nullptr) matcher_->Begin();
        }

        TextRead read = ReadText(stream, first_line + rows_read, end_line, std::move(seen));
        looked.cost += read.bytes_read;

        // No line made the matcher pass and none is to come: it is asked of
        // the record as a whole.
        if (!read.seen.matcher_passed && !may_grow) read.seen.matcher_passed = matcher_->PassesAtItsEnd();
        passes = IsSettled(read.seen);

        // It does not pass, and a line still to come may make it: it waits.
        if (!passes && may_grow) {
            undecided_.first_row = looked_at_;
            undecided_.rows_read = row_count;
            undecided_.seen = std::move(read.seen);
            looked.waits = true;
            return looked;
        }
    }

    rows_.Append(passes ? kLetThrough : kLeftOut, row_count);
    looked_at_ += row_count;
    last_passed_and_open_ = passes && may_grow;
    undecided_ = Undecided{};
    return looked;
}

View::View(Session& session, Filter filter) : impl_(std::make_unique<Impl>(*session.impl_, std::move(filter))) {}

View::~View() = default;

ViewState View::Advance(std::size_t budget) { return impl_->Advance(budget); }

void View::SetFilter(Filter filter) { impl_->SetFilter(std::move(filter)); }

ViewState View::State() const { return impl_->State(); }

bool View::HasLookedAtAll() const { return impl_->HasLookedAtAll(); }

RowsRead View::ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) {
    return impl_->ReadRows(generation, first_row, max_rows);
}

std::optional<RecordRows> View::RecordOf(std::uint64_t generation, std::uint64_t row) const {
    return impl_->RecordOf(generation, row);
}

std::size_t View::MemoryBytes() const { return impl_->MemoryBytes(); }

std::optional<FilterProblem> View::Problem() const { return impl_->Problem(); }

}  // namespace taildex

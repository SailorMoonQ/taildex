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
#include "text/find.h"
#include "text/line_text.h"

namespace taildex {
namespace {

// The two streams of a view's timeline.
constexpr std::uint32_t kLeftOut = 0;
constexpr std::uint32_t kLetThrough = 1;

// How many lines of an index are fetched at a time while going through it.
constexpr std::size_t kLinesAtATime = 256;

// How much text is read at a time when a record is searched for words.
constexpr std::size_t kTextAtATimeBytes = 1024 * 1024;

// Fewer rows than this are not worth a read of their own to leave out.
constexpr std::uint64_t kFewestRowsLeftOutTogether = 2;

// How many times faster records are left out a stretch at a time than gone
// through one by one, about.
constexpr std::uint64_t kTimesFasterByStretch = 8;

// What text has where bytes were not UTF-8.
constexpr std::string_view kReplacementCharacter = "\xEF\xBF\xBD";

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

std::string Lowered(std::string_view text);

// Every record `filter` lets through, `before` lets through too, whatever
// the records are: no level and no stream more, every word of `before` a
// part of one of its own, and the same matcher or one where there was none.
// What the matcher's name makes is the caller's to have kept the same.
bool Names(const std::vector<std::string>& names, const std::string& name) {
    return std::find(names.begin(), names.end(), name) != names.end();
}

// `filter` shows no stream, by its name, that `before` did not. Streams not
// heard of yet have names nobody can list, so a filter that leaves names out
// is never known to be no wider than one that shows only some.
bool NamesAreNoWider(const Filter& filter, const Filter& before) {
    const auto all_of = [](const std::vector<std::string>& names, const auto& holds) {
        return std::all_of(names.begin(), names.end(), holds);
    };

    const bool was_only = before.names_are == StreamNames::kOnly;
    const bool is_only = filter.names_are == StreamNames::kOnly;

    if (was_only && is_only) {
        return all_of(filter.stream_names, [&before](const std::string& name) { return Names(before.stream_names, name); });
    }
    if (!was_only && !is_only) {
        return all_of(before.stream_names, [&filter](const std::string& name) { return Names(filter.stream_names, name); });
    }
    if (!was_only && is_only) {
        return all_of(filter.stream_names, [&before](const std::string& name) { return !Names(before.stream_names, name); });
    }

    return false;
}

bool IsNoWiderThan(const Filter& filter, const Filter& before) {
    for (std::size_t level = 0; level < filter.levels.size(); ++level) {
        if (filter.levels[level] && !before.levels[level]) return false;
    }

    for (const StreamId left_out : before.streams_left_out) {
        const bool still_left_out =
            std::find(filter.streams_left_out.begin(), filter.streams_left_out.end(), left_out) != filter.streams_left_out.end();
        if (!still_left_out) return false;
    }

    if (!NamesAreNoWider(filter, before)) return false;

    // A record that holds a word in one of its lines holds every part of
    // the word in that line.
    for (const std::string& word_before : before.words) {
        const std::string wanted = Lowered(word_before);
        const bool is_part_of_one = std::any_of(filter.words.begin(), filter.words.end(), [&wanted](const std::string& word) {
            return Lowered(word).find(wanted) != std::string::npos;
        });
        if (!wanted.empty() && !is_part_of_one) return false;
    }

    const bool same_matcher = filter.matcher == before.matcher && filter.matcher_argument == before.matcher_argument;
    return before.matcher.empty() || same_matcher;
}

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
    [[nodiscard]] std::optional<RowOfLine> RowOf(std::uint64_t generation, const LineOfStream& line) const;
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
    // Leaves out, at once, the rows from looked_at_ on that a filter before
    // this one left out, when there are such. Otherwise says whether the
    // rows here that it let through are few among ones it left out.
    struct FromBefore {
        std::optional<Looked> left_out;
        bool few_let_through = false;
    };
    [[nodiscard]] FromBefore TakeFromBefore();
    // Lets go of what a filter before left once the view has looked as far
    // as that filter had.
    void DropWhatIsLookedPast();
    // The matcher threw: the view empties and says so.
    void FailTheMatcher(std::string detail);
    [[nodiscard]] bool LetsThrough(StreamId stream, Level level) const;
    // What the filter makes of a stream, by its number and its name.
    [[nodiscard]] bool ShowsStream(StreamId stream) const;
    // What reading some of a record's lines showed, and what it cost.
    struct TextRead {
        TextSeen seen;
        std::size_t bytes_read = 0;
    };

    // What the index says of line `line` of `stream`.
    [[nodiscard]] index::LineSpan LineAt(StreamId stream, std::uint64_t line);
    // Keeps the lines of `stream` from `line` on, and gives the first.
    [[nodiscard]] index::LineSpan FetchLinesFrom(StreamId stream, std::uint64_t line);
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
    // Looks at the record that begins at looked_at_, or leaves out at once
    // the records ahead that lack a word; `budget_left` is what may still be
    // spent.
    [[nodiscard]] Looked LookAtNext(std::size_t budget_left);
    // Leaves out, together, records from looked_at_ on that lack one of the
    // filter's words, without making their lines into text. Nothing when
    // there is no such stretch to be had here.
    // Whether a stretch may be read for the records at looked_at_, or only
    // one that is kept already be gone on with.
    enum class Stretches { kMayBeRead, kOnlyTheOneKept };
    [[nodiscard]] std::optional<Looked> LeaveOutWhatLacksAWord(
        const session::RunOfRows& run,
        std::uint64_t first_line,
        std::size_t budget_left,
        Stretches stretches);
    void DropStretch(StreamId stream);
    // Reads the stretch of `stream` that begins at `first_line`. False when
    // there is none worth reading, or it has to be gone through a record at
    // a time.
    [[nodiscard]] bool ReadStretch(StreamId stream, std::uint64_t first_line, std::size_t budget_left);

    Session::Impl& session_;
    // Where in the session's rows the view has got to: it goes through them
    // in order, a record at a time.
    session::Timeline::Walk session_runs_;
    Filter filter_;
    // The filter's words and the text its matcher's maker says a record
    // must hold, in lower case, as they are compared.
    std::vector<std::string> words_;
    // Records that lack a word may be left out a stretch at a time.
    bool can_leave_out_together_ = false;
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

    // Whole records of one stream, one after the other, as bytes: where the
    // filter's words are looked for before any line is made into text. They
    // are the stream's lines as its file has them, whatever rows of other
    // streams lie between them in the session: streams whose records
    // alternate are each looked through a stretch at a time all the same.
    struct Stretch {
        std::uint64_t first_line = 0;
        std::uint64_t end_line = 0;
        std::uint64_t first_offset = 0;
        std::string bytes;
        // What reading it cost, until a call has paid for it.
        std::size_t unpaid_bytes = 0;
        // Where the word first found farthest on was found, the last time
        // the words were looked for; npos when one was not found at all. No
        // record that ends before that place holds every word.
        bool has_been_looked_through = false;
        std::size_t farthest_word = 0;
    };

    // What a filter before this one made of the session's rows, as far as it
    // had looked, kept when this filter lets through nothing that one did
    // not: the rows it left out are left out now without being looked at.
    // That is what typing a word is, a letter at a time.
    struct Before {
        Before(session::Timeline rows_before, std::uint64_t end_row)
            : rows(std::move(rows_before)), end(end_row), walk(rows), ahead(rows) {}

        session::Timeline rows;
        std::uint64_t end = 0;
        session::Timeline::Walk walk;
        // Asked about the run after the one `walk` is in.
        session::Timeline::Walk ahead;
    };
    // The latest last, which is the one that left out the most. One is
    // dropped when the view has looked as far as it had; the ones under it
    // had looked further, or are dropped with it.
    std::vector<std::unique_ptr<Before>> before_;
    // What the session's count of matcher changes was when filter_ was set.
    std::uint64_t matcher_changes_seen_ = 0;

    // Lines of one stream's index, kept while they are gone through in order.
    struct LinesKept {
        std::uint64_t first = 0;
        std::vector<index::LineSpan> lines;
    };

    // What is kept of a stream while the view goes through its lines. For
    // each stream its own: streams whose records alternate are gone through
    // a record of each in turn, and what is kept of one in place of
    // another's would be fetched again for every record.
    struct Kept {
        LinesKept lines;
        Stretch stretch;
        // Lines before this one are gone through a record at a time: a
        // stretch that ends here has an escape sequence in it.
        std::uint64_t one_by_one_before = 0;
    };
    [[nodiscard]] Kept& KeptOf(StreamId stream);
    std::vector<Kept> kept_;

    // Whether filter_ shows each stream, as far as that was asked.
    static constexpr char kNotDecided = 0;
    static constexpr char kShown = 1;
    static constexpr char kNotShown = 2;
    mutable std::vector<char> stream_is_shown_;
};

View::Impl::Impl(Session::Impl& session, Filter filter) : session_(session), session_runs_(session.Rows()) { SetFilter(std::move(filter)); }

ViewState View::Impl::Advance(std::size_t budget) {
    if (session_.State().generation != session_generation_) StartOver();

    // A matcher is the caller's code. What it throws does not leave here: a
    // view half way through a record could not be gone on with.
    try {
        std::size_t spent = 0;
        while (spent < budget && looked_at_ < session_.Rows().RowCount()) {
            const Looked looked = LookAtNext(budget - spent);
            spent += looked.cost;
            if (looked.waits) break;
        }
        DropWhatIsLookedPast();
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
    // A filter that lets through nothing the one before did not is filled
    // from what that one let through. Not after a filter that could not be
    // applied: what a view left out after its matcher threw, no matcher
    // left out, and the one made now is to be asked. Not across a start
    // over of the session, whose rows those no longer are, and not when the
    // name of the matcher may make another matcher now.
    const bool same_makers = filter_.matcher.empty() || session_.MatcherChanges() == matcher_changes_seen_;
    const bool is_no_wider = !problem_ && session_.State().generation == session_generation_ && same_makers &&
                             IsNoWiderThan(filter, filter_);
    std::vector<std::unique_ptr<Before>> before;
    if (is_no_wider) {
        before = std::move(before_);
        // One that left nothing out has nothing to say.
        if (rows_.LineCount(kLeftOut) > 0) before.push_back(std::make_unique<Before>(std::move(rows_), looked_at_));
    }

    filter_ = std::move(filter);
    matcher_changes_seen_ = session_.MatcherChanges();
    stream_is_shown_.clear();

    Session::Impl::MatcherFor made = session_.MakeMatcher(filter_);
    matcher_ = std::move(made.matcher);
    problem_ = std::move(made.problem);

    // What a matcher's maker says every record it passes holds is one more
    // word each: looked for wherever words are, so that a view is the same
    // however it is filled, and a record that lacks one is left out with the
    // records that lack a word, before the matcher is asked.
    words_.clear();
    for (const std::string& word : filter_.words) words_.push_back(Lowered(word));
    for (const std::string& text : made.required_text) words_.push_back(Lowered(text));

    // Bytes are looked through for a word in place of text only when the two
    // cannot differ about it. Text has a replacement character where bytes
    // were not UTF-8, so a word that holds one, or a part of one, which a
    // word that is not UTF-8 itself may, can be in text and not in bytes.
    can_leave_out_together_ = !words_.empty() && std::none_of(words_.begin(), words_.end(), [](const std::string& word) {
        return word.find(kReplacementCharacter) != std::string::npos || text::ToValidUtf8(word) != word;
    });

    StartOver();
    before_ = std::move(before);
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

std::optional<RowOfLine> View::Impl::RowOf(std::uint64_t generation, const LineOfStream& line) const {
    if (generation != generation_ || session_.State().generation != session_generation_) return std::nullopt;

    const std::optional<RowOfLine> in_session = session_.RowOf(session_generation_, line);
    if (!in_session || in_session->row >= looked_at_) return std::nullopt;

    // rows_ says of each row of the session looked at whether it was let
    // through, and the how-manieth such row it is. So a row let through is
    // that many rows into this view, and one left out has before it every
    // row let through so far: all the rows before it, less the ones left out.
    const session::Place place = rows_.At(in_session->row);
    if (place.stream == kLetThrough) return RowOfLine{place.line, true};

    return RowOfLine{in_session->row - place.line, false};
}

std::optional<FilterProblem> View::Impl::Problem() const { return problem_; }

std::size_t View::Impl::MemoryBytes() const {
    std::size_t bytes = rows_.MemoryBytes() + session_runs_.MemoryBytes() + kept_.capacity() * sizeof(Kept);
    for (const std::unique_ptr<Before>& before : before_) {
        bytes += sizeof(Before) + before->rows.MemoryBytes() + before->walk.MemoryBytes() + before->ahead.MemoryBytes();
    }
    for (const Kept& kept : kept_) {
        bytes += kept.lines.lines.capacity() * sizeof(index::LineSpan) + kept.stretch.bytes.capacity();
    }

    return bytes;
}

void View::Impl::StartOver() {
    rows_.Clear();
    looked_at_ = 0;
    last_passed_and_open_ = false;
    undecided_ = Undecided{};
    kept_ = std::vector<Kept>();
    before_.clear();

    generation_ = session_.TakeGeneration();
    session_generation_ = session_.State().generation;
}

bool View::Impl::LetsThrough(StreamId stream, Level level) const {
    // A filter that cannot be applied shows nothing.
    if (problem_) return false;
    if (!filter_.levels[LevelIndex(level)]) return false;

    return ShowsStream(stream);
}

bool View::Impl::ShowsStream(StreamId stream) const {
    // Decided once of each stream: neither its number nor its name changes.
    if (stream >= stream_is_shown_.size()) stream_is_shown_.resize(std::size_t{stream} + 1, kNotDecided);
    if (stream_is_shown_[stream] != kNotDecided) return stream_is_shown_[stream] == kShown;

    const bool is_left_out_by_number =
        std::find(filter_.streams_left_out.begin(), filter_.streams_left_out.end(), stream) != filter_.streams_left_out.end();
    const bool is_named = Names(filter_.stream_names, session_.NameOf(stream));
    const bool is_shown_by_name = filter_.names_are == StreamNames::kOnly ? is_named : !is_named;

    const bool is_shown = !is_left_out_by_number && is_shown_by_name;
    stream_is_shown_[stream] = is_shown ? kShown : kNotShown;
    return is_shown;
}

index::LineSpan View::Impl::LineAt(StreamId stream, std::uint64_t line) {
    // Lines are gone through in order, so the ones just after the last one
    // asked for are kept. What an index says of a line never changes. A
    // line before the first one kept is, counted from it, past them all.
    if (stream < kept_.size()) {
        const LinesKept& kept = kept_[stream].lines;
        const std::uint64_t index = line - kept.first;
        if (index < kept.lines.size()) return kept.lines[static_cast<std::size_t>(index)];
    }

    return FetchLinesFrom(stream, line);
}

index::LineSpan View::Impl::FetchLinesFrom(StreamId stream, std::uint64_t line) {
    LinesKept& kept = KeptOf(stream).lines;
    kept.lines = session_.IndexOf(stream).Lines(line, kLinesAtATime);
    kept.first = line;
    return kept.lines.front();
}

View::Impl::Kept& View::Impl::KeptOf(StreamId stream) {
    if (stream >= kept_.size()) kept_.resize(std::size_t{stream} + 1);

    return kept_[stream];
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

void View::Impl::DropStretch(StreamId stream) {
    // Swapped away, and not assigned over: a string that is assigned an
    // empty one keeps the room it had.
    Stretch dropped;
    std::swap(KeptOf(stream).stretch, dropped);
}

bool View::Impl::ReadStretch(StreamId stream, std::uint64_t first_line, std::size_t budget_left) {
    const index::LineSpan first = LineAt(stream, first_line);
    DropStretch(stream);

    // The stream's lines from here on that are rows of the session, as many
    // as the budget and one read take; a share of that when other streams
    // have a stretch kept, so that streams whose records alternate do not
    // each keep a megabyte. Streams that have none take nothing from it: a
    // log beside many quiet ones is read as it is alone.
    const std::uint64_t placed_end_line = session_.Rows().LineCount(stream);
    const std::size_t streams_with_one = 1 + static_cast<std::size_t>(std::count_if(kept_.begin(), kept_.end(), [](const Kept& kept) {
        return !kept.stretch.bytes.empty();
    }));
    const std::uint64_t most_bytes = std::min<std::uint64_t>(budget_left, kTextAtATimeBytes / streams_with_one);
    std::uint64_t end_line = first_line;
    std::uint64_t bytes_end = first.offset;
    while (end_line < placed_end_line) {
        const index::LineSpan span = LineAt(stream, end_line);
        if (span.offset + span.length - first.offset > most_bytes) break;

        bytes_end = span.offset + span.length;
        ++end_line;
    }

    // It ends before a line that begins a record, so that every record in
    // it is whole. The last record of the stream that has rows may still
    // grow, and is never in it.
    const bool ends_on_a_record = end_line < placed_end_line && LineAt(stream, end_line).starts_record;
    if (!ends_on_a_record) {
        while (end_line > first_line && !LineAt(stream, end_line - 1).starts_record) --end_line;
        if (end_line > first_line) --end_line;
        if (end_line > first_line) {
            const index::LineSpan last = LineAt(stream, end_line - 1);
            bytes_end = last.offset + last.length;
        }
    }
    if (end_line - first_line < kFewestRowsLeftOutTogether) return false;

    const std::size_t byte_count = static_cast<std::size_t>(bytes_end - first.offset);
    text::BytesRead read = text::ReadBytes(session_.SourceOf(stream), first.offset, byte_count);
    if (!read.error.empty() || read.bytes.size() != byte_count) return false;

    // A word is looked for in text, and these are bytes. They hold whatever
    // the text of their lines holds, except where an escape sequence that
    // text has lost stood in the middle of a word. So a stretch with an
    // escape in it is gone through a record at a time.
    Kept& kept = KeptOf(stream);
    if (read.bytes.find(text::kEscape) != std::string::npos) {
        kept.one_by_one_before = end_line;
        return false;
    }

    kept.stretch.first_line = first_line;
    kept.stretch.end_line = end_line;
    kept.stretch.first_offset = first.offset;
    kept.stretch.bytes = std::move(read.bytes);
    kept.stretch.unpaid_bytes = byte_count;
    return true;
}

std::optional<View::Impl::Looked> View::Impl::LeaveOutWhatLacksAWord(
    const session::RunOfRows& run,
    std::uint64_t first_line,
    std::size_t budget_left,
    Stretches stretches) {
    const StreamId stream = run.first.stream;
    const bool is_in_the_stretch = [&] {
        const Stretch& stretch = KeptOf(stream).stretch;
        return first_line >= stretch.first_line && first_line < stretch.end_line;
    }();
    if (!is_in_the_stretch) {
        // One that the view has gone past is not kept for nothing.
        if (stretches == Stretches::kOnlyTheOneKept) {
            if (!KeptOf(stream).stretch.bytes.empty()) DropStretch(stream);
            return std::nullopt;
        }
        if (!ReadStretch(stream, first_line, budget_left)) return std::nullopt;
    }

    // A record that holds every word holds the one that is first found
    // farthest on. Every record that ends before that place lacks it. The
    // place found from an earlier line holds for this one, which is further
    // on, while it is not behind: no nearer one was passed over.
    const std::size_t from = static_cast<std::size_t>(LineAt(stream, first_line).offset - KeptOf(stream).stretch.first_offset);
    Stretch& stretch = KeptOf(stream).stretch;
    const bool is_still_ahead = stretch.has_been_looked_through &&
                                (stretch.farthest_word == std::string::npos || from <= stretch.farthest_word);
    if (!is_still_ahead) {
        std::size_t farthest = from;
        for (const std::string& word : words_) {
            farthest = std::max(farthest, text::FindIgnoringAsciiCase(stretch.bytes, word, from));
            if (farthest == std::string::npos) break;
        }

        stretch.has_been_looked_through = true;
        stretch.farthest_word = farthest;
    }

    // The records left out are of this run, which is where the view is: all
    // of its lines that the stretch holds, or the ones before the record
    // the place is in.
    const std::uint64_t run_end_line = run.first.line + run.row_count;
    const std::uint64_t most_end_line = std::min(run_end_line, stretch.end_line);
    std::uint64_t end_line = most_end_line;
    if (stretch.farthest_word != std::string::npos) {
        const std::uint64_t place = stretch.first_offset + stretch.farthest_word;
        end_line = first_line;
        while (end_line < most_end_line) {
            const index::LineSpan span = LineAt(stream, end_line);
            if (span.offset + span.length >= place) break;

            ++end_line;
        }

        // The lines before the place that are of its record stay with it.
        while (end_line > first_line && !LineAt(stream, end_line).starts_record) --end_line;
    }
    const std::uint64_t row_count = end_line - first_line;
    if (row_count == 0) return std::nullopt;

    rows_.Append(kLeftOut, row_count);
    looked_at_ += row_count;
    last_passed_and_open_ = false;
    undecided_ = Undecided{};

    Looked looked;
    looked.cost = static_cast<std::size_t>(row_count) + stretch.unpaid_bytes;
    stretch.unpaid_bytes = 0;
    if (end_line == stretch.end_line) DropStretch(stream);
    return looked;
}

void View::Impl::DropWhatIsLookedPast() {
    // A record that waits for more of itself was looked at too. The filter
    // before had let it through, or the view would not be waiting for it.
    const bool waits = undecided_.rows_read > 0 && undecided_.first_row == looked_at_;
    const std::uint64_t looked_past = looked_at_ + (waits ? undecided_.rows_read : 0);
    while (!before_.empty() && before_.back()->end <= looked_past) before_.pop_back();
}

View::Impl::FromBefore View::Impl::TakeFromBefore() {
    DropWhatIsLookedPast();

    FromBefore from_before;
    if (before_.empty()) return from_before;

    Before& before = *before_.back();
    const session::RunOfRows run = before.walk.RunAt(looked_at_);
    const std::uint64_t run_end = run.first_row + run.row_count;
    const std::uint64_t row_count = run_end - looked_at_;

    // What a filter left out it left out a record at a time, so these rows
    // end where a record does.
    if (run.first.stream == kLeftOut) {
        rows_.Append(kLeftOut, row_count);
        looked_at_ += row_count;
        last_passed_and_open_ = false;
        undecided_ = Undecided{};

        from_before.left_out = Looked{};
        from_before.left_out->cost = 1;
        return from_before;
    }

    // Looking through a stretch for a word is several times faster than
    // going through its records, and looks through all of them. So the rows
    // let through here are gone through by themselves only when the rows
    // left out after them are several times as many.
    const std::uint64_t left_out_after = run_end < before.end ? before.ahead.RunAt(run_end).row_count : 0;
    from_before.few_let_through = left_out_after / kTimesFasterByStretch >= row_count;
    return from_before;
}

View::Impl::Looked View::Impl::LookAtNext(std::size_t budget_left) {
    // Asked only when there is a filter before to ask: this is gone through
    // for every record.
    FromBefore from_before;
    if (!before_.empty()) from_before = TakeFromBefore();
    if (from_before.left_out) return *from_before.left_out;

    const session::Timeline& session_rows = session_.Rows();
    const session::RunOfRows run = session_runs_.RunAt(looked_at_);
    const StreamId stream = run.first.stream;
    const std::uint64_t first_line = run.first.line + (looked_at_ - run.first_row);
    const std::uint64_t run_end_line = run.first.line + run.row_count;
    const index::LineSpan first = LineAt(stream, first_line);

    // Most records lack the words of a filter that has some. Those are left
    // out a stretch at a time. Not from the rest of a record that passed,
    // though: those lines go where their record went, whatever they hold.
    const bool goes_on_here = last_passed_and_open_ && !first.starts_record && looked_at_ > run.first_row;
    const bool may_be_left_out_together =
        can_leave_out_together_ && !goes_on_here && first_line >= KeptOf(stream).one_by_one_before;
    if (may_be_left_out_together) {
        // Where a filter before let few rows through, those are gone
        // through by themselves: a stretch would be read for each.
        const Stretches stretches = from_before.few_let_through ? Stretches::kOnlyTheOneKept : Stretches::kMayBeRead;
        if (const std::optional<Looked> left_out = LeaveOutWhatLacksAWord(run, first_line, budget_left, stretches)) {
            return *left_out;
        }
    }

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

std::optional<RowOfLine> View::RowOf(std::uint64_t generation, const LineOfStream& line) const {
    return impl_->RowOf(generation, line);
}

std::size_t View::MemoryBytes() const { return impl_->MemoryBytes(); }

std::optional<FilterProblem> View::Problem() const { return impl_->Problem(); }

}  // namespace taildex

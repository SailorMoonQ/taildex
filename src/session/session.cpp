// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/session.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <exception>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "index/line_index.h"
#include "session/session_impl.h"
#include "session/timeline.h"
#include "taildex/format.h"
#include "taildex/rows.h"
#include "taildex/source.h"
#include "text/line_text.h"

namespace taildex {
namespace {

// How much of one stream is read before another has its turn.
constexpr std::size_t kSliceBytes = 64 * 1024;

// The time of a record that gave none, in a stream that has given none yet.
constexpr std::int64_t kBeforeEverything = std::numeric_limits<std::int64_t>::min();

// The next lines of a stream that are placed together: a record with the
// lines under it, or lines that were read after their record was placed.
// Which lines they are is not kept: a stream's lines are placed in its own
// order, none left out, so they are the next ones.
struct Segment {
    std::uint64_t line_count = 0;
    // What it is ordered by: its record's time.
    std::int64_t time = kBeforeEverything;
    // Its first line begins a record, of this level. Lines read after their
    // record was placed begin none.
    bool begins_record = false;
    Level level = Level::kNone;
};

// The records one read of a stream saw begin.
class NewRecords final : public index::RecordSink {
 public:
    struct Start {
        std::uint64_t line = 0;
        std::optional<std::int64_t> time_nanos;
        Level level = Level::kNone;
    };

    void OnRecord(std::uint64_t line, std::optional<std::int64_t> time_nanos, Level level) override {
        starts_.push_back({line, time_nanos, level});
    }

    [[nodiscard]] const std::vector<Start>& Starts() const { return starts_; }

 private:
    std::vector<Start> starts_;
};

index::IndexOptions IndexOptionsFrom(const StreamOptions& options) {
    index::IndexOptions index_options;
    index_options.max_line_bytes = options.max_line_bytes;
    index_options.max_record_lines = options.max_record_lines;
    index_options.format = options.format.get();
    return index_options;
}

}  // namespace

struct Session::Impl::Stream {
    Stream(StreamId stream_id, std::string stream_name, std::unique_ptr<Source> stream_source, StreamOptions stream_options)
        : id(stream_id),
          name(std::move(stream_name)),
          source(std::move(stream_source)),
          options(std::move(stream_options)),
          index(*source, IndexOptionsFrom(options)) {}

    // Read up, not readable at all, or giving nothing when read: whichever
    // it is, nothing more is to be known of it at the moment, and it holds
    // nobody back.
    [[nodiscard]] bool NothingMoreNow() const {
        return caught_up || stalled || condition != SourceCondition::kReadable;
    }

    // No row of any stream can be placed until this one is read further: a
    // record of it that has not been read may belong before all of them.
    //
    // A stream with a record waiting holds nobody back, even when lines still
    // to be read belong to that record. The record can be placed as far as it
    // has been read: the rest of it will have the same time, and nothing is
    // placed after the record until that rest is read or there is none.
    [[nodiscard]] bool HoldsEverythingBack() const { return !NothingMoreNow() && waiting.empty(); }

    // Turns the lines the index has that are in no segment yet into segments,
    // given the records that began among them.
    void AddSegments(const std::vector<NewRecords::Start>& starts) {
        const std::uint64_t end_line = index.LineCount();

        // Lines before the first new record are the rest of a record that
        // has been placed: a stream is read only when nothing of it waits
        // (NextToRead). They go before anything else that waits, so that they
        // are next to their record whenever it is still the last thing in the
        // view.
        const std::uint64_t first_start = starts.empty() ? end_line : starts.front().line;
        if (first_start > lines_segmented) {
            waiting.push_back({first_start - lines_segmented, kBeforeEverything, false, Level::kNone});
        }

        for (std::size_t i = 0; i < starts.size(); ++i) {
            const std::uint64_t next_start = i + 1 < starts.size() ? starts[i + 1].line : end_line;

            // A record that gave no time goes with the one before it.
            if (starts[i].time_nanos) last_time = *starts[i].time_nanos;
            waiting.push_back({next_start - starts[i].line, last_time, true, starts[i].level});
        }

        lines_segmented = end_line;
    }

    void ForgetEverything() {
        index.Restart();
        waiting.clear();
        lines_segmented = 0;
        last_time = kBeforeEverything;
        caught_up = false;
        stalled = false;
    }

    StreamId id;
    std::string name;
    std::unique_ptr<Source> source;
    // Holds the format the index borrows.
    StreamOptions options;
    index::LineIndex index;

    // What has been read and is not yet rows, in the stream's order.
    std::deque<Segment> waiting;
    // How many lines of the index are in a segment or a row.
    std::uint64_t lines_segmented = 0;
    // The time of the stream's last record that gave one.
    std::int64_t last_time = kBeforeEverything;

    // It has been looked at, at least once.
    bool looked_at = false;
    // What the last look found.
    SourceCondition condition = SourceCondition::kAbsent;
    std::string error;
    bool caught_up = false;
    // It had something to read and a read of it brought nothing: it is left
    // alone for the rest of the poll.
    bool stalled = false;
};

Session::Impl::Impl(const SessionOptions& options)
    : generation_(options.first_generation), last_generation_(options.first_generation) {}

Session::Impl::~Impl() = default;

std::uint64_t Session::Impl::TakeGeneration() { return ++last_generation_; }

const session::Timeline& Session::Impl::Rows() const { return timeline_; }

const index::LineIndex& Session::Impl::IndexOf(StreamId stream) const { return streams_[stream]->index; }

const std::string& Session::Impl::NameOf(StreamId stream) const { return streams_[stream]->name; }

std::optional<RowOfLine> Session::Impl::RowOf(std::uint64_t generation, const LineOfStream& line) const {
    const bool is_a_row =
        generation == generation_ && line.stream < streams_.size() && line.line < timeline_.LineCount(line.stream);
    if (!is_a_row) return std::nullopt;

    // Every line that is a row of the session is in its own view.
    return RowOfLine{timeline_.RowOf(line.stream, line.line), true};
}

Source& Session::Impl::SourceOf(StreamId stream) { return *streams_[stream]->source; }

StreamId Session::Impl::AddStream(std::string name, std::unique_ptr<Source> source, StreamOptions options) {
    const auto id = static_cast<StreamId>(streams_.size());
    streams_.push_back(std::make_unique<Stream>(id, std::move(name), std::move(source), std::move(options)));
    return id;
}

std::uint64_t Session::Impl::MatcherChanges() const { return matcher_changes_; }

void Session::Impl::AddMatcher(std::string name, MatcherMaker maker) {
    ++matcher_changes_;
    if (maker == nullptr) {
        matchers_.erase(name);
        return;
    }

    matchers_.insert_or_assign(std::move(name), std::move(maker));
}

Session::Impl::MatcherFor Session::Impl::MakeMatcher(const Filter& filter) const {
    MatcherFor made;
    if (filter.matcher.empty()) return made;

    const auto maker = matchers_.find(filter.matcher);
    if (maker == matchers_.end()) {
        made.problem = FilterProblem{FilterFault::kUnknownMatcher, {}};
        return made;
    }

    // A maker is the caller's code and is given what a filter carries, which
    // may have come from anywhere. What it throws is an argument refused.
    MatcherMade from_maker;
    try {
        from_maker = maker->second(filter.matcher_argument);
    } catch (const std::exception& thrown) {
        from_maker = MatcherMade{};
        from_maker.error = thrown.what();
    } catch (...) {
        from_maker = MatcherMade{};
        from_maker.error = "the matcher's maker threw";
    }
    if (from_maker.matcher == nullptr) {
        made.problem = FilterProblem{FilterFault::kBadMatcherArgument, std::move(from_maker.error)};
        return made;
    }

    made.matcher = std::move(from_maker.matcher);
    made.required_text = std::move(from_maker.required_text);
    return made;
}

std::optional<FilterProblem> Session::Impl::ProblemWith(const Filter& filter) const {
    return MakeMatcher(filter).problem;
}

ViewState Session::Impl::Poll(std::size_t budget_bytes) {
    // Every stream is looked at whatever the budget: one that has become
    // another stream starts the view over, and one with nothing new is known
    // to have nothing new, so that it holds nobody back.
    for (const std::unique_ptr<Stream>& stream : streams_) {
        stream->stalled = false;
        ReadStream(*stream, 0);
    }
    PlaceRows();

    std::size_t budget_left = budget_bytes;
    while (budget_left > 0) {
        Stream* const stream = NextToRead();
        if (stream == nullptr) break;

        const std::size_t slice = std::min(budget_left, kSliceBytes);
        const std::uint64_t read_before = stream->index.ScannedBytes();
        const bool started_over = ReadStream(*stream, slice);

        // After a start over the stream's own count begins again; the slice
        // is what it may have read.
        const std::uint64_t read_now = stream->index.ScannedBytes();
        const std::size_t used = started_over ? slice : static_cast<std::size_t>(read_now - read_before);
        if (used == 0) stream->stalled = true;

        budget_left -= std::min(used, budget_left);
        PlaceRows();
    }

    return State();
}

ViewState Session::Impl::State() const {
    ViewState state;
    state.generation = generation_;
    state.end_row = timeline_.RowCount();
    state.caught_up = std::all_of(
        streams_.begin(),
        streams_.end(),
        // Nothing waits then, either: with every stream read up nothing
        // holds the view back, and Poll() places all there is.
        [](const std::unique_ptr<Stream>& stream) { return stream->caught_up; });
    return state;
}

bool Session::Impl::HasNothingToRead() const {
    // A stream nobody has looked at yet may hold anything.
    return std::all_of(streams_.begin(), streams_.end(), [](const std::unique_ptr<Stream>& stream) {
        return stream->looked_at && stream->NothingMoreNow();
    });
}

RowsRead Session::Impl::ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) {
    RowsRead read;
    read.state = State();
    if (generation != generation_) {
        read.stale = true;
        return read;
    }

    const std::uint64_t end_row = read.state.end_row;
    for (std::uint64_t row = first_row; row < end_row && read.rows.size() < max_rows; ++row) {
        read.rows.push_back(ReadRow(row));
    }

    return read;
}

std::optional<RecordRows> Session::Impl::RecordOf(std::uint64_t generation, std::uint64_t row) const {
    if (generation != generation_ || row >= timeline_.RowCount()) return std::nullopt;

    // A record's rows are consecutive lines of one stream, so they are all in
    // the run the row is in. Lines that were placed after their record, away
    // from it, are a run that begins with no record's first line; they are
    // given as what they are, a group of their own.
    const session::RunOfRows run = timeline_.RunAt(row);
    const index::LineIndex& index = streams_[run.first.stream]->index;
    const std::uint64_t line = run.first.line + (row - run.first_row);
    const std::uint64_t run_end_line = run.first.line + run.row_count;

    std::uint64_t first_line = line;
    while (first_line > run.first.line && !index.Line(first_line).starts_record) --first_line;

    std::uint64_t end_line = line + 1;
    while (end_line < run_end_line && !index.Line(end_line).starts_record) ++end_line;

    RecordRows record;
    record.first_row = run.first_row + (first_line - run.first.line);
    record.row_count = end_line - first_line;
    return record;
}

std::vector<StreamState> Session::Impl::Streams() const {
    std::vector<StreamState> states;
    for (const std::unique_ptr<Stream>& stream : streams_) {
        StreamState state;
        state.id = stream->id;
        state.name = stream->name;
        state.condition = stream->condition;
        state.error = stream->error;
        state.line_count = stream->index.LineCount();
        state.caught_up = stream->caught_up;
        states.push_back(std::move(state));
    }

    return states;
}

Counts Session::Impl::CountsSoFar() const {
    Counts counts = counts_;
    counts.generation = generation_;
    counts.end_row = timeline_.RowCount();
    counts.by_stream.resize(streams_.size(), 0);
    return counts;
}

std::uint64_t Session::Impl::LastGeneration() const { return last_generation_; }

std::size_t Session::Impl::MemoryBytes() const {
    std::size_t bytes = timeline_.MemoryBytes();
    for (const std::unique_ptr<Stream>& stream : streams_) {
        bytes += stream->index.MemoryBytes() + stream->waiting.size() * sizeof(Segment);
    }

    return bytes;
}

void Session::Impl::StartNewGeneration() {
    // No row can be kept, and no order either: the times the rows were placed
    // by are gone with the reading that gave them. Every stream is read again.
    timeline_.Clear();
    counts_ = Counts{};
    for (const std::unique_ptr<Stream>& stream : streams_) stream->ForgetEverything();

    generation_ = TakeGeneration();
}

Row Session::Impl::ReadRow(std::uint64_t row) {
    const session::Place place = timeline_.At(row);
    Stream& stream = *streams_[place.stream];
    const index::LineSpan span = stream.index.Line(place.line);

    Row read;
    read.row = row;
    read.stream = place.stream;
    read.line = place.line;
    read.starts_record = span.starts_record;
    read.cut = span.cut;
    read.level = span.level;

    text::LineText line = text::ReadLineText(*stream.source, stream.index, place.line);
    read.text = std::move(line.text);
    read.error = std::move(line.error);

    // The level is the index's. When, from whom and saying what are read off
    // the whole text here, for the row that begins the record.
    if (!span.starts_record || stream.options.format == nullptr) return read;

    const ParsedLine parsed = stream.options.format->Parse(read.text);
    if (!parsed.starts_record) return read;

    read.time_nanos = parsed.time_nanos;
    read.name = std::string(parsed.name);
    read.message_offset = read.text.size() - parsed.message.size();
    return read;
}

bool Session::Impl::ReadStream(Stream& stream, std::size_t budget_bytes) {
    NewRecords records;
    const index::Advanced advanced = stream.index.Advance(budget_bytes, records);
    stream.looked_at = true;
    stream.condition = advanced.condition;
    stream.error = advanced.error;
    stream.caught_up = advanced.caught_up;

    // The stream is not the one whose lines are in the view.
    if (advanced.started_over) {
        StartNewGeneration();
        return true;
    }

    stream.AddSegments(records.Starts());
    return false;
}

Session::Impl::Stream* Session::Impl::NextToRead() {
    // The stream the view is waiting for: one with something to read and
    // nothing read ahead. So what is read ahead of the view is never more than
    // a slice a stream, however far apart the streams' times are, and a
    // stream is read exactly as fast as its rows can be placed.
    for (const std::unique_ptr<Stream>& stream : streams_) {
        if (stream->HoldsEverythingBack()) return stream.get();
    }

    return nullptr;
}

void Session::Impl::PlaceRows() {
    while (true) {
        Stream* earliest = nullptr;
        for (const std::unique_ptr<Stream>& stream : streams_) {
            if (stream->HoldsEverythingBack()) return;
            if (stream->waiting.empty()) continue;

            // Streams are gone through in the order they were added, so of
            // records with the same time the earlier stream's is taken.
            if (earliest == nullptr || stream->waiting.front().time < earliest->waiting.front().time) {
                earliest = stream.get();
            }
        }
        if (earliest == nullptr) return;

        const Segment segment = earliest->waiting.front();
        earliest->waiting.pop_front();
        timeline_.Append(earliest->id, segment.line_count);
        if (segment.begins_record) {
            if (earliest->id >= counts_.by_stream.size()) counts_.by_stream.resize(std::size_t{earliest->id} + 1, 0);
            ++counts_.by_level[LevelIndex(segment.level)];
            ++counts_.by_stream[earliest->id];
        }
    }
}

Session::Session() : Session(SessionOptions{}) {}

Session::Session(const SessionOptions& options) : impl_(std::make_unique<Impl>(options)) {}

Session::~Session() = default;

StreamId Session::AddStream(std::string name, std::unique_ptr<Source> source, StreamOptions options) {
    return impl_->AddStream(std::move(name), std::move(source), std::move(options));
}

void Session::AddMatcher(std::string name, MatcherMaker maker) {
    impl_->AddMatcher(std::move(name), std::move(maker));
}

std::optional<FilterProblem> Session::ProblemWith(const Filter& filter) const { return impl_->ProblemWith(filter); }

ViewState Session::Poll(std::size_t budget_bytes) { return impl_->Poll(budget_bytes); }

ViewState Session::State() const { return impl_->State(); }

bool Session::HasNothingToRead() const { return impl_->HasNothingToRead(); }

RowsRead Session::ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) {
    return impl_->ReadRows(generation, first_row, max_rows);
}

std::optional<RecordRows> Session::RecordOf(std::uint64_t generation, std::uint64_t row) const {
    return impl_->RecordOf(generation, row);
}

std::optional<RowOfLine> Session::RowOf(std::uint64_t generation, const LineOfStream& line) const {
    return impl_->RowOf(generation, line);
}

std::vector<StreamState> Session::Streams() const { return impl_->Streams(); }

Counts Session::CountsSoFar() const { return impl_->CountsSoFar(); }

std::uint64_t Session::LastGeneration() const { return impl_->LastGeneration(); }

std::size_t Session::MemoryBytes() const { return impl_->MemoryBytes(); }

}  // namespace taildex

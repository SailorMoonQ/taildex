// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "session/session.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "format/format.h"
#include "index/line_index.h"
#include "taildex/source.h"
#include "text/line_text.h"

namespace taildex::session {
namespace {

index::IndexOptions IndexOptionsFrom(const StreamOptions& options) {
    index::IndexOptions index_options;
    index_options.max_line_bytes = options.max_line_bytes;
    index_options.max_record_lines = options.max_record_lines;
    index_options.format = options.format.get();
    return index_options;
}

}  // namespace

struct Session::Stream {
    Stream(std::string stream_name, std::unique_ptr<Source> stream_source, StreamOptions stream_options)
        : name(std::move(stream_name)),
          source(std::move(stream_source)),
          options(std::move(stream_options)),
          index(*source, IndexOptionsFrom(options)) {}

    std::string name;
    std::unique_ptr<Source> source;
    // Holds the format the index borrows.
    StreamOptions options;
    index::LineIndex index;
    // How many of its lines are rows of the view.
    std::uint64_t lines_in_view = 0;
    // What the last look found.
    SourceCondition condition = SourceCondition::kAbsent;
    std::string error;
    bool caught_up = false;
};

Session::Session() = default;

Session::~Session() = default;

std::optional<StreamId> Session::AddStream(
    std::string name,
    std::unique_ptr<Source> source,
    StreamOptions options) {
    if (!streams_.empty()) return std::nullopt;

    streams_.push_back(std::make_unique<Stream>(std::move(name), std::move(source), std::move(options)));
    return static_cast<StreamId>(streams_.size() - 1);
}

ViewState Session::Poll(std::size_t budget_bytes) {
    for (std::size_t id = 0; id < streams_.size(); ++id) {
        Stream& stream = *streams_[id];

        const index::Advanced advanced = stream.index.Advance(budget_bytes);
        stream.condition = advanced.condition;
        stream.error = advanced.error;
        stream.caught_up = advanced.caught_up;

        // The stream is not the one whose lines are in the view: none of the
        // view's rows can be kept.
        if (advanced.started_over) StartNewGeneration();

        const std::uint64_t line_count = stream.index.LineCount();
        timeline_.Append(static_cast<StreamId>(id), stream.lines_in_view, line_count - stream.lines_in_view);
        stream.lines_in_view = line_count;
    }

    return State();
}

ViewState Session::State() const {
    ViewState state;
    state.generation = generation_;
    state.end_row = timeline_.RowCount();
    state.caught_up = std::all_of(
        streams_.begin(),
        streams_.end(),
        [](const std::unique_ptr<Stream>& stream) { return stream->caught_up; });
    return state;
}

RowsRead Session::ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) {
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

std::optional<RecordRows> Session::RecordOf(std::uint64_t generation, std::uint64_t row) const {
    if (generation != generation_ || row >= timeline_.RowCount()) return std::nullopt;

    // A record's rows are consecutive lines of one stream, so they are all in
    // the run the row is in.
    const RunOfRows run = timeline_.RunAt(row);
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

std::vector<StreamState> Session::Streams() const {
    std::vector<StreamState> states;
    for (std::size_t id = 0; id < streams_.size(); ++id) {
        const Stream& stream = *streams_[id];

        StreamState state;
        state.id = static_cast<StreamId>(id);
        state.name = stream.name;
        state.condition = stream.condition;
        state.error = stream.error;
        state.line_count = stream.index.LineCount();
        state.caught_up = stream.caught_up;
        states.push_back(std::move(state));
    }

    return states;
}

std::size_t Session::MemoryBytes() const {
    std::size_t bytes = timeline_.MemoryBytes();
    for (const std::unique_ptr<Stream>& stream : streams_) bytes += stream->index.MemoryBytes();

    return bytes;
}

void Session::StartNewGeneration() {
    timeline_.Clear();
    for (const std::unique_ptr<Stream>& stream : streams_) stream->lines_in_view = 0;

    ++generation_;
}

Row Session::ReadRow(std::uint64_t row) {
    const Place place = timeline_.At(row);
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

    const format::ParsedLine parsed = stream.options.format->Parse(read.text);
    if (!parsed.starts_record) return read;

    read.time_nanos = parsed.time_nanos;
    read.name = std::string(parsed.name);
    read.message_offset = read.text.size() - parsed.message.size();
    return read;
}

}  // namespace taildex::session

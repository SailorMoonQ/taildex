// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// session_impl.h - what a session holds.
//
// The installed header (taildex/session.h) says what a session does and
// shows none of what it is made of: an index for each stream and the
// timeline of its rows. Those are here, for the session itself and for the
// Views that stand on it, which read the same index and timeline.
//
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "index/line_index.h"
#include "session/timeline.h"
#include "taildex/format.h"
#include "taildex/matcher.h"
#include "taildex/rows.h"
#include "taildex/session.h"
#include "taildex/source.h"

namespace taildex {

class Session::Impl {
 public:
    explicit Impl(const SessionOptions& options);
    ~Impl();

    Impl(const Impl&) = delete;
    Impl& operator=(const Impl&) = delete;

    // What Session does; see taildex/session.h.
    StreamId AddStream(std::string name, std::unique_ptr<Source> source, StreamOptions options);
    void AddMatcher(std::string name, MatcherMaker maker);
    [[nodiscard]] std::optional<FilterProblem> ProblemWith(const Filter& filter) const;
    ViewState Poll(std::size_t budget_bytes);
    [[nodiscard]] ViewState State() const;
    [[nodiscard]] bool HasNothingToRead() const;
    [[nodiscard]] RowsRead ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows);
    [[nodiscard]] std::optional<RecordRows> RecordOf(std::uint64_t generation, std::uint64_t row) const;
    [[nodiscard]] std::optional<RowOfLine> RowOf(std::uint64_t generation, const LineOfStream& line) const;
    [[nodiscard]] std::vector<StreamState> Streams() const;
    [[nodiscard]] Counts CountsSoFar() const;
    [[nodiscard]] std::uint64_t LastGeneration() const;
    [[nodiscard]] std::size_t MemoryBytes() const;

    // What a View reads a session through.

    // A generation no session view and no View of this session has had.
    [[nodiscard]] std::uint64_t TakeGeneration();
    [[nodiscard]] const session::Timeline& Rows() const;
    [[nodiscard]] const index::LineIndex& IndexOf(StreamId stream) const;
    [[nodiscard]] const std::string& NameOf(StreamId stream) const;
    [[nodiscard]] Source& SourceOf(StreamId stream);
    // The row at `row`, which must be below the view's end.
    [[nodiscard]] Row ReadRow(std::uint64_t row);
    // The matcher `filter` names, made for one view. Both empty when it
    // names none; a problem when it cannot be made.
    struct MatcherFor {
        std::unique_ptr<Matcher> matcher;
        // Text every record the matcher passes holds, by its maker's word.
        std::vector<std::string> required_text;
        std::optional<FilterProblem> problem;
    };
    [[nodiscard]] MatcherFor MakeMatcher(const Filter& filter) const;
    // How many times a matcher was given or taken away: while it has not
    // changed, a name makes the matchers it made before.
    [[nodiscard]] std::uint64_t MatcherChanges() const;

 private:
    struct Stream;

    void StartNewGeneration();
    // Look at `stream` and read up to `budget_bytes` of it. True when it was
    // found to be another stream, and the generation was started over.
    bool ReadStream(Stream& stream, std::size_t budget_bytes);
    // The stream to read next, or nothing when none needs reading.
    [[nodiscard]] Stream* NextToRead();
    // Place every row whose place is known.
    void PlaceRows();

    std::vector<std::unique_ptr<Stream>> streams_;
    // The makers of the caller's matchers, by name.
    std::map<std::string, MatcherMaker, std::less<>> matchers_;
    std::uint64_t matcher_changes_ = 0;
    session::Timeline timeline_;
    std::uint64_t generation_ = 1;
    // The last generation given out, to the session's view or to a View.
    std::uint64_t last_generation_ = 1;
    Counts counts_;
};

}  // namespace taildex

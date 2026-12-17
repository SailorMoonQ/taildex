// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/mirror.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include "taildex/exchange.h"
#include "taildex/format.h"
#include "taildex/session.h"
#include "taildex/view.h"

namespace taildex {
namespace {

constexpr std::uint64_t kBlockRows = 64;
constexpr std::size_t kFewestBlocks = 4;

// The longest name or error of a stream that is taken.
constexpr std::size_t kMaxStreamTextBytes = 4096;

std::size_t BlocksFor(std::size_t rows_kept) {
    // In size_t: the division is uint64_t, which is not size_t everywhere
    // (unsigned long long against unsigned long on macOS), and std::max wants one type.
    const auto blocks = static_cast<std::size_t>((rows_kept + kBlockRows - 1) / kBlockRows);

    return std::max(kFewestBlocks, blocks);
}

// A row as it is kept: what came off a wire, made safe to use.
Row Kept(const Row& row, std::size_t max_row_bytes) {
    const bool is_a_level = LevelIndex(row.level) < kLevelCount;
    const bool is_too_large = row.text.size() + row.name.size() + row.error.size() > max_row_bytes;

    if (is_too_large) {
        Row kept;
        kept.row = row.row;
        kept.stream = row.stream;
        kept.line = row.line;
        kept.starts_record = row.starts_record;
        kept.cut = row.cut;
        kept.level = is_a_level ? row.level : Level::kNone;
        kept.error = "the row is larger than this end keeps";
        return kept;
    }

    Row kept = row;
    if (!is_a_level) kept.level = Level::kNone;
    kept.message_offset = std::min(kept.message_offset, kept.text.size());
    return kept;
}

// Row numbers as ranges, in order.
std::vector<RowRange> Ranges(std::vector<std::uint64_t> rows) {
    std::sort(rows.begin(), rows.end());

    std::vector<RowRange> ranges;
    for (const std::uint64_t row : rows) {
        const bool carries_on = !ranges.empty() && ranges.back().first_row + ranges.back().row_count == row;
        if (carries_on) {
            ++ranges.back().row_count;
        } else {
            ranges.push_back(RowRange{row, 1});
        }
    }

    return ranges;
}

// The counts `b` are of the same moment as `a` or a later one.
bool IsNotOlder(const Counts& b, const Counts& a) {
    if (b.generation != a.generation) return b.generation > a.generation;

    return b.end_row >= a.end_row;
}

RowsHere StaleRows(const ViewState& state) {
    RowsHere rows;
    rows.state = state;
    rows.stale = true;
    return rows;
}

// What a string holds on the heap: nothing when it is short enough to be
// kept inside the string itself.
std::size_t HeapBytes(const std::string& text) { return text.capacity() < sizeof(std::string) ? 0 : text.capacity(); }

std::size_t HeapBytes(const Row& row) { return HeapBytes(row.text) + HeapBytes(row.name) + HeapBytes(row.error); }

std::size_t RowsThere(const RowsHere& here) {
    return static_cast<std::size_t>(std::count_if(here.rows.begin(), here.rows.end(), [](const std::optional<Row>& row) {
        return row.has_value();
    }));
}

}  // namespace

ViewMirror::ViewMirror(AskerId asker) : ViewMirror(asker, MirrorOptions{}) {}

ViewMirror::ViewMirror(AskerId asker, const MirrorOptions& options) : ViewMirror(asker, options, AnswerNow{}) {}

ViewMirror::ViewMirror(AskerId asker, const MirrorOptions& options, AnswerNow answer_now)
    : asker_(asker), options_(options), answer_now_(std::move(answer_now)), blocks_kept_(BlocksFor(options.rows_kept)) {
    state_.generation = 1;
}

void ViewMirror::SetFilter(Filter filter) {
    filter_ = std::move(filter);
    ++filter_serial_;

    // Whatever is on its way is of the old filter. Not waiting for it lets
    // the new one be asked for at the next round.
    asked_.reset();
    StartOver();
}

ViewState ViewMirror::State() const { return state_; }

RowsHere ViewMirror::Rows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) {
    if (generation != state_.generation) return StaleRows(state_);

    RowsHere here = ReadHeld(first_row, max_rows);
    if (!answer_now_) return here;

    // With the other end at hand, what is lacking is fetched now. One answer
    // may not carry it all, so it is asked for until nothing more comes.
    while (RowsThere(here) < here.rows.size()) {
        AskNow();
        if (generation != state_.generation) return StaleRows(state_);

        RowsHere again = ReadHeld(first_row, max_rows);
        const bool more_came = RowsThere(again) > RowsThere(here);
        here = std::move(again);
        if (!more_came) break;
    }

    return here;
}

std::optional<RecordRows> ViewMirror::RecordOf(std::uint64_t generation, std::uint64_t row) {
    if (generation != state_.generation || row < state_.first_row || row >= state_.end_row) return std::nullopt;

    const auto held = [this, row]() -> std::optional<RecordRows> {
        if (!record_ || row < record_->record.first_row) return std::nullopt;
        if (row - record_->record.first_row >= record_->record.row_count) return std::nullopt;

        return record_->record;
    };

    // Asking may find another generation. That forgets the record held, so
    // nothing is given for a row of the generation that is gone.
    record_wanted_ = row;
    if (!held() && answer_now_) AskNow();

    return held();
}

std::optional<RowOfLine> ViewMirror::RowOf(std::uint64_t generation, const LineOfStream& line) {
    if (generation != state_.generation) return std::nullopt;

    const auto held = [this, &line]() -> std::optional<RowOfLine> {
        if (!line_ || !(line_->line == line)) return std::nullopt;

        return line_->where;
    };

    // What was heard about another line is not about this one.
    if (line_wanted_ && !(*line_wanted_ == line)) line_.reset();
    line_wanted_ = line;
    if (!held() && answer_now_) AskNow();

    return held();
}

std::optional<Counts> ViewMirror::CountsSoFar() {
    counts_wanted_ = true;
    if (!counts_ && answer_now_) AskNow();

    return counts_;
}

std::optional<std::vector<StreamState>> ViewMirror::Streams() {
    streams_wanted_ = true;
    if (!streams_ && answer_now_) AskNow();

    return streams_;
}

std::optional<Question> ViewMirror::TakeQuestion() {
    if (left_) return std::nullopt;

    ++round_;
    ++rounds_since_answer_;
    const bool still_waiting = asked_ && round_ - asked_->round < options_.rounds_before_asking_again;
    if (still_waiting) return std::nullopt;

    return Ask();
}

void ViewMirror::Lost(std::uint64_t question_id) {
    if (asked_ && asked_->id == question_id) asked_.reset();
}

Accepted ViewMirror::Accept(const Answer& answer) {
    if (left_) return Accepted{};

    const bool is_asked = asked_ && asked_->id == answer.id;
    const std::optional<Asked> answered = is_asked ? asked_ : std::nullopt;
    if (answered) {
        asked_.reset();
        rounds_since_answer_ = 0;
        refused_.reset();
    }

    if (answer.protocol != kProtocol) {
        if (answered) TakeRefusal(Refused{Refusal::kUnknownProtocol, {}});
        return Accepted{};
    }

    if (const Refused* refused = std::get_if<Refused>(&answer.what)) {
        if (answered) TakeRefusal(*refused);
        return Accepted{};
    }

    const Seen* seen = std::get_if<Seen>(&answer.what);
    if (seen == nullptr) return Accepted{};

    return TakeSeen(*seen, answered);
}

void ViewMirror::TakeRefusal(const Refused& refused) {
    refused_ = Refused{refused.why, refused.detail.substr(0, options_.max_refusal_detail_bytes)};

    // The other end has no view for this mirror with the filter it wants, so
    // whatever is held is of something else: a view that was dropped, or one
    // another asker left under this name.
    const bool holds_something = far_generation_ != 0 || state_.end_row != state_.first_row;
    if (holds_something) StartOver();
}

Question ViewMirror::Leaving() {
    left_ = true;
    asked_.reset();

    Question question;
    question.id = ++last_id_;
    question.what = Leave{asker_};
    return question;
}

bool ViewMirror::WantsToAsk() const {
    if (left_ || asked_) return false;

    return !RowsWanted().empty();
}

std::optional<Refused> ViewMirror::WhyRefused() const { return refused_; }

std::uint64_t ViewMirror::RoundsSinceAnswer() const { return rounds_since_answer_; }

std::size_t ViewMirror::MemoryBytes() const {
    std::size_t bytes = blocks_.capacity() * sizeof(Block);
    for (const Block& block : blocks_) {
        bytes += block.rows.capacity() * sizeof(std::optional<Row>);
        for (const std::optional<Row>& row : block.rows) {
            if (row) bytes += HeapBytes(*row);
        }
    }

    if (streams_) {
        bytes += streams_->capacity() * sizeof(StreamState);
        for (const StreamState& stream : *streams_) bytes += HeapBytes(stream.name) + HeapBytes(stream.error);
    }
    if (counts_) bytes += counts_->by_stream.capacity() * sizeof(std::uint64_t);

    return bytes;
}

void ViewMirror::StartOver() {
    const std::uint64_t next_generation = state_.generation + 1;

    blocks_.clear();
    record_.reset();
    record_wanted_.reset();
    line_.reset();
    line_wanted_.reset();
    far_generation_ = 0;
    reads_the_end_ = true;
    read_since_asked_ = ReadSinceAsked::kNothing;

    state_ = ViewState{};
    state_.generation = next_generation;
}

const ViewMirror::Block* ViewMirror::Find(std::uint64_t block_index) const {
    const auto at = std::lower_bound(blocks_.begin(), blocks_.end(), block_index, [](const Block& block, std::uint64_t index) {
        return block.index < index;
    });
    if (at == blocks_.end() || at->index != block_index) return nullptr;

    return &*at;
}

ViewMirror::Block& ViewMirror::FindOrMake(std::uint64_t block_index) {
    const auto found = std::lower_bound(blocks_.begin(), blocks_.end(), block_index, [](const Block& block, std::uint64_t index) {
        return block.index < index;
    });
    if (found != blocks_.end() && found->index == block_index) return *found;

    if (blocks_.size() >= blocks_kept_) {
        const auto used_longest_ago = std::min_element(blocks_.begin(), blocks_.end(), [](const Block& a, const Block& b) {
            return a.used < b.used;
        });
        blocks_.erase(used_longest_ago);
    }

    Block made;
    made.index = block_index;
    made.rows.resize(kBlockRows);
    made.used = ++uses_;

    const auto at = std::lower_bound(blocks_.begin(), blocks_.end(), block_index, [](const Block& block, std::uint64_t index) {
        return block.index < index;
    });
    return *blocks_.insert(at, std::move(made));
}

RowsHere ViewMirror::ReadHeld(std::uint64_t first_row, std::size_t max_rows) {
    RowsHere here;
    here.state = state_;
    here.first_row = std::max(first_row, state_.first_row);
    if (here.first_row >= state_.end_row) return here;

    // One row fewer blocks than are kept, so that the rows of one read are
    // all still kept, and still marked as wanted, when it returns.
    const std::uint64_t most_at_once = (blocks_kept_ - 1) * kBlockRows;
    const std::uint64_t row_count = std::min({static_cast<std::uint64_t>(max_rows), state_.end_row - here.first_row, most_at_once});

    for (std::uint64_t row = here.first_row; row < here.first_row + row_count; ++row) {
        Block& block = FindOrMake(row / kBlockRows);
        block.used = ++uses_;

        const std::optional<Row>& held = block.rows[row % kBlockRows];
        if (!held) block.wanted = true;
        here.rows.push_back(held);
    }

    if (row_count == 0) return here;

    const bool took_in_the_end = here.first_row + row_count == state_.end_row;
    if (took_in_the_end) {
        read_since_asked_ = ReadSinceAsked::kTheEnd;
    } else if (read_since_asked_ == ReadSinceAsked::kNothing) {
        read_since_asked_ = ReadSinceAsked::kElsewhere;
    }

    return here;
}

Question ViewMirror::Ask() {
    // Whoever read the end since the last question is reading the end,
    // wherever else they read. Whoever read nothing is where they were.
    switch (read_since_asked_) {
        case ReadSinceAsked::kTheEnd:
            reads_the_end_ = true;
            break;
        case ReadSinceAsked::kElsewhere:
            reads_the_end_ = false;
            break;
        case ReadSinceAsked::kNothing:
            break;
    }
    read_since_asked_ = ReadSinceAsked::kNothing;

    Look look;
    look.asker = asker_;
    look.filter_serial = filter_serial_;
    look.filter = filter_;
    look.generation = far_generation_;
    look.rows = RowsWanted();
    look.rows_at_end = reads_the_end_ ? options_.rows_at_end : 0;
    look.rows_at_end_from = HoldsTheEnd() ? state_.end_row : 0;
    look.record_of = record_wanted_;
    look.row_of = line_wanted_;
    look.counts = counts_wanted_ ? Wanted::kYes : Wanted::kNo;
    look.streams = streams_wanted_ ? Wanted::kYes : Wanted::kNo;

    Question question;
    question.id = ++last_id_;
    question.what = std::move(look);

    asked_ = Asked{question.id, round_, record_wanted_, line_wanted_};
    return question;
}

std::vector<RowRange> ViewMirror::RowsWanted() const {
    // The block read last first: it is what is on the screen now.
    std::vector<const Block*> wanted;
    for (const Block& block : blocks_) {
        if (block.wanted) wanted.push_back(&block);
    }
    std::sort(wanted.begin(), wanted.end(), [](const Block* a, const Block* b) { return a->used > b->used; });

    std::vector<RowRange> ranges;
    std::size_t rows_asked = 0;
    for (const Block* block : wanted) {
        for (std::uint64_t offset = 0; offset < kBlockRows && rows_asked < options_.rows_asked_at_once; ++offset) {
            const std::uint64_t row = block->index * kBlockRows + offset;
            const bool is_in_view = row >= state_.first_row && row < state_.end_row;
            if (!is_in_view || block->rows[offset]) continue;

            const bool carries_on = !ranges.empty() && ranges.back().first_row + ranges.back().row_count == row;
            if (carries_on) {
                ++ranges.back().row_count;
            } else {
                ranges.push_back(RowRange{row, 1});
            }
            ++rows_asked;
        }
    }

    return ranges;
}

bool ViewMirror::HoldsTheEnd() const {
    const std::uint64_t at_end = std::min(options_.rows_at_end, state_.end_row - state_.first_row);

    for (std::uint64_t row = state_.end_row - at_end; row < state_.end_row; ++row) {
        const Block* block = Find(row / kBlockRows);
        if (block == nullptr || !block->rows[row % kBlockRows]) return false;
    }

    return true;
}

void ViewMirror::AskNow() { Accept(answer_now_(Ask())); }

Accepted ViewMirror::TakeSeen(const Seen& seen, const std::optional<Asked>& answered) {
    const bool is_asked = answered.has_value();

    if (seen.asker != asker_) return Accepted{};

    // A view that has a later filter than any this mirror asked for was left
    // so by whoever had this mirror's name before. Counting on from there is
    // what gets this mirror's filter applied.
    if (seen.filter_serial > filter_serial_) filter_serial_ = seen.filter_serial + 1;
    if (seen.filter_serial != filter_serial_) return Accepted{};
    if (seen.state.generation == 0 || seen.state.first_row > seen.state.end_row) return Accepted{};

    // Only the answer to the question on its way may bring another
    // generation: any other may be older than what is known.
    if (seen.state.generation != far_generation_) {
        if (!is_asked) return Accepted{};

        if (far_generation_ != 0) StartOver();
        far_generation_ = seen.state.generation;
    }
    TakeState(seen.state, is_asked);

    std::vector<std::uint64_t> arrived;
    for (const Row& row : seen.rows) {
        if (TakeRow(row)) arrived.push_back(row.row);
    }
    ForgetWantsThatAreMet();

    // The record that was asked about is answered, with a record or without.
    if (seen.record) TakeRecord(*seen.record);
    if (answered && answered->record_of == record_wanted_) record_wanted_.reset();

    // A line the view has not come to is asked about again; one that was
    // found is not, until somebody asks.
    if (seen.line) TakeLine(*seen.line);
    const bool is_found = line_ && line_wanted_ && line_->line == *line_wanted_;
    if (answered && is_found) line_wanted_.reset();

    if (seen.counts) TakeCounts(*seen.counts, is_asked);
    if (seen.streams && is_asked) TakeStreams(*seen.streams);

    Accepted accepted;
    accepted.rows_arrived = Ranges(std::move(arrived));
    return accepted;
}

void ViewMirror::TakeState(const ViewState& far, bool is_asked) {
    // A view only changes at its ends, and forward. A state that is behind
    // the one known is older, whenever it arrived.
    if (far.end_row < state_.end_row || far.first_row < state_.first_row) return;

    const bool says_more = far.end_row > state_.end_row || far.first_row > state_.first_row;
    if (!is_asked && !says_more) return;

    state_.first_row = far.first_row;
    state_.end_row = far.end_row;
    state_.caught_up = far.caught_up;

    // A record whose first rows have gone from the view is not the record
    // any more. It is asked about again when it is next read.
    if (record_ && record_->record.first_row < state_.first_row) record_.reset();
}

bool ViewMirror::TakeRow(const Row& row) {
    if (row.row < state_.first_row || row.row >= state_.end_row) return false;

    const std::uint64_t block_index = row.row / kBlockRows;
    const bool is_at_the_end = state_.end_row - row.row <= options_.rows_at_end;
    if (Find(block_index) == nullptr && !is_at_the_end) return false;

    std::optional<Row>& place = FindOrMake(block_index).rows[row.row % kBlockRows];
    if (place) return false;

    place = Kept(row, options_.max_row_bytes);
    return true;
}

void ViewMirror::ForgetWantsThatAreMet() {
    for (Block& block : blocks_) {
        if (!block.wanted) continue;

        bool lacks_a_row = false;
        for (std::uint64_t offset = 0; offset < kBlockRows; ++offset) {
            const std::uint64_t row = block.index * kBlockRows + offset;
            const bool is_in_view = row >= state_.first_row && row < state_.end_row;
            if (is_in_view && !block.rows[offset]) lacks_a_row = true;
        }
        block.wanted = lacks_a_row;
    }
}

void ViewMirror::TakeRecord(const RecordFound& found) {
    const RecordRows& record = found.record;
    const bool holds_the_row = found.row >= record.first_row && found.row - record.first_row < record.row_count;
    const bool is_in_view = record.first_row >= state_.first_row && found.row < state_.end_row;
    if (!holds_the_row || !is_in_view) return;

    record_ = found;
    record_->record.row_count = std::min(record.row_count, state_.end_row - record.first_row);
}

void ViewMirror::TakeLine(const LineFound& found) {
    // Only of the line being asked about, and no further than a view ends.
    const bool is_wanted = line_wanted_ && found.line == *line_wanted_;
    const bool is_the_one_held = line_ && found.line == line_->line;
    if ((!is_wanted && !is_the_one_held) || found.where.row > state_.end_row) return;

    line_ = found;
}

void ViewMirror::TakeCounts(const Counts& counts, bool is_asked) {
    if (counts.by_stream.size() > options_.max_streams) return;
    if (!is_asked && counts_ && !IsNotOlder(counts, *counts_)) return;

    counts_ = counts;
    if (is_asked) counts_wanted_ = false;
}

void ViewMirror::TakeStreams(const std::vector<StreamState>& streams) {
    if (streams.size() > options_.max_streams) return;

    const bool has_long_text = std::any_of(streams.begin(), streams.end(), [](const StreamState& stream) {
        return stream.name.size() > kMaxStreamTextBytes || stream.error.size() > kMaxStreamTextBytes;
    });
    if (has_long_text) return;

    streams_ = streams;
    streams_wanted_ = false;
}

}  // namespace taildex

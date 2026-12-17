// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// mirror.h - the end of an exchange that is beside whoever looks.
//
// WHAT IT IS. A ViewMirror stands for one view that is held somewhere else:
// in another process, on another machine, or in this one. It answers at once
// and never waits. It says where the view stands, as a session and a View do,
// and it gives rows. A row whose text it does not hold comes back empty and
// is asked for; when the text arrives, Accept() says so.
//
// HOW IT TALKS. It makes Questions and is given Answers (exchange.h). Taking
// them across is the caller's:
//
//   if (auto question = mirror.TakeQuestion()) send(*question);
//   ...
//   on an answer:   changed = mirror.Accept(answer);
//
// The caller calls TakeQuestion() at whatever pace it wants the view
// refreshed, a tick. One question is on its way at a time: until it is
// answered TakeQuestion() gives nothing.
//
// IT ONLY CHANGES AT ITS ENDS, as every view does, and reports a ViewState.
// The generation in that state is the mirror's own. It starts another when
// the filter is changed, which empties it at once without waiting to hear
// from the other end, and when the view at the other end turns out to be of
// another generation.
//
// WHAT IT KEEPS. The text of the rows that were read last, up to
// MirrorOptions::rows_kept of them, and nothing of the rest of the view. So
// it costs the same for a view of a hundred rows and of a hundred million.
//
// WHAT IT ASKS FOR. What was looked at: the rows that were read and are not
// held, the record a row is in, the row a line is, the counts, the streams. While the end of
// the view is being read, it also asks for the rows at the end wherever the
// end is by then, so that whoever follows a growing view receives new rows
// along with the news of them and sees no empty ones. It says when it holds
// the end it knows, and is then sent only what has come since.
//
// The end is being read from the moment a read takes in the view's last row
// until a question is asked after reads that all stopped short of it. A list
// that sits at the end and reads nothing, because nothing is new, is still
// reading the end.
//
// WHEN THINGS GO WRONG ON THE WAY.
//
//   No answer comes.
//       After MirrorOptions::rounds_before_asking_again calls of
//       TakeQuestion() the question is given up and another is made, which
//       asks for everything still wanted. A caller that knows a question was
//       lost says so with Lost() and need not wait that long.
//   An answer comes that is not to the question on its way: one given up, or
//   the same one twice.
//       If it is of the filter and the generation the mirror has, its rows
//       are taken and it may move the end of the view forward; rows of a
//       generation do not change. It cannot start another generation. Only
//       the answer to the question on its way does that.
//   The question on its way is refused.
//       The other end has no view for this mirror with the filter it wants.
//       The mirror empties, in another generation, and WhyRefused() says why
//       until an answer to a later question comes. It goes on asking.
//   An answer carries what was not asked for, or what cannot be.
//       Rows outside the view, and rows that are neither kept nor at its end,
//       are left out. A row larger than MirrorOptions::max_row_bytes is kept
//       as a row that says so and has no text. A state whose first row is
//       past its end is not taken.
//
// IN ONE PROCESS a mirror can be given the means to have a question answered
// at once (AnswerNow). Then a row that is read and not held is fetched before
// Rows() returns, and nothing is ever empty. Refreshing where the view stands
// is still done by TakeQuestion() and Accept(), once a tick.
//
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <vector>

#include "taildex/exchange.h"
#include "taildex/rows.h"

namespace taildex {

struct MirrorOptions {
    // How many rows it keeps the text of. In blocks of 64, and never fewer
    // than four blocks.
    std::size_t rows_kept = 1024;
    // How many rows one question asks for at most, besides those at the end.
    std::size_t rows_asked_at_once = 256;
    // How many rows at the end of the view are asked for while the end is
    // being read.
    std::uint64_t rows_at_end = 128;
    // How many calls of TakeQuestion() a question may go unanswered before
    // another is made.
    std::uint32_t rounds_before_asking_again = 30;
    // The most a row may hold in its text, name and error together.
    std::size_t max_row_bytes = 128 * 1024;
    // The most streams it takes a list of.
    std::size_t max_streams = 4096;
    // The most it keeps of what a refusal says of why, in bytes.
    std::size_t max_refusal_detail_bytes = 1024;
};

struct RowsHere {
    // The mirror as it was when the rows were read.
    ViewState state;
    // The generation asked for is not the mirror's any more. No rows.
    bool stale = false;
    // The number of the first row in `rows`.
    std::uint64_t first_row = 0;
    // One for each row, in order. Nothing where the text has not arrived.
    std::vector<std::optional<Row>> rows;
};

// What an answer changed, besides where the view stands.
struct Accepted {
    // Rows of the mirror's generation whose text arrived, in order.
    std::vector<RowRange> rows_arrived;
};

// Has a question answered before it returns.
using AnswerNow = std::function<Answer(const Question&)>;

class ViewMirror {
 public:
    // `asker` is this mirror's name at the other end; no two mirrors of one
    // responder may have the same. See exchange.h.
    explicit ViewMirror(AskerId asker);
    ViewMirror(AskerId asker, const MirrorOptions& options);
    // A mirror whose other end is in this process.
    ViewMirror(AskerId asker, const MirrorOptions& options, AnswerNow answer_now);

    ViewMirror(const ViewMirror&) = delete;
    ViewMirror& operator=(const ViewMirror&) = delete;

    // Another filter: a new generation, empty until the other end is heard.
    void SetFilter(Filter filter);

    [[nodiscard]] ViewState State() const;

    // Up to `max_rows` rows of generation `generation` from `first_row` on:
    // fewer when the view ends first, and never more than the mirror keeps.
    [[nodiscard]] RowsHere Rows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows);

    // The record `row` is in, as last heard; nothing until it is. The last
    // record of a view may have grown since.
    [[nodiscard]] std::optional<RecordRows> RecordOf(std::uint64_t generation, std::uint64_t row);

    // Where a line of a stream is in the view, as last heard; nothing until
    // it is, and nothing while the other end's view has not come to the line.
    // One line at a time: asking about another forgets the answer about this
    // one. A view that starts over forgets it too, and is asked again by
    // whoever calls this again, which is how the line a list was showing is
    // found in the view a new filter made.
    [[nodiscard]] std::optional<RowOfLine> RowOf(std::uint64_t generation, const LineOfStream& line);

    // The session's counts and streams as last heard; nothing until they are.
    // Reading them asks for them again.
    [[nodiscard]] std::optional<Counts> CountsSoFar();
    [[nodiscard]] std::optional<std::vector<StreamState>> Streams();

    // The next question to send, or nothing while one is on its way.
    [[nodiscard]] std::optional<Question> TakeQuestion();

    // The question with this id will not be answered.
    void Lost(std::uint64_t question_id);

    Accepted Accept(const Answer& answer);

    // The question that tells the other end this mirror is going. After it
    // the mirror asks nothing.
    [[nodiscard]] Question Leaving();

    // Rows were read that are not held, and no question is on its way: a
    // caller that would rather not wait for its next tick can ask now.
    [[nodiscard]] bool WantsToAsk() const;

    // Why the other end would not answer the last question, if it would not.
    [[nodiscard]] std::optional<Refused> WhyRefused() const;

    // How many calls of TakeQuestion() there have been since an answer to
    // one of them last came. Large when the other end cannot be reached.
    [[nodiscard]] std::uint64_t RoundsSinceAnswer() const;

    // The bytes the mirror holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    struct Block {
        // Which block of 64 rows it is.
        std::uint64_t index = 0;
        std::vector<std::optional<Row>> rows;
        // When it was last read or filled; a larger number is later.
        std::uint64_t used = 0;
        // A row of it was read and was not held.
        bool wanted = false;
    };

    // What was read since the last question.
    enum class ReadSinceAsked {
        kNothing,
        // Rows, in reads that all stopped short of the view's last row.
        kElsewhere,
        // The view's last row, whatever else.
        kTheEnd,
    };

    // The question on its way.
    struct Asked {
        std::uint64_t id = 0;
        // The round it was asked in.
        std::uint64_t round = 0;
        // The row it asked the record of.
        std::optional<std::uint64_t> record_of;
        // The line it asked the row of.
        std::optional<LineOfStream> row_of;
    };

    void StartOver();
    [[nodiscard]] const Block* Find(std::uint64_t block_index) const;
    // The block, made and put in place of the one used longest ago if need be.
    [[nodiscard]] Block& FindOrMake(std::uint64_t block_index);
    // Reads what is held, and marks what is not as wanted.
    [[nodiscard]] RowsHere ReadHeld(std::uint64_t first_row, std::size_t max_rows);
    [[nodiscard]] Question Ask();
    [[nodiscard]] std::vector<RowRange> RowsWanted() const;
    // Every row that would be asked for at the end is held.
    [[nodiscard]] bool HoldsTheEnd() const;
    // Asks and takes the answer at once. Only with an AnswerNow.
    void AskNow();

    // `answered` is the question on its way, when `seen` is the answer to it.
    [[nodiscard]] Accepted TakeSeen(const Seen& seen, const std::optional<Asked>& answered);
    // The question on its way was refused.
    void TakeRefusal(const Refused& refused);
    void TakeState(const ViewState& far, bool is_asked);
    // True when the row was put in a place that held none.
    [[nodiscard]] bool TakeRow(const Row& row);
    // Blocks that lack no row of the view any more are not wanted.
    void ForgetWantsThatAreMet();
    void TakeRecord(const RecordFound& found);
    void TakeLine(const LineFound& found);
    void TakeCounts(const Counts& counts, bool is_asked);
    void TakeStreams(const std::vector<StreamState>& streams);

    AskerId asker_ = 0;
    MirrorOptions options_;
    AnswerNow answer_now_;
    std::size_t blocks_kept_ = 0;

    Filter filter_;
    std::uint64_t filter_serial_ = 1;

    // Where the mirror stands, in its own generations.
    ViewState state_;
    // The generation at the other end that state_ is of; zero until heard.
    std::uint64_t far_generation_ = 0;

    std::vector<Block> blocks_;
    std::uint64_t uses_ = 0;
    // The end of the view is being read; see the top of this file.
    bool reads_the_end_ = true;
    ReadSinceAsked read_since_asked_ = ReadSinceAsked::kNothing;

    std::optional<std::uint64_t> record_wanted_;
    std::optional<RecordFound> record_;
    std::optional<LineOfStream> line_wanted_;
    std::optional<LineFound> line_;
    bool counts_wanted_ = false;
    std::optional<Counts> counts_;
    bool streams_wanted_ = false;
    std::optional<std::vector<StreamState>> streams_;

    std::uint64_t round_ = 0;
    std::uint64_t last_id_ = 0;
    std::optional<Asked> asked_;
    std::uint64_t rounds_since_answer_ = 0;
    std::optional<Refused> refused_;
    bool left_ = false;
};

}  // namespace taildex

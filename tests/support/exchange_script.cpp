// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "support/exchange_script.h"

#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include "support/bad_wire.h"
#include "support/letter_levels.h"
#include "support/test_matchers.h"
#include "taildex/exchange.h"
#include "taildex/format.h"
#include "taildex/memory_source.h"
#include "taildex/mirror.h"
#include "taildex/responder.h"
#include "taildex/session.h"
#include "taildex/view.h"

namespace taildex::testing {
namespace {


constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
constexpr std::uint64_t kNoRow = std::numeric_limits<std::uint64_t>::max();

constexpr AskerId kAsker = 7;
constexpr AskerId kFirstStranger = 100;
constexpr std::size_t kStrangers = 3;

// The script, a byte at a time. Zeros once it has run out.
class Bytes {
 public:
    explicit Bytes(std::string_view script) : script_(script) {}

    [[nodiscard]] bool IsDone() const { return at_ >= script_.size(); }

    std::uint8_t Next() {
        if (IsDone()) return 0;

        return static_cast<std::uint8_t>(script_[at_++]);
    }

 private:
    std::string_view script_;
    std::size_t at_ = 0;
};

Filter OnlyErrors() {
    Filter filter;
    filter.levels.fill(false);
    filter.levels[LevelIndex(Level::kError)] = true;
    return filter;
}

Filter WithAlpha() {
    Filter filter;
    filter.words = {"alpha"};
    return filter;
}

Filter ErrorsOfTheFirstStream() {
    Filter filter = OnlyErrors();
    filter.streams_left_out = {1};
    return filter;
}

Filter WithMatcher(std::string name, std::string argument) {
    Filter filter;
    filter.matcher = std::move(name);
    filter.matcher_argument = std::move(argument);
    return filter;
}

// The two streams' names, which a filter may choose by.
constexpr std::array<const char*, 2> kStreamNames = {"first", "second"};

Filter OnlyTheSecondByName() {
    Filter filter;
    filter.names_are = taildex::StreamNames::kOnly;
    filter.stream_names = {kStreamNames[1]};
    return filter;
}

Filter ErrorsNotOfTheFirstByName() {
    Filter filter = OnlyErrors();
    filter.stream_names = {kStreamNames[0]};
    return filter;
}

// The filters in play. The last two cannot be applied: a matcher nobody gave
// the session, and an argument its matcher does not take.
constexpr std::size_t kFilterCount = 10;

std::array<Filter, kFilterCount> Filters() {
    return {
        Filter{},
        OnlyErrors(),
        WithAlpha(),
        ErrorsOfTheFirstStream(),
        OnlyTheSecondByName(),
        ErrorsNotOfTheFirstByName(),
        WithMatcher("has", "alpha"),
        WithMatcher("lines", "2"),
        WithMatcher("nobody gave this", "x"),
        WithMatcher("lines", "many"),
    };
}

// Everything a row says, as one string.
std::string Described(const Row& row) {
    return std::to_string(row.stream) + ":" + std::to_string(row.line) + ":" +
           std::to_string(static_cast<int>(row.level)) + (row.starts_record ? ":first:" : ":more:") +
           (row.cut ? "cut:" : "whole:") + row.text + "|" + row.name + "|" + row.error;
}

// One of a few numbers that sit at the edges of what a row number can be.
std::uint64_t AwkwardNumber(std::uint8_t pick, std::uint64_t end_row) {
    switch (pick % 6) {
        case 0:
            return 0;
        case 1:
            return pick;
        case 2:
            return end_row;
        case 3:
            return end_row > 0 ? end_row - 1 : 0;
        case 4:
            return kNoRow;
        case 5:
            return kNoRow - pick;
    }

    return 0;
}

// ---------------------------------------------------------------- a mirror
// and the view it mirrors

class ExchangeRun {
 public:
    ExchangeRun()
        : filters_(Filters()),
          responder_(session_, FarOptions()),
          wire_(responder_),
          mirror_(std::make_unique<ViewMirror>(kAsker, NearOptions())) {
        for (std::size_t stream = 0; stream < sources_.size(); ++stream) {
            StreamOptions options;
            options.format = std::make_shared<LetterLevels>();
            auto owned = std::make_unique<MemorySource>("");
            sources_[stream] = owned.get();
            session_.AddStream(kStreamNames[stream], std::move(owned), std::move(options));
        }

        AddTestMatchers(session_);

        for (std::size_t filter = 0; filter < filters_.size(); ++filter) {
            oracles_[filter] = std::make_unique<View>(session_, filters_[filter]);
        }
        shown_ = mirror_->State();
    }

    std::string Run(std::string_view script) {
        Bytes bytes(script);
        while (!bytes.IsDone() && failure_.empty()) {
            Step(bytes);
            CheckTheEnds();
        }
        if (failure_.empty()) Settle();

        return failure_;
    }

 private:
    static ResponderOptions FarOptions() {
        ResponderOptions options;
        options.max_views = 1 + kStrangers;
        options.max_rows_per_answer = 40;
        options.max_text_bytes_per_answer = 600;
        return options;
    }

    static MirrorOptions NearOptions() {
        MirrorOptions options;
        options.rows_kept = 256;
        options.rows_asked_at_once = 48;
        options.rows_at_end = 16;
        options.rounds_before_asking_again = 3;
        return options;
    }

    void Fail(const std::string& what) {
        if (failure_.empty()) failure_ = what;
    }

    void Step(Bytes& bytes) {
        const std::uint8_t what = bytes.Next();
        switch (what % 16) {
            case 0:
            case 1:
            case 2:
                return Write(bytes);
            case 3:
                return CutOrReplace(bytes);
            case 4:
            case 5:
                return Drive(bytes.Next(), bytes.Next());
            case 6:
                return ChangeFilter(bytes.Next());
            case 7:
            case 8:
                return Read(bytes);
            case 9:
            case 10:
                return AskAQuestion();
            case 11:
                return DeliverAQuestion(bytes.Next(), bytes.Next() % 4 == 0 ? Again::kYes : Again::kNo);
            case 12:
                return DeliverAnAnswer(bytes.Next(), bytes.Next() % 4 == 0 ? Again::kYes : Again::kNo);
            case 13:
                return Lose(bytes);
            case 14:
                return DropReplaceOrReadTheRest(bytes);
            case 15:
                return AskAsAStranger(bytes);
        }
    }

    void DropReplaceOrReadTheRest(Bytes& bytes) {
        const std::uint8_t pick = bytes.Next();
        if (pick % 8 == 0) return responder_.Drop(kAsker);
        if (pick % 8 == 1) return ReplaceTheMirror(bytes.Next());

        ReadTheRest(bytes);
    }

    // Whoever was looking goes, and somebody else takes the name: a mirror
    // that counts its questions and its filters from the start again, and
    // may be handed answers that were on their way to the one before it.
    void ReplaceTheMirror(std::uint8_t pick) {
        mirror_ = std::make_unique<ViewMirror>(kAsker, NearOptions());
        filter_ = 0;
        if (pick % 2 == 0) ChangeFilter(pick / 2);

        shown_ = mirror_->State();
        given_.clear();
    }

    void Write(Bytes& bytes) {
        const std::uint8_t pick = bytes.Next();
        static constexpr std::array<const char*, 4> kBeginnings = {"E ", "I ", "W ", "  under "};
        static constexpr std::array<const char*, 3> kWords = {"", " alpha", " beta"};

        const std::string line =
            std::string(kBeginnings[pick % 4]) + "n" + std::to_string(++lines_written_) + kWords[(pick / 4) % 3] + "\n";
        sources_[(pick / 16) % 2]->Append(line);
    }

    void CutOrReplace(Bytes& bytes) {
        const std::uint8_t pick = bytes.Next();
        MemorySource& source = *sources_[pick % 2];
        if (pick % 4 < 2) {
            source.Truncate(pick / 4 % 12);
        } else {
            source.Replace("E fresh n" + std::to_string(++lines_written_) + " alpha\n");
        }
    }

    // The responder is driven, and the views the mirror is held against are
    // brought up to where the session now is.
    void Drive(std::size_t poll_bytes, std::size_t view_units) {
        responder_.Drive(DriveBudget{poll_bytes, view_units});

        for (const std::unique_ptr<View>& oracle : oracles_) oracle->Advance(kNoBudget);
        NoteWhatTheViewsHave();
    }

    void NoteWhatTheViewsHave() {
        for (const std::unique_ptr<View>& oracle : oracles_) {
            const RowsRead read = oracle->ReadRows(oracle->State().generation, 0, kNoBudget);
            for (const Row& row : read.rows) ever_at_[row.row].insert(Described(row));
        }
    }

    // A row's text is read from its stream when the row is asked for. A
    // stream that was cut short since the session last looked gives what is
    // left of the line, until the next poll finds the stream changed and
    // starts another generation. So what the views have is noted again at
    // the moment a question is answered.
    void DeliverAQuestion(std::size_t place, Again again) {
        NoteWhatTheViewsHave();
        wire_.DeliverQuestion(place, again);
    }

    void ChangeFilter(std::uint8_t pick) {
        filter_ = pick % filters_.size();
        mirror_->SetFilter(filters_[filter_]);
    }

    void Read(Bytes& bytes) {
        const ViewState state = mirror_->State();
        const std::uint64_t rows = state.end_row - state.first_row;
        const std::uint64_t first_row = state.first_row + (bytes.Next() * 7ULL) % (rows + 1);
        const std::size_t max_rows = bytes.Next() % 80;

        // Now and then, of a generation that is gone.
        if (max_rows == 79) {
            const RowsHere gone = mirror_->Rows(state.generation - 1, first_row, max_rows);
            if (!gone.stale || !gone.rows.empty()) Fail("rows of a generation that is gone were given");
            return;
        }

        // Now and then, where a line is instead of what a row says.
        if (max_rows == 78) return AskWhereALineIs(taildex::LineOfStream{static_cast<taildex::StreamId>(first_row % 2), first_row / 2});

        CheckRows(mirror_->Rows(state.generation, first_row, max_rows), first_row, max_rows);
    }

    // What the mirror says of where a line is must be so of the rows it
    // holds: a line it places in the view is the line of the row it names,
    // and no place is past the view's end.
    void AskWhereALineIs(const taildex::LineOfStream& line) {
        const ViewState state = mirror_->State();
        const std::optional<taildex::RowOfLine> where = mirror_->RowOf(state.generation, line);
        if (!where) return;

        if (where->row > state.end_row) return Fail("a line was placed past the view's end");
        if (!where->is_in_view) return;
        if (where->row >= state.end_row) return Fail("a line said to be in the view was placed at its end");

        const RowsHere here = mirror_->Rows(state.generation, where->row, 1);
        if (here.rows.empty() || !here.rows.front()) return;

        const Row& row = *here.rows.front();
        if (row.stream != line.stream || row.line != line.line) Fail("a line was placed at the row of another line");
    }

    void CheckRows(const RowsHere& here, std::uint64_t first_row, std::size_t max_rows) {
        if (here.stale) return Fail("the mirror's own generation was called stale");
        if (here.rows.size() > max_rows) return Fail("more rows were given than asked for");
        if (here.first_row != std::max(first_row, here.state.first_row)) return Fail("rows begin at another row than asked");
        if (here.first_row + here.rows.size() > here.state.end_row) return Fail("rows past the end were given");

        for (std::size_t at = 0; at < here.rows.size(); ++at) {
            if (!here.rows[at]) continue;

            const std::uint64_t row = here.first_row + at;
            const std::string described = Described(*here.rows[at]);
            if (here.rows[at]->row != row) return Fail("a row carries another row's number");
            if (ever_at_[row].count(described) == 0) return Fail("a row no view ever had at that number: " + described);

            const auto given_before = given_.find(row);
            if (given_before != given_.end() && given_before->second != described) {
                return Fail("a row read differently within one generation");
            }
            given_[row] = described;
        }
    }

    void AskAQuestion() {
        if (std::optional<Question> question = mirror_->TakeQuestion()) wire_.Send(std::move(*question));
    }

    void DeliverAnAnswer(std::size_t place, Again again) {
        const std::optional<Answer> answer = wire_.DeliverAnswer(place, again);
        if (!answer) return;

        CheckArrived(mirror_->Accept(*answer));
    }

    // The rows that are said to have arrived are in the view, in order.
    void CheckArrived(const Accepted& accepted) {
        const ViewState state = mirror_->State();
        std::uint64_t end_of_last = 0;
        for (const RowRange& range : accepted.rows_arrived) {
            if (range.row_count == 0) return Fail("an empty range of rows arrived");
            if (range.first_row < end_of_last) return Fail("the rows that arrived are not in order");
            if (range.first_row < state.first_row || range.first_row + range.row_count > state.end_row) {
                return Fail("rows outside the view arrived");
            }
            end_of_last = range.first_row + range.row_count;
        }
    }

    void Lose(Bytes& bytes) {
        const std::uint8_t pick = bytes.Next();
        if (pick % 2 == 0) return wire_.LoseAnswer(pick / 2);

        // Half the time the asker is told, as by a request that failed.
        const std::optional<std::uint64_t> lost = wire_.LoseQuestion(pick / 2);
        if (lost && pick % 4 == 1) mirror_->Lost(*lost);
    }

    // The record of a row, the counts and the streams, read through the
    // mirror.
    void ReadTheRest(Bytes& bytes) {
        const ViewState state = mirror_->State();
        const std::uint64_t row = state.first_row + bytes.Next();

        const std::optional<RecordRows> record = mirror_->RecordOf(state.generation, row);
        if (record) {
            const bool holds_the_row = row >= record->first_row && row - record->first_row < record->row_count;
            if (!holds_the_row) Fail("the record given for a row does not hold it");
            if (row >= state.end_row) Fail("a record was given for a row outside the view");
        }

        const std::optional<Counts> counts = mirror_->CountsSoFar();
        if (counts && counts->by_stream.size() > sources_.size()) Fail("counts of streams that do not exist");

        const std::optional<std::vector<StreamState>> streams = mirror_->Streams();
        if (streams && streams->size() != sources_.size()) Fail("the streams are not the session's");
    }

    // Somebody else asks the responder, and asks for anything.
    void AskAsAStranger(Bytes& bytes) {
        const AskerId asker = kFirstStranger + bytes.Next() % kStrangers;
        const ViewState known = strangers_[asker];

        Look look;
        look.asker = asker;
        look.filter_serial = bytes.Next() % 4;
        look.filter = filters_[bytes.Next() % filters_.size()];
        look.generation = bytes.Next() % 4 == 0 ? known.generation + 1 : known.generation;
        for (int range = bytes.Next() % 4; range > 0; --range) {
            look.rows.push_back(RowRange{AwkwardNumber(bytes.Next(), known.end_row), AwkwardNumber(bytes.Next(), known.end_row)});
        }
        look.rows_at_end = AwkwardNumber(bytes.Next(), known.end_row);
        look.rows_at_end_from = bytes.Next() % 2 == 0 ? AwkwardNumber(bytes.Next(), known.end_row) : 0;
        if (bytes.Next() % 2 == 0) look.record_of = AwkwardNumber(bytes.Next(), known.end_row);
        look.counts = bytes.Next() % 2 == 0 ? Wanted::kYes : Wanted::kNo;
        look.streams = bytes.Next() % 2 == 0 ? Wanted::kYes : Wanted::kNo;

        Question question;
        question.id = bytes.Next();
        question.protocol = bytes.Next() % 8 == 0 ? kProtocol + 1 : kProtocol;
        question.what = look;

        const Answer answer = responder_.Reply(question);
        CheckAnswer(question, look, answer);
    }

    void CheckAnswer(const Question& question, const Look& look, const Answer& answer) {
        if (answer.id != question.id) return Fail("an answer has another id than its question");

        if (question.protocol != kProtocol) {
            const Refused* refused = std::get_if<Refused>(&answer.what);
            if (refused == nullptr || refused->why != Refusal::kUnknownProtocol) Fail("another protocol was not refused");
            return;
        }

        // A filter that cannot be applied may be refused, for what it is. It
        // may also be answered: an older question's filter is left alone.
        if (const Refused* refused = std::get_if<Refused>(&answer.what)) {
            const std::optional<FilterProblem> problem = session_.ProblemWith(look.filter);
            if (!problem) return Fail("a question that should be answered was not");

            const Refusal wanted =
                problem->fault == FilterFault::kUnknownMatcher ? Refusal::kUnknownMatcher : Refusal::kBadMatcherArgument;
            if (refused->why != wanted) Fail("a filter that cannot be applied was refused for something else");
            return;
        }

        const Seen* seen = std::get_if<Seen>(&answer.what);
        if (seen == nullptr) return Fail("a question that should be answered was not");
        if (seen->asker != look.asker) return Fail("an answer is for another asker");
        if (seen->state.first_row > seen->state.end_row) return Fail("an answer's view begins after its end");
        strangers_[look.asker] = seen->state;

        const ResponderOptions limits = FarOptions();
        if (seen->rows.size() > limits.max_rows_per_answer) return Fail("an answer has more rows than it may");

        std::set<std::uint64_t> rows;
        std::size_t text_bytes_before_last = 0;
        for (const Row& row : seen->rows) {
            if (text_bytes_before_last >= limits.max_text_bytes_per_answer) return Fail("an answer went on past its text limit");
            if (row.row < seen->state.first_row || row.row >= seen->state.end_row) return Fail("an answer has a row outside its view");
            if (!rows.insert(row.row).second) return Fail("an answer has a row twice");
            if (!WasAskedFor(look, seen->state, row.row)) return Fail("an answer has a row nobody asked for");

            text_bytes_before_last += row.text.size();
        }

        if (seen->record) {
            const RecordRows& record = seen->record->record;
            const bool was_asked = look.record_of && *look.record_of == seen->record->row;
            const bool holds_the_row = seen->record->row >= record.first_row && seen->record->row - record.first_row < record.row_count;
            if (!was_asked || !holds_the_row) return Fail("an answer's record is not the one asked about");
            if (look.generation != seen->state.generation) return Fail("a record was given for a row of another generation");
        }

        if (seen->counts.has_value() != (look.counts == Wanted::kYes)) return Fail("counts were given unasked, or not given");
        if (seen->streams.has_value() != (look.streams == Wanted::kYes)) return Fail("streams were given unasked, or not given");
    }

    static bool WasAskedFor(const Look& look, const ViewState& state, std::uint64_t row) {
        const bool is_at_the_end = state.end_row - row <= look.rows_at_end;
        if (look.generation != state.generation) return is_at_the_end;
        if (is_at_the_end && row >= look.rows_at_end_from) return true;

        return std::any_of(look.rows.begin(), look.rows.end(), [row](const RowRange& range) {
            return row >= range.first_row && row - range.first_row < range.row_count;
        });
    }

    // A view only changes at its ends.
    void CheckTheEnds() {
        const ViewState state = mirror_->State();
        if (state.generation < shown_.generation) Fail("the mirror went back to an earlier generation");
        if (state.first_row > state.end_row) Fail("the mirror begins after its end");

        if (state.generation != shown_.generation) {
            given_.clear();
        } else if (state.end_row < shown_.end_row || state.first_row < shown_.first_row) {
            Fail("the mirror's end moved back within a generation");
        }
        shown_ = state;

        if (mirror_->MemoryBytes() > 1024 * 1024) Fail("the mirror holds more than its rows can account for");
    }

    // One round on a wire that behaves: what is on its way arrives, the
    // responder is driven, and the mirror asks again.
    void GoodRound() {
        Drive(kNoBudget, kNoBudget);

        for (const Answer& answer : wire_.DeliverEverything()) CheckArrived(mirror_->Accept(answer));
        AskAQuestion();
        CheckTheEnds();
    }

    // The wire behaves from here on. Once all is quiet the mirror is the view.
    void Settle() {
        for (int round = 0; round < 24 && failure_.empty(); ++round) GoodRound();

        View& oracle = *oracles_[filter_];
        const std::vector<Row> expected = oracle.ReadRows(oracle.State().generation, 0, kNoBudget).rows;
        const ViewState state = mirror_->State();

        // A filter that cannot be applied is refused, for the reason a view
        // gives, and the mirror shows nothing.
        const std::optional<Refused> refused = mirror_->WhyRefused();
        if (const std::optional<FilterProblem> problem = oracle.Problem()) {
            const Refusal wanted =
                problem->fault == FilterFault::kUnknownMatcher ? Refusal::kUnknownMatcher : Refusal::kBadMatcherArgument;
            if (!refused || refused->why != wanted) return Fail("once quiet, a filter that cannot be applied was not refused for what it is");
            if (refused->detail != problem->detail) return Fail("once quiet, a refusal does not say what the matcher said");
            if (state.end_row != state.first_row) return Fail("once quiet, a mirror whose filter was refused has rows");
            return;
        }
        if (refused) return Fail("once quiet, the mirror is refused a filter that can be applied");
        if (state.end_row - state.first_row != expected.size()) {
            return Fail("once quiet, the mirror has " + std::to_string(state.end_row - state.first_row) + " rows and the view " +
                        std::to_string(expected.size()));
        }
        if (state.caught_up != oracle.State().caught_up) return Fail("once quiet, the mirror and the view differ on being caught up");

        constexpr std::size_t kRowsAtATime = 40;
        for (std::uint64_t first_row = 0; first_row < expected.size() && failure_.empty(); first_row += kRowsAtATime) {
            CheckAgainst(expected, state.generation, first_row, kRowsAtATime);
        }
    }

    // Reads rows through the mirror until they are all there, and holds them
    // to the view's.
    void CheckAgainst(const std::vector<Row>& expected, std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) {
        RowsHere here = mirror_->Rows(generation, first_row, max_rows);
        for (int round = 0; round < 24 && IsLacking(here); ++round) {
            GoodRound();
            here = mirror_->Rows(generation, first_row, max_rows);
        }
        if (here.stale) return Fail("once quiet, the mirror started another generation");
        if (IsLacking(here)) return Fail("once quiet, rows that were read never arrived");
        CheckRows(here, first_row, max_rows);

        for (std::size_t at = 0; at < here.rows.size() && failure_.empty(); ++at) {
            const Row& wanted = expected[first_row + at];
            if (Described(*here.rows[at]) != Described(wanted)) {
                Fail("once quiet, row " + std::to_string(first_row + at) + " is " + Described(*here.rows[at]) + " and the view's is " +
                     Described(wanted));
            }
        }
    }

    static bool IsLacking(const RowsHere& here) {
        return std::any_of(here.rows.begin(), here.rows.end(), [](const std::optional<Row>& row) { return !row.has_value(); });
    }

    std::array<Filter, kFilterCount> filters_;
    std::array<MemorySource*, 2> sources_ = {nullptr, nullptr};
    Session session_;
    // A view for each filter in play, on the same session: what the mirror is
    // held against.
    std::array<std::unique_ptr<View>, kFilterCount> oracles_;
    Responder responder_;
    BadWire wire_;
    std::unique_ptr<ViewMirror> mirror_;

    std::size_t filter_ = 0;
    std::uint64_t lines_written_ = 0;
    // Every row any of the views has had, by row number.
    std::map<std::uint64_t, std::set<std::string>> ever_at_;
    // The rows the mirror gave in the generation it is in.
    std::map<std::uint64_t, std::string> given_;
    ViewState shown_;
    // Where each stranger last heard its view stood.
    std::map<AskerId, ViewState> strangers_;
    std::string failure_;
};

// ------------------------------------------------------- a mirror told anything

class MirrorRun {
 public:
    MirrorRun() : mirror_(kAsker, Options()) { shown_ = mirror_.State(); }

    std::string Run(std::string_view script) {
        Bytes bytes(script);
        while (!bytes.IsDone() && failure_.empty()) {
            Step(bytes);
            CheckTheEnds();
        }

        return failure_;
    }

 private:
    static MirrorOptions Options() {
        MirrorOptions options;
        options.rows_kept = 256;
        options.rows_asked_at_once = 48;
        options.rows_at_end = 16;
        options.rounds_before_asking_again = 3;
        options.max_row_bytes = 64;
        options.max_streams = 4;
        options.max_refusal_detail_bytes = 100;
        return options;
    }

    void Fail(const std::string& what) {
        if (failure_.empty()) failure_ = what;
    }

    void Step(Bytes& bytes) {
        const std::uint8_t what = bytes.Next();
        switch (what % 8) {
            case 0:
            case 1:
            case 2:
                return Tell(bytes);
            case 3:
                return Ask();
            case 4:
            case 5:
                return Read(bytes);
            case 6:
                return ReadTheRest(bytes);
            case 7:
                return ChangeFilterOrGiveUp(bytes);
        }
    }

    // An answer made up from the script.
    void Tell(Bytes& bytes) {
        Seen seen;
        seen.asker = bytes.Next() % 8 == 0 ? kAsker + 1 : kAsker;
        seen.filter_serial = bytes.Next() % 8 == 0 ? filter_serial_ + 1 : filter_serial_;
        seen.state.generation = bytes.Next() % 4;
        seen.state.first_row = bytes.Next() % 16 == 0 ? AwkwardNumber(bytes.Next(), shown_.end_row) : 0;
        seen.state.end_row = bytes.Next() % 16 == 0 ? AwkwardNumber(bytes.Next(), shown_.end_row) : bytes.Next() * 3ULL;
        seen.state.caught_up = bytes.Next() % 2 == 0;

        for (int rows = bytes.Next() % 24; rows > 0; --rows) {
            Row row;
            row.row = bytes.Next() % 16 == 0 ? AwkwardNumber(bytes.Next(), seen.state.end_row) : bytes.Next() * 3ULL;
            row.level = static_cast<Level>(bytes.Next());
            row.text = std::string(bytes.Next() % 80, 'x') + std::to_string(row.row);
            row.name = std::string(bytes.Next() % 8, 'n');
            row.message_offset = bytes.Next();
            told_[row.row].insert(row.text);
            seen.rows.push_back(std::move(row));
        }

        if (bytes.Next() % 4 == 0) {
            RecordFound found;
            found.row = AwkwardNumber(bytes.Next(), seen.state.end_row);
            found.record.first_row = AwkwardNumber(bytes.Next(), seen.state.end_row);
            found.record.row_count = AwkwardNumber(bytes.Next(), seen.state.end_row);
            seen.record = found;
        }
        if (bytes.Next() % 4 == 0) {
            Counts counts;
            counts.generation = bytes.Next() % 4;
            counts.end_row = bytes.Next();
            counts.by_stream.assign(bytes.Next() % 8, 1);
            seen.counts = counts;
        }
        if (bytes.Next() % 4 == 0) {
            StreamState stream;
            stream.name = std::string(bytes.Next() % 2 == 0 ? 8 : 8000, 's');
            seen.streams = std::vector<StreamState>(bytes.Next() % 8, stream);
        }

        Answer answer;
        answer.protocol = bytes.Next() % 16 == 0 ? kProtocol + 1 : kProtocol;
        answer.id = bytes.Next() % 4 == 0 ? last_asked_ + 1 : last_asked_;
        const std::uint8_t kind = bytes.Next() % 16;
        if (kind == 0) {
            // With something said of why, of any length.
            answer.what = Refused{static_cast<Refusal>(bytes.Next()), std::string(std::size_t{bytes.Next()} * 16, 'x')};
        } else if (kind == 1) {
            answer.what = Left{kAsker};
        } else {
            answer.what = std::move(seen);
        }

        // A view said to have a later filter than the mirror ever asked for
        // was left so by whoever had its name before; the mirror counts on
        // from there.
        const Seen* told = std::get_if<Seen>(&answer.what);
        const bool is_heard = told != nullptr && answer.protocol == kProtocol && told->asker == kAsker;
        if (is_heard && told->filter_serial > filter_serial_) filter_serial_ = told->filter_serial + 1;

        CheckArrived(mirror_.Accept(answer));
    }

    void CheckArrived(const Accepted& accepted) {
        const ViewState state = mirror_.State();
        std::uint64_t end_of_last = 0;
        for (const RowRange& range : accepted.rows_arrived) {
            if (range.row_count == 0) return Fail("an empty range of rows arrived");
            if (range.first_row < end_of_last) return Fail("the rows that arrived are not in order");
            if (range.first_row < state.first_row || range.row_count > state.end_row - range.first_row) {
                return Fail("rows outside the view arrived");
            }
            end_of_last = range.first_row + range.row_count;
        }
    }

    // The mirror's next question, held to what a question may ask.
    void Ask() {
        const ViewState state = mirror_.State();
        const std::optional<Question> question = mirror_.TakeQuestion();
        if (!question) return;

        const Look* look = std::get_if<Look>(&question->what);
        if (look == nullptr) return Fail("a mirror that has not left asked something other than a Look");
        if (question->id <= last_asked_) return Fail("a question's id was used before");
        last_asked_ = question->id;

        if (look->asker != kAsker || look->filter_serial != filter_serial_) return Fail("a question is not about the mirror's view");
        if (look->rows_at_end > Options().rows_at_end) return Fail("a question asks for more rows at the end than it may");
        if (look->rows_at_end_from != 0 && look->rows_at_end_from != state.end_row) {
            return Fail("a question says the asker holds an end that is not the view's");
        }

        std::uint64_t rows_asked = 0;
        for (const RowRange& range : look->rows) {
            if (range.row_count == 0) return Fail("a question asks for an empty range");
            if (range.first_row < state.first_row || range.row_count > state.end_row - range.first_row) {
                return Fail("a question asks for rows outside the view");
            }
            rows_asked += range.row_count;
        }
        if (rows_asked > Options().rows_asked_at_once) Fail("a question asks for more rows than it may");
    }

    void Read(Bytes& bytes) {
        const ViewState state = mirror_.State();
        const std::uint64_t first_row = bytes.Next() % 8 == 0 ? AwkwardNumber(bytes.Next(), state.end_row) : bytes.Next() * 3ULL;
        const std::size_t max_rows = bytes.Next() % 8 == 0 ? kNoBudget : bytes.Next();

        const RowsHere here = mirror_.Rows(state.generation, first_row, max_rows);
        if (here.stale) return Fail("the mirror's own generation was called stale");
        if (here.rows.size() > max_rows || here.rows.size() > Options().rows_kept) return Fail("more rows were given than may be");
        if (here.rows.size() > state.end_row - std::min(here.first_row, state.end_row)) return Fail("rows past the end were given");

        for (std::size_t at = 0; at < here.rows.size(); ++at) {
            if (!here.rows[at]) continue;

            const Row& row = *here.rows[at];
            if (row.row != here.first_row + at) return Fail("a row carries another row's number");
            if (row.text.size() + row.name.size() + row.error.size() > Options().max_row_bytes) return Fail("a row is larger than is kept");
            if (LevelIndex(row.level) >= kLevelCount) return Fail("a row has a level that is none");
            if (row.message_offset > row.text.size()) return Fail("a row's message begins past its text");

            // A row that was let go and told again may read differently: the
            // mirror cannot know. But it never makes a text up, and never
            // gives one row another's.
            const bool is_one_it_was_told = told_[row.row].count(row.text) > 0;
            const bool says_it_was_too_large = row.text.empty() && !row.error.empty();
            if (!is_one_it_was_told && !says_it_was_too_large) return Fail("a row reads as nothing it was told for that row");
        }
    }

    void ReadTheRest(Bytes& bytes) {
        const ViewState state = mirror_.State();
        const std::uint64_t row = AwkwardNumber(bytes.Next(), state.end_row);

        const std::optional<RecordRows> record = mirror_.RecordOf(state.generation, row);
        if (record) {
            const bool holds_the_row = row >= record->first_row && row - record->first_row < record->row_count;
            if (!holds_the_row || row >= state.end_row || record->first_row < state.first_row) {
                Fail("the record given for a row does not hold it, or is outside the view");
            }
        }

        const std::optional<Counts> counts = mirror_.CountsSoFar();
        if (counts && counts->by_stream.size() > Options().max_streams) Fail("counts of more streams than are taken");

        const std::optional<std::vector<StreamState>> streams = mirror_.Streams();
        if (streams && streams->size() > Options().max_streams) Fail("more streams than are taken");
        if (streams && !streams->empty() && streams->front().name.size() > 4096) Fail("a stream's name is longer than is taken");
    }

    void ChangeFilterOrGiveUp(Bytes& bytes) {
        const std::uint8_t pick = bytes.Next();
        if (pick % 4 == 0) {
            mirror_.SetFilter(Filter{});
            ++filter_serial_;
        } else {
            mirror_.Lost(last_asked_);
        }
    }

    void CheckTheEnds() {
        const ViewState state = mirror_.State();
        if (state.generation < shown_.generation) Fail("the mirror went back to an earlier generation");
        if (state.first_row > state.end_row) Fail("the mirror begins after its end");

        const bool is_the_same_generation = state.generation == shown_.generation;
        if (is_the_same_generation && (state.end_row < shown_.end_row || state.first_row < shown_.first_row)) {
            Fail("the mirror's end moved back within a generation");
        }
        shown_ = state;

        // 256 rows of at most 64 bytes, and what holds them.
        if (mirror_.MemoryBytes() > 512 * 1024) Fail("the mirror holds more than it said it would");

        const std::optional<Refused> refused = mirror_.WhyRefused();
        if (refused && refused->detail.size() > Options().max_refusal_detail_bytes) {
            Fail("the mirror kept more of a refusal than it said it would");
        }
    }

    ViewMirror mirror_;
    std::uint64_t filter_serial_ = 1;
    std::uint64_t last_asked_ = 0;
    // Every text an answer carried for a row, by row number.
    std::map<std::uint64_t, std::set<std::string>> told_;
    ViewState shown_;
    std::string failure_;
};

}  // namespace

std::string RunExchangeScript(std::string_view script) { return ExchangeRun().Run(script); }

std::string RunMirrorScript(std::string_view script) { return MirrorRun().Run(script); }

}  // namespace taildex::testing

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The mirror: the end of an exchange that is beside whoever looks. Most tests
// have a real responder at the other end and carry questions across by hand;
// the ones about what a wire can do wrong hand the mirror answers they made
// up. Streams are written in the letter format of support/letter_levels.h.
//
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "support/letter_levels.h"
#include "taildex/exchange.h"
#include "taildex/format.h"
#include "taildex/memory_source.h"
#include "taildex/mirror.h"
#include "taildex/responder.h"
#include "taildex/session.h"
#include "taildex/view.h"

using taildex::MemorySource;
using taildex::Level;
using taildex::Accepted;
using taildex::Answer;
using taildex::AskerId;
using taildex::Counts;
using taildex::DriveBudget;
using taildex::Filter;
using taildex::Leave;
using taildex::Look;
using taildex::MirrorOptions;
using taildex::Question;
using taildex::RecordRows;
using taildex::Refusal;
using taildex::Refused;
using taildex::Responder;
using taildex::Row;
using taildex::RowRange;
using taildex::RowsHere;
using taildex::Seen;
using taildex::Session;
using taildex::StreamOptions;
using taildex::StreamState;
using taildex::ViewMirror;
using taildex::ViewState;
using taildex::Wanted;

namespace {

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
constexpr AskerId kAsker = 7;

// Few rows at the end and few kept, so that tests reach the edges with a
// few hundred lines.
MirrorOptions SmallOptions() {
    MirrorOptions options;
    options.rows_kept = 256;
    options.rows_asked_at_once = 64;
    options.rows_at_end = 4;
    options.rounds_before_asking_again = 3;
    return options;
}

// A session over one stream, a responder on it, and a mirror of one of its
// views, with the test carrying questions and answers between them.
struct Ends {
    Ends() : Ends(SmallOptions()) {}

    explicit Ends(const MirrorOptions& options) : responder(session), mirror(kAsker, options) {
        StreamOptions stream_options;
        stream_options.format = std::make_shared<taildex::testing::LetterLevels>();
        auto owned = std::make_unique<MemorySource>("");
        source = owned.get();
        session.AddStream("stream", std::move(owned), std::move(stream_options));
    }

    void Write(const std::string& text) {
        source->Append(text);
        Drive();
    }

    void WriteLines(int count) {
        std::string text;
        for (int line = 0; line < count; ++line) text += "I line " + std::to_string(lines_written++) + "\n";
        Write(text);
    }

    void Drive() {
        responder.Drive(DriveBudget{kNoBudget, kNoBudget});
        responder.Drive(DriveBudget{kNoBudget, kNoBudget});
    }

    // The mirror asks, the responder answers, the mirror takes the answer.
    Accepted Exchange() {
        const std::optional<Question> question = mirror.TakeQuestion();
        REQUIRE(question.has_value());
        return mirror.Accept(responder.Reply(*question));
    }

    // The far side is driven and the mirror told, twice: once for the view to
    // exist, once for it to be known.
    void Settle() {
        Exchange();
        Drive();
        Exchange();
    }

    // The text of each row read, "-" where it has not arrived.
    std::vector<std::string> Read(std::uint64_t first_row, std::size_t max_rows) {
        std::vector<std::string> texts;
        for (const std::optional<Row>& row : mirror.Rows(mirror.State().generation, first_row, max_rows).rows) {
            texts.push_back(row ? row->text : "-");
        }

        return texts;
    }

    MemorySource* source = nullptr;
    Session session;
    Responder responder;
    ViewMirror mirror;
    int lines_written = 0;
};

using Lines = std::vector<std::string>;

const Look& LookIn(const Question& question) {
    REQUIRE(std::holds_alternative<Look>(question.what));
    return std::get<Look>(question.what);
}

Filter OnlyErrors() {
    Filter filter;
    filter.levels.fill(false);
    filter.levels[LevelIndex(Level::kError)] = true;
    return filter;
}

// An answer about the mirror's view as a test wants it to be.
Seen SeenOf(std::uint64_t generation, std::uint64_t end_row) {
    Seen seen;
    seen.asker = kAsker;
    seen.filter_serial = 1;
    seen.state.generation = generation;
    seen.state.end_row = end_row;
    return seen;
}

Row RowOf(std::uint64_t row, std::string text) {
    Row made;
    made.row = row;
    made.text = std::move(text);
    return made;
}

Answer AnswerTo(std::uint64_t id, Seen seen) {
    Answer answer;
    answer.id = id;
    answer.what = std::move(seen);
    return answer;
}

// The id of the question the mirror asks now.
std::uint64_t Ask(ViewMirror& mirror) {
    const std::optional<Question> question = mirror.TakeQuestion();
    REQUIRE(question.has_value());
    return question->id;
}

}  // namespace

TEST_CASE("a mirror that has heard nothing is an empty view, and its first question says who it is") {
    ViewMirror mirror(kAsker, SmallOptions());

    const ViewState state = mirror.State();
    const std::optional<Question> question = mirror.TakeQuestion();

    CHECK(state.generation == 1);
    CHECK(state.end_row == 0);
    CHECK_FALSE(state.caught_up);
    REQUIRE(question.has_value());
    CHECK(question->protocol == taildex::kProtocol);
    const Look& look = LookIn(*question);
    CHECK(look.asker == kAsker);
    CHECK(look.filter_serial == 1);
    CHECK(look.generation == 0);
    CHECK(look.rows.empty());
    CHECK(look.rows_at_end == 4);
    CHECK(look.rows_at_end_from == 0);
    CHECK(look.counts == Wanted::kNo);
    CHECK(look.streams == Wanted::kNo);
}

TEST_CASE("a mirror stands where the view stands once it has heard, without another generation of its own") {
    Ends ends;
    ends.Write("I one\nE two\nI three\n");

    ends.Settle();

    const ViewState state = ends.mirror.State();
    CHECK(state.generation == 1);
    CHECK(state.end_row == 3);
    CHECK(state.caught_up);
}

TEST_CASE("the rows at the end come with the news of them, so whoever follows a view reads no empty row") {
    Ends ends;
    ends.WriteLines(10);
    ends.Settle();
    const Lines at_first = ends.Read(6, 4);

    ends.WriteLines(3);
    ends.Exchange();
    const Lines after_more = ends.Read(9, 4);

    CHECK(at_first == Lines{"I line 6", "I line 7", "I line 8", "I line 9"});
    CHECK(after_more == Lines{"I line 9", "I line 10", "I line 11", "I line 12"});
}

TEST_CASE("a row that is not held reads as nothing, is asked for, and is said to have arrived") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();

    const Lines before = ends.Read(100, 3);
    const std::optional<Question> question = ends.mirror.TakeQuestion();
    REQUIRE(question.has_value());
    const Accepted accepted = ends.mirror.Accept(ends.responder.Reply(*question));
    const Lines after = ends.Read(100, 3);

    CHECK(before == Lines{"-", "-", "-"});
    // The whole block of 64 the rows are in is asked for.
    REQUIRE(LookIn(*question).rows.size() == 1);
    CHECK(LookIn(*question).rows.front() == RowRange{64, 64});
    CHECK(LookIn(*question).rows_at_end == 0);
    REQUIRE(accepted.rows_arrived.size() == 1);
    CHECK(accepted.rows_arrived.front() == RowRange{64, 64});
    CHECK(after == Lines{"I line 100", "I line 101", "I line 102"});
}

TEST_CASE("rows are asked for only as far as the view goes, and only those not held") {
    Ends ends;
    ends.WriteLines(100);
    ends.Settle();

    ends.Read(90, 2);
    const std::optional<Question> question = ends.mirror.TakeQuestion();

    // Rows 96 to 99 came with the first answer, as the rows at the end.
    REQUIRE(question.has_value());
    REQUIRE(LookIn(*question).rows.size() == 1);
    CHECK(LookIn(*question).rows.front() == RowRange{64, 32});
}

TEST_CASE("the rows read last are asked for first, when one question cannot ask for all") {
    Ends ends;
    ends.WriteLines(1'000);
    ends.Settle();

    ends.Read(0, 1);
    ends.Read(640, 1);
    const std::optional<Question> question = ends.mirror.TakeQuestion();

    // SmallOptions lets a question ask for 64 rows.
    REQUIRE(question.has_value());
    REQUIRE(LookIn(*question).rows.size() == 1);
    CHECK(LookIn(*question).rows.front() == RowRange{640, 64});
}

TEST_CASE("rows of a block that was read and filled are not asked for again when the view grows into it") {
    Ends ends;
    ends.WriteLines(70);
    ends.Settle();
    ends.Read(64, 2);
    ends.Exchange();

    ends.WriteLines(30);
    ends.Exchange();
    const std::optional<Question> question = ends.mirror.TakeQuestion();

    // Nobody read rows 70 to 99, and nobody is reading the end.
    REQUIRE(question.has_value());
    CHECK(ends.mirror.State().end_row == 100);
    CHECK(LookIn(*question).rows.empty());
    CHECK(LookIn(*question).rows_at_end == 0);
}

TEST_CASE("a mirror that starts over asks for the end again, wherever it was reading") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();
    ends.Read(10, 5);
    ends.Exchange();
    const std::uint64_t asked_while_reading_elsewhere = LookIn(*ends.mirror.TakeQuestion()).rows_at_end;

    // A read that no question has followed yet does not outlast the old view.
    ends.Read(20, 5);
    ends.mirror.SetFilter(OnlyErrors());
    const std::optional<Question> question = ends.mirror.TakeQuestion();

    REQUIRE(question.has_value());
    CHECK(asked_while_reading_elsewhere == 0);
    CHECK(LookIn(*question).rows_at_end == 4);
}

TEST_CASE("a mirror keeps four blocks of rows at the least, however few it is told to keep") {
    MirrorOptions options = SmallOptions();
    options.rows_kept = 1;
    Ends ends(options);
    ends.WriteLines(1'000);
    ends.Settle();

    const RowsHere read = ends.mirror.Rows(ends.mirror.State().generation, 0, kNoBudget);

    CHECK(read.rows.size() == 192);
}

TEST_CASE("a mirror that holds the end says so, and one that lacks a row of it asks for it all") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();

    const std::optional<Question> holding = ends.mirror.TakeQuestion();
    REQUIRE(holding.has_value());
    ends.mirror.Accept(ends.responder.Reply(*holding));
    // Reading elsewhere until the blocks at the end are let go.
    for (std::uint64_t block = 0; block < 4; ++block) ends.Read(block * 64, 1);
    ends.Read(299, 1);
    const std::optional<Question> lacking = ends.mirror.TakeQuestion();

    REQUIRE(lacking.has_value());
    CHECK(LookIn(*holding).rows_at_end == 4);
    CHECK(LookIn(*holding).rows_at_end_from == 300);
    CHECK(LookIn(*lacking).rows_at_end == 4);
    CHECK(LookIn(*lacking).rows_at_end_from == 0);
}

TEST_CASE("a mirror that lacks only the first of the rows at the end does not say it holds the end") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen seen = SeenOf(5, 300);
    seen.rows = {RowOf(297, "a"), RowOf(298, "b"), RowOf(299, "c")};
    mirror.Accept(AnswerTo(Ask(mirror), seen));

    const std::optional<Question> lacking_one = mirror.TakeQuestion();
    REQUIRE(lacking_one.has_value());
    seen.rows = {RowOf(296, "z")};
    mirror.Accept(AnswerTo(lacking_one->id, seen));
    const std::optional<Question> holding = mirror.TakeQuestion();

    // SmallOptions asks for four rows at the end.
    REQUIRE(holding.has_value());
    CHECK(LookIn(*lacking_one).rows_at_end_from == 0);
    CHECK(LookIn(*holding).rows_at_end_from == 300);
}

TEST_CASE("reading the end and elsewhere between two questions is reading the end, in either order") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();

    ends.Read(296, 4);
    ends.Read(10, 5);
    const std::optional<Question> end_then_elsewhere = ends.mirror.TakeQuestion();
    REQUIRE(end_then_elsewhere.has_value());
    ends.mirror.Accept(ends.responder.Reply(*end_then_elsewhere));
    ends.Read(10, 5);
    ends.Read(296, 4);
    const std::optional<Question> elsewhere_then_end = ends.mirror.TakeQuestion();

    REQUIRE(elsewhere_then_end.has_value());
    CHECK(LookIn(*end_then_elsewhere).rows_at_end == 4);
    CHECK(LookIn(*elsewhere_then_end).rows_at_end == 4);
}

TEST_CASE("a mirror that read the end and then reads only elsewhere is no longer reading the end") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();
    ends.Read(296, 4);
    ends.Exchange();

    ends.Read(10, 5);
    const std::optional<Question> question = ends.mirror.TakeQuestion();

    REQUIRE(question.has_value());
    CHECK(LookIn(*question).rows_at_end == 0);
}

TEST_CASE("a mirror that was reading the end and reads nothing is still reading the end") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();
    ends.Read(296, 4);
    ends.Exchange();

    const std::optional<Question> first = ends.mirror.TakeQuestion();
    REQUIRE(first.has_value());
    ends.mirror.Accept(ends.responder.Reply(*first));
    // A read of no rows, and one past the end, read nothing.
    ends.Read(10, 0);
    ends.Read(300, 5);
    const std::optional<Question> second = ends.mirror.TakeQuestion();

    REQUIRE(second.has_value());
    CHECK(LookIn(*first).rows_at_end == 4);
    CHECK(LookIn(*second).rows_at_end == 4);
}

TEST_CASE("whoever reads the end is sent the end, and whoever reads elsewhere is not") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();

    ends.Read(10, 5);
    const std::uint64_t asked_elsewhere = LookIn(*ends.mirror.TakeQuestion()).rows_at_end;
    ends.mirror.Lost(ends.mirror.TakeQuestion().value_or(Question{}).id);
    ends.Read(296, 4);
    ends.mirror.Lost(1'000);
    Question at_the_end;
    for (int round = 0; round < 4; ++round) {
        if (std::optional<Question> question = ends.mirror.TakeQuestion()) at_the_end = *question;
    }

    CHECK(asked_elsewhere == 0);
    CHECK(LookIn(at_the_end).rows_at_end == 4);
}

TEST_CASE("one question is on its way at a time, and it is asked again when no answer comes") {
    ViewMirror mirror(kAsker, SmallOptions());

    const std::optional<Question> first = mirror.TakeQuestion();
    const std::optional<Question> second = mirror.TakeQuestion();
    const std::optional<Question> third = mirror.TakeQuestion();
    const std::optional<Question> fourth = mirror.TakeQuestion();

    // SmallOptions gives a question three rounds.
    REQUIRE(first.has_value());
    CHECK_FALSE(second.has_value());
    CHECK_FALSE(third.has_value());
    REQUIRE(fourth.has_value());
    CHECK(fourth->id != first->id);
    CHECK(mirror.RoundsSinceAnswer() == 4);
}

TEST_CASE("a question known to be lost is asked again at once, and one that is not on its way changes nothing") {
    ViewMirror mirror(kAsker, SmallOptions());
    const std::uint64_t first = Ask(mirror);

    mirror.Lost(first + 100);
    const std::optional<Question> while_waiting = mirror.TakeQuestion();
    mirror.Lost(first);
    const std::optional<Question> after_loss = mirror.TakeQuestion();

    CHECK_FALSE(while_waiting.has_value());
    CHECK(after_loss.has_value());
}

TEST_CASE("an answer frees the mirror to ask again") {
    Ends ends;

    ends.Exchange();
    const std::optional<Question> next = ends.mirror.TakeQuestion();

    CHECK(next.has_value());
    CHECK(ends.mirror.RoundsSinceAnswer() == 1);
}

TEST_CASE("the same answer twice changes nothing the second time") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen seen = SeenOf(5, 3);
    seen.rows = {RowOf(0, "a"), RowOf(1, "b"), RowOf(2, "c")};
    const Answer answer = AnswerTo(Ask(mirror), seen);

    const Accepted first = mirror.Accept(answer);
    const ViewState after_first = mirror.State();
    const Accepted second = mirror.Accept(answer);

    CHECK(first.rows_arrived.size() == 1);
    CHECK(second.rows_arrived.empty());
    CHECK(mirror.State().generation == after_first.generation);
    CHECK(mirror.State().end_row == 3);
}

TEST_CASE("the answer to the question on its way can bring another generation, and the mirror starts over") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen old_view = SeenOf(5, 3);
    old_view.rows = {RowOf(0, "a"), RowOf(1, "b"), RowOf(2, "c")};
    mirror.Accept(AnswerTo(Ask(mirror), old_view));
    Seen new_view = SeenOf(9, 2);
    new_view.rows = {RowOf(0, "x"), RowOf(1, "y")};

    const Accepted accepted = mirror.Accept(AnswerTo(Ask(mirror), new_view));

    const ViewState state = mirror.State();
    CHECK(state.generation == 2);
    CHECK(state.end_row == 2);
    REQUIRE(accepted.rows_arrived.size() == 1);
    CHECK(accepted.rows_arrived.front() == RowRange{0, 2});
    const RowsHere here = mirror.Rows(2, 0, 10);
    REQUIRE(here.rows.size() == 2);
    CHECK(here.rows[0]->text == "x");
    CHECK(mirror.Rows(1, 0, 10).stale);
}

TEST_CASE("an answer that is not to the question on its way cannot bring another generation") {
    ViewMirror mirror(kAsker, SmallOptions());
    const std::uint64_t given_up = Ask(mirror);
    mirror.Lost(given_up);
    Seen known = SeenOf(5, 3);
    known.rows = {RowOf(0, "a")};
    mirror.Accept(AnswerTo(Ask(mirror), known));
    Seen late = SeenOf(4, 9);
    late.rows = {RowOf(0, "from before")};

    const Accepted accepted = mirror.Accept(AnswerTo(given_up, late));

    CHECK(accepted.rows_arrived.empty());
    CHECK(mirror.State().generation == 1);
    CHECK(mirror.State().end_row == 3);
    CHECK(mirror.Rows(1, 0, 1).rows[0]->text == "a");
}

TEST_CASE("an answer that is not to the question on its way still gives rows of the generation the mirror has") {
    ViewMirror mirror(kAsker, SmallOptions());
    const std::uint64_t given_up = Ask(mirror);
    mirror.Lost(given_up);
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 3)));
    Seen late = SeenOf(5, 5);
    late.state.caught_up = true;
    late.rows = {RowOf(3, "d"), RowOf(4, "e")};

    const Accepted accepted = mirror.Accept(AnswerTo(given_up, late));

    // It knows of more rows than the mirror did, so it moves the end too.
    CHECK(mirror.State().end_row == 5);
    CHECK(mirror.State().caught_up);
    REQUIRE(accepted.rows_arrived.size() == 1);
    CHECK(accepted.rows_arrived.front() == RowRange{3, 2});
}

TEST_CASE("the end of a generation never moves back, whatever order answers come in") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen newer = SeenOf(5, 9);
    newer.state.caught_up = true;
    mirror.Accept(AnswerTo(Ask(mirror), newer));

    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 6)));
    const ViewState after_older = mirror.State();
    mirror.Accept(AnswerTo(1'000, SeenOf(5, 9)));

    // Neither the older answer nor one that says nothing new touches it.
    CHECK(after_older.end_row == 9);
    CHECK(after_older.caught_up);
    CHECK(mirror.State().caught_up);
}

TEST_CASE("another filter empties the mirror at once, and is asked for without waiting for what is on its way") {
    Ends ends;
    ends.Write("I one\nE two\nI three\n");
    ends.Settle();
    const std::optional<Question> on_its_way = ends.mirror.TakeQuestion();
    REQUIRE(on_its_way.has_value());

    ends.mirror.SetFilter(OnlyErrors());
    const ViewState at_once = ends.mirror.State();
    const std::optional<Question> next = ends.mirror.TakeQuestion();
    REQUIRE(next.has_value());
    const Accepted from_old = ends.mirror.Accept(ends.responder.Reply(*on_its_way));
    const ViewState after_old_answer = ends.mirror.State();
    ends.mirror.Accept(ends.responder.Reply(*next));
    ends.Drive();
    ends.Exchange();

    CHECK(at_once.generation == 2);
    CHECK(at_once.end_row == 0);
    CHECK_FALSE(at_once.caught_up);
    CHECK(LookIn(*next).filter_serial == 2);
    CHECK(LookIn(*next).generation == 0);
    // The answer to the old question is of the old filter.
    CHECK(from_old.rows_arrived.empty());
    CHECK(after_old_answer.end_row == 0);
    CHECK(ends.mirror.State().generation == 2);
    CHECK(ends.Read(0, 5) == Lines{"E two"});
}

TEST_CASE("when the other end no longer has the view, the next question makes it and the mirror starts over") {
    Ends ends;
    ends.WriteLines(10);
    ends.Settle();
    ends.mirror.SetFilter(OnlyErrors());
    ends.Write("E bad\n");
    ends.Settle();
    const ViewState before = ends.mirror.State();

    ends.responder.Drop(kAsker);
    ends.Settle();

    // It is made again with the filter the mirror has.
    CHECK(before.end_row == 1);
    CHECK(ends.mirror.State().generation == before.generation + 1);
    CHECK(ends.Read(0, 5) == Lines{"E bad"});
}

TEST_CASE("a mirror starts over when another responder, on another session, takes the place of the one it knew") {
    // Two sessions made the same way give out the same generations, so the
    // view the new responder makes would have the number the mirror holds.
    Ends known;
    known.WriteLines(10);
    known.Settle();
    const ViewState before = known.mirror.State();
    Ends other;
    other.Write("I other one\nI other two\nI other three\n");
    const auto exchange = [&known, &other] {
        const std::optional<Question> question = known.mirror.TakeQuestion();
        REQUIRE(question.has_value());
        known.mirror.Accept(other.responder.Reply(*question));
    };

    exchange();
    other.Drive();
    exchange();

    CHECK(before.end_row == 10);
    CHECK(known.mirror.State().generation == before.generation + 1);
    CHECK(known.mirror.State().end_row == 3);
    CHECK(known.Read(0, 5) == Lines{"I other one", "I other two", "I other three"});
}

TEST_CASE("a mirror that takes a name another used before it has its own filter applied") {
    Ends ends;
    ends.Write("I one\nE two\nI three\n");
    ends.Settle();
    ends.mirror.SetFilter(OnlyErrors());
    ends.Settle();
    ends.mirror.SetFilter(Filter{});
    ends.Settle();
    // The view is left at the first mirror's third filter. The next mirror's
    // first is its own second.
    ViewMirror next(kAsker, SmallOptions());
    next.SetFilter(OnlyErrors());

    for (int round = 0; round < 4; ++round) {
        const std::optional<Question> question = next.TakeQuestion();
        REQUIRE(question.has_value());
        next.Accept(ends.responder.Reply(*question));
        ends.Drive();
    }

    const taildex::RowsHere rows = next.Rows(next.State().generation, 0, 5);
    REQUIRE(rows.rows.size() == 1);
    REQUIRE(rows.rows.front().has_value());
    CHECK(rows.rows.front()->text == "E two");
}

TEST_CASE("a mirror that takes a name whose view has the same number of filter and another filter has its own applied") {
    Ends ends;
    ends.Write("I one\nE two\nW three\n");
    ends.Settle();
    ends.mirror.SetFilter(OnlyErrors());
    ends.Settle();
    // The view is left at the first mirror's second filter, errors. The next
    // mirror's second is another.
    Filter only_warnings;
    only_warnings.levels.fill(false);
    only_warnings.levels[LevelIndex(Level::kWarn)] = true;
    ViewMirror next(kAsker, SmallOptions());
    next.SetFilter(only_warnings);

    for (int round = 0; round < 4; ++round) {
        const std::optional<Question> question = next.TakeQuestion();
        REQUIRE(question.has_value());
        next.Accept(ends.responder.Reply(*question));
        ends.Drive();
    }

    const taildex::RowsHere rows = next.Rows(next.State().generation, 0, 5);
    REQUIRE(rows.rows.size() == 1);
    REQUIRE(rows.rows.front().has_value());
    CHECK(rows.rows.front()->text == "W three");
}

TEST_CASE("an answer about another asker's view, or another filter, is not taken") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen of_another_asker = SeenOf(5, 3);
    of_another_asker.asker = kAsker + 1;
    Seen of_another_filter = SeenOf(5, 3);
    of_another_filter.filter_serial = 2;

    mirror.Accept(AnswerTo(Ask(mirror), of_another_asker));
    const std::uint64_t rows_after_first = mirror.State().end_row;
    mirror.Accept(AnswerTo(Ask(mirror), of_another_filter));

    CHECK(rows_after_first == 0);
    CHECK(mirror.State().end_row == 0);
}

TEST_CASE("a state that cannot be is not taken") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen begins_after_its_end = SeenOf(5, 3);
    begins_after_its_end.state.first_row = 4;
    const Seen of_no_generation = SeenOf(0, 3);

    mirror.Accept(AnswerTo(Ask(mirror), begins_after_its_end));
    mirror.Accept(AnswerTo(Ask(mirror), of_no_generation));

    CHECK(mirror.State().end_row == 0);
    CHECK(mirror.State().first_row == 0);
}

TEST_CASE("rows outside the view, and rows that were neither read nor at the end, are left out") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen seen = SeenOf(5, 1'000);
    seen.rows = {RowOf(1'000, "past the end"), RowOf(500, "never read"), RowOf(996, "at the end"), RowOf(999, "the last")};

    const Accepted accepted = mirror.Accept(AnswerTo(Ask(mirror), seen));

    REQUIRE(accepted.rows_arrived.size() == 2);
    CHECK(accepted.rows_arrived[0] == RowRange{996, 1});
    CHECK(accepted.rows_arrived[1] == RowRange{999, 1});
    CHECK_FALSE(mirror.Rows(1, 500, 1).rows[0].has_value());
    CHECK(mirror.Rows(1, 999, 1).rows[0]->text == "the last");
}

TEST_CASE("a row that was read is taken when it comes, wherever it is in the view") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 1'000)));
    const RowsHere before = mirror.Rows(1, 500, 1);
    Seen seen = SeenOf(5, 1'000);
    seen.rows = {RowOf(500, "read"), RowOf(450, "in the same block"), RowOf(300, "in no block that was read")};

    const Accepted accepted = mirror.Accept(AnswerTo(Ask(mirror), seen));

    CHECK_FALSE(before.rows[0].has_value());
    REQUIRE(accepted.rows_arrived.size() == 2);
    CHECK(accepted.rows_arrived[0] == RowRange{450, 1});
    CHECK(accepted.rows_arrived[1] == RowRange{500, 1});
}

TEST_CASE("a row larger than is kept is kept as a row that says so") {
    MirrorOptions options = SmallOptions();
    options.max_row_bytes = 100;
    ViewMirror mirror(kAsker, options);
    Seen seen = SeenOf(5, 2);
    Row large = RowOf(0, std::string(60, 'x'));
    large.name = std::string(41, 'n');
    large.stream = 3;
    large.line = 17;
    large.starts_record = true;
    large.level = Level::kError;
    Row fits = RowOf(1, std::string(60, 'x'));
    fits.name = std::string(40, 'n');
    seen.rows = {large, fits};

    mirror.Accept(AnswerTo(Ask(mirror), seen));

    const RowsHere here = mirror.Rows(1, 0, 2);
    REQUIRE(here.rows[0].has_value());
    CHECK(here.rows[0]->text.empty());
    CHECK(here.rows[0]->name.empty());
    CHECK_FALSE(here.rows[0]->error.empty());
    CHECK(here.rows[0]->stream == 3);
    CHECK(here.rows[0]->line == 17);
    CHECK(here.rows[0]->starts_record);
    CHECK(here.rows[0]->level == Level::kError);
    CHECK(here.rows[1]->text.size() == 60);
    CHECK(here.rows[1]->error.empty());
}

TEST_CASE("a level that is none and a message that begins past its text are put right") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen seen = SeenOf(5, 1);
    Row row = RowOf(0, "short");
    row.level = static_cast<Level>(200);
    row.message_offset = 99;
    seen.rows = {row};

    mirror.Accept(AnswerTo(Ask(mirror), seen));

    const RowsHere here = mirror.Rows(1, 0, 1);
    CHECK(here.rows[0]->level == Level::kNone);
    CHECK(here.rows[0]->message_offset == 5);
}

TEST_CASE("a mirror keeps the rows read last, and asks again for one it let go") {
    Ends ends;
    // Lines long enough that their text is on the heap and is counted.
    std::string text;
    for (int line = 0; line < 4'000; ++line) text += "I a line that is not short, number " + std::to_string(10'000 + line) + "\n";
    ends.Write(text);
    ends.Settle();
    ends.Read(0, 3);
    ends.Exchange();
    const Lines held = ends.Read(0, 3);
    const std::size_t bytes_with_one_block = ends.mirror.MemoryBytes();

    // Four blocks are kept; reading eight others lets the first go.
    for (std::uint64_t block = 2; block < 10; ++block) {
        ends.Read(block * 64, 1);
        ends.Exchange();
    }
    const std::size_t bytes_when_full = ends.mirror.MemoryBytes();
    const Lines let_go = ends.Read(0, 3);
    for (std::uint64_t block = 10; block < 50; ++block) {
        ends.Read(block * 64, 1);
        ends.Exchange();
    }

    CHECK(held.front() == "I a line that is not short, number 10000");
    CHECK(let_go == Lines{"-", "-", "-"});
    CHECK(bytes_when_full > 2 * bytes_with_one_block);
    CHECK(ends.mirror.MemoryBytes() <= bytes_when_full);
}

TEST_CASE("a read gives rows from the view's first on, up to its end, and no more than are kept") {
    Ends ends;
    ends.WriteLines(1'000);
    ends.Settle();
    const std::uint64_t generation = ends.mirror.State().generation;

    const RowsHere to_the_end = ends.mirror.Rows(generation, 990, 50);
    const RowsHere past_the_end = ends.mirror.Rows(generation, 1'000, 50);
    const RowsHere everything = ends.mirror.Rows(generation, 0, kNoBudget);
    const RowsHere none = ends.mirror.Rows(generation, 10, 0);

    CHECK(to_the_end.first_row == 990);
    CHECK(to_the_end.rows.size() == 10);
    CHECK(to_the_end.state.end_row == 1'000);
    CHECK(past_the_end.rows.empty());
    // Four blocks are kept, and a read takes one fewer.
    CHECK(everything.rows.size() == 192);
    CHECK(none.rows.empty());
}

TEST_CASE("rows of a generation the mirror no longer has are not given") {
    Ends ends;
    ends.WriteLines(5);
    ends.Settle();
    const std::uint64_t old_generation = ends.mirror.State().generation;

    ends.mirror.SetFilter(Filter{});
    const RowsHere old_rows = ends.mirror.Rows(old_generation, 0, 5);

    CHECK(old_rows.stale);
    CHECK(old_rows.rows.empty());
    CHECK(old_rows.state.generation == old_generation + 1);
}

TEST_CASE("the record a row is in is asked for when it is read, and given once heard") {
    Ends ends;
    ends.Write("I one\nE two\n  under two\n  more\nI three\n");
    ends.Settle();
    const std::uint64_t generation = ends.mirror.State().generation;

    const std::optional<RecordRows> before = ends.mirror.RecordOf(generation, 2);
    const std::optional<Question> question = ends.mirror.TakeQuestion();
    REQUIRE(question.has_value());
    ends.mirror.Accept(ends.responder.Reply(*question));
    const std::optional<RecordRows> after = ends.mirror.RecordOf(generation, 2);
    const std::optional<RecordRows> of_its_last_row = ends.mirror.RecordOf(generation, 3);
    const std::optional<RecordRows> of_another_record = ends.mirror.RecordOf(generation, 4);
    const std::optional<RecordRows> outside = ends.mirror.RecordOf(generation, 5);
    const std::optional<RecordRows> of_a_gone_generation = ends.mirror.RecordOf(generation + 1, 2);

    CHECK_FALSE(before.has_value());
    CHECK(LookIn(*question).record_of == 2);
    REQUIRE(after.has_value());
    CHECK(after->first_row == 1);
    CHECK(after->row_count == 3);
    // The record that is held is the one row 3 is in, too.
    CHECK(of_its_last_row.has_value());
    CHECK_FALSE(of_another_record.has_value());
    CHECK_FALSE(outside.has_value());
    CHECK_FALSE(of_a_gone_generation.has_value());
}

TEST_CASE("the row a line is, is asked for when it is read, given once heard, and asked again after another filter") {
    Ends ends;
    ends.Write("I one\nE two\n  under two\nI three\nE four\n");
    ends.Settle();
    const taildex::LineOfStream line{0, 4};
    const std::uint64_t generation = ends.mirror.State().generation;

    const std::optional<taildex::RowOfLine> before = ends.mirror.RowOf(generation, line);
    const std::optional<Question> question = ends.mirror.TakeQuestion();
    REQUIRE(question.has_value());
    ends.mirror.Accept(ends.responder.Reply(*question));
    const std::optional<taildex::RowOfLine> after = ends.mirror.RowOf(generation, line);
    const std::optional<taildex::RowOfLine> of_another_line = ends.mirror.RowOf(generation, taildex::LineOfStream{0, 3});
    const std::optional<taildex::RowOfLine> of_a_gone_generation = ends.mirror.RowOf(generation + 1, line);

    // Another filter is another view: the line is somewhere else in it, and
    // what was heard of the view before says nothing of where.
    ends.mirror.SetFilter(OnlyErrors());
    const std::uint64_t filtered = ends.mirror.State().generation;
    const std::optional<taildex::RowOfLine> at_once = ends.mirror.RowOf(filtered, line);
    ends.Settle();
    (void)ends.mirror.RowOf(filtered, line);
    ends.Settle();
    const std::optional<taildex::RowOfLine> in_the_filtered = ends.mirror.RowOf(filtered, line);

    CHECK_FALSE(before.has_value());
    CHECK(LookIn(*question).row_of == line);
    REQUIRE(after.has_value());
    CHECK(after->row == 4);
    CHECK(after->is_in_view);
    CHECK_FALSE(of_another_line.has_value());
    CHECK_FALSE(of_a_gone_generation.has_value());
    CHECK_FALSE(at_once.has_value());
    REQUIRE(in_the_filtered.has_value());
    // Of "E two", the line under it and "E four", it is the third.
    CHECK(in_the_filtered->row == 2);
    CHECK(in_the_filtered->is_in_view);
}

TEST_CASE("a line that was found is asked about again only when it is read again") {
    Ends ends;
    ends.Write("I one\nE two\n");
    ends.Settle();
    const taildex::LineOfStream line{0, 1};
    const std::uint64_t generation = ends.mirror.State().generation;
    (void)ends.mirror.RowOf(generation, line);
    ends.Exchange();

    const std::optional<Question> without = ends.mirror.TakeQuestion();
    REQUIRE(without.has_value());
    ends.mirror.Accept(ends.responder.Reply(*without));
    (void)ends.mirror.RowOf(generation, line);
    const std::optional<Question> with = ends.mirror.TakeQuestion();

    CHECK_FALSE(LookIn(*without).row_of.has_value());
    REQUIRE(with.has_value());
    CHECK(LookIn(*with).row_of == line);
}

TEST_CASE("a line the far view has not come to is asked about until it has") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 10)));
    const taildex::LineOfStream line{0, 50};
    (void)mirror.RowOf(1, line);

    // Answered without the line: the view has not looked that far.
    const Question first = *mirror.TakeQuestion();
    mirror.Accept(AnswerTo(first.id, SeenOf(5, 10)));
    const Question second = *mirror.TakeQuestion();
    Seen seen = SeenOf(5, 60);
    seen.line = taildex::LineFound{line, taildex::RowOfLine{50, true}};
    mirror.Accept(AnswerTo(second.id, seen));
    const Question third = *mirror.TakeQuestion();

    CHECK(LookIn(first).row_of == line);
    CHECK(LookIn(second).row_of == line);
    CHECK_FALSE(LookIn(third).row_of.has_value());
    REQUIRE(mirror.RowOf(1, line).has_value());
    CHECK(mirror.RowOf(1, line)->row == 50);
}

TEST_CASE("a line that was not asked about, and a row past the view's end, are not taken") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 10)));
    const taildex::LineOfStream line{0, 3};
    (void)mirror.RowOf(1, line);

    Seen of_another_line = SeenOf(5, 10);
    of_another_line.line = taildex::LineFound{taildex::LineOfStream{1, 3}, taildex::RowOfLine{3, true}};
    mirror.Accept(AnswerTo(Ask(mirror), of_another_line));
    const std::optional<taildex::RowOfLine> after_another = mirror.RowOf(1, line);

    Seen past_the_end = SeenOf(5, 10);
    past_the_end.line = taildex::LineFound{line, taildex::RowOfLine{11, true}};
    mirror.Accept(AnswerTo(Ask(mirror), past_the_end));
    const std::optional<taildex::RowOfLine> after_past_the_end = mirror.RowOf(1, line);

    // The end itself is where a line left out after every row is.
    Seen at_the_end = SeenOf(5, 10);
    at_the_end.line = taildex::LineFound{line, taildex::RowOfLine{10, false}};
    mirror.Accept(AnswerTo(Ask(mirror), at_the_end));

    CHECK_FALSE(after_another.has_value());
    CHECK_FALSE(after_past_the_end.has_value());
    REQUIRE(mirror.RowOf(1, line).has_value());
    CHECK(mirror.RowOf(1, line)->row == 10);
}

TEST_CASE("a record is asked about once for each time it is read") {
    Ends ends;
    ends.Write("I one\nE two\n  under two\n");
    ends.Settle();
    const std::uint64_t generation = ends.mirror.State().generation;
    (void)ends.mirror.RecordOf(generation, 1);
    ends.Exchange();

    const std::optional<Question> without = ends.mirror.TakeQuestion();
    REQUIRE(without.has_value());
    ends.mirror.Accept(ends.responder.Reply(*without));
    (void)ends.mirror.RecordOf(generation, 1);
    const std::optional<Question> with = ends.mirror.TakeQuestion();

    CHECK_FALSE(LookIn(*without).record_of.has_value());
    REQUIRE(with.has_value());
    CHECK(LookIn(*with).record_of == 1);
}

TEST_CASE("a record that cannot be the row's is not taken") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 10)));
    (void)mirror.RecordOf(1, 4);
    Seen seen = SeenOf(5, 10);
    seen.record = taildex::RecordFound{4, RecordRows{5, 2}};
    mirror.Accept(AnswerTo(Ask(mirror), seen));
    const std::optional<RecordRows> not_holding_the_row = mirror.RecordOf(1, 4);
    seen.record = taildex::RecordFound{12, RecordRows{11, 3}};
    mirror.Accept(AnswerTo(Ask(mirror), seen));
    const std::optional<RecordRows> of_a_row_outside = mirror.RecordOf(1, 9);
    // It names a row the record does not hold, though the record is in the view.
    seen.record = taildex::RecordFound{8, RecordRows{3, 2}};
    mirror.Accept(AnswerTo(Ask(mirror), seen));

    CHECK_FALSE(not_holding_the_row.has_value());
    CHECK_FALSE(of_a_row_outside.has_value());
    CHECK_FALSE(mirror.RecordOf(1, 4).has_value());
}

TEST_CASE("a record is forgotten when its first rows go from the view") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen seen = SeenOf(5, 10);
    seen.record = taildex::RecordFound{4, RecordRows{3, 4}};
    mirror.Accept(AnswerTo(Ask(mirror), seen));
    const bool held_before = mirror.RecordOf(1, 5).has_value();
    Seen later = SeenOf(5, 10);
    later.state.first_row = 3;
    mirror.Accept(AnswerTo(Ask(mirror), later));
    const bool held_while_whole = mirror.RecordOf(1, 5).has_value();
    later.state.first_row = 4;

    mirror.Accept(AnswerTo(Ask(mirror), later));

    CHECK(held_before);
    CHECK(held_while_whole);
    CHECK_FALSE(mirror.RecordOf(1, 5).has_value());
}

TEST_CASE("a record that runs past the end of the view is kept as far as the view goes") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 10)));
    Seen seen = SeenOf(5, 10);
    seen.record = taildex::RecordFound{4, RecordRows{3, 1'000}};

    mirror.Accept(AnswerTo(Ask(mirror), seen));

    const std::optional<RecordRows> record = mirror.RecordOf(1, 4);
    REQUIRE(record.has_value());
    CHECK(record->first_row == 3);
    CHECK(record->row_count == 7);
}

TEST_CASE("counts and streams are asked for when they are read, and given as last heard") {
    Ends ends;
    ends.Write("I one\nE two\nE three\n");
    ends.Settle();

    const std::optional<Counts> counts_before = ends.mirror.CountsSoFar();
    const std::optional<std::vector<StreamState>> streams_before = ends.mirror.Streams();
    const std::optional<Question> question = ends.mirror.TakeQuestion();
    REQUIRE(question.has_value());
    ends.mirror.Accept(ends.responder.Reply(*question));
    const std::optional<Question> next = ends.mirror.TakeQuestion();
    REQUIRE(next.has_value());
    const std::optional<Counts> counts = ends.mirror.CountsSoFar();
    const std::optional<std::vector<StreamState>> streams = ends.mirror.Streams();

    CHECK_FALSE(counts_before.has_value());
    CHECK_FALSE(streams_before.has_value());
    CHECK(LookIn(*question).counts == Wanted::kYes);
    CHECK(LookIn(*question).streams == Wanted::kYes);
    // Nobody read them between the two questions.
    CHECK(LookIn(*next).counts == Wanted::kNo);
    CHECK(LookIn(*next).streams == Wanted::kNo);
    REQUIRE(counts.has_value());
    CHECK(counts->by_level[LevelIndex(Level::kError)] == 2);
    REQUIRE(streams.has_value());
    CHECK(streams->size() == 1);
    CHECK(streams->front().name == "stream");
}

TEST_CASE("counts that are older than the ones held are not taken from an answer that comes late") {
    ViewMirror mirror(kAsker, SmallOptions());
    Seen seen = SeenOf(5, 3);
    Counts newer;
    newer.generation = 2;
    newer.end_row = 50;
    seen.counts = newer;
    mirror.Accept(AnswerTo(Ask(mirror), seen));
    Counts older = newer;
    older.end_row = 40;
    seen.counts = older;

    mirror.Accept(AnswerTo(1'000, seen));
    const std::uint64_t after_late = mirror.CountsSoFar()->end_row;
    mirror.Accept(AnswerTo(Ask(mirror), seen));

    // The answer to the question on its way is believed, whatever it says.
    CHECK(after_late == 50);
    CHECK(mirror.CountsSoFar()->end_row == 40);
}

TEST_CASE("the list of streams is taken only from the answer to the question on its way") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 3)));
    Seen seen = SeenOf(5, 3);
    seen.streams = std::vector<StreamState>(2);

    mirror.Accept(AnswerTo(1'000, seen));
    const bool took_from_another = mirror.Streams().has_value();
    mirror.Accept(AnswerTo(Ask(mirror), seen));

    CHECK_FALSE(took_from_another);
    CHECK(mirror.Streams().has_value());
}

TEST_CASE("lists of more streams than are taken, or with names longer than are taken, are left out") {
    MirrorOptions options = SmallOptions();
    options.max_streams = 2;
    ViewMirror mirror(kAsker, options);
    Seen seen = SeenOf(5, 3);
    seen.streams = std::vector<StreamState>(3);
    Counts counts;
    counts.by_stream.assign(3, 1);
    seen.counts = counts;

    mirror.Accept(AnswerTo(Ask(mirror), seen));
    const bool took_too_many = mirror.Streams().has_value() || mirror.CountsSoFar().has_value();
    StreamState long_name;
    long_name.name = std::string(5'000, 'n');
    seen.streams = std::vector<StreamState>{long_name};
    seen.counts.reset();
    mirror.Accept(AnswerTo(Ask(mirror), seen));
    const bool took_long_name = mirror.Streams().has_value();
    seen.streams = std::vector<StreamState>(2);
    mirror.Accept(AnswerTo(Ask(mirror), seen));

    CHECK_FALSE(took_too_many);
    CHECK_FALSE(took_long_name);
    CHECK(mirror.Streams().has_value());
}

TEST_CASE("a refusal's detail is kept, as much as the mirror keeps of one") {
    MirrorOptions options = SmallOptions();
    options.max_refusal_detail_bytes = 6;
    ViewMirror mirror(kAsker, options);
    Answer refused;
    refused.id = Ask(mirror);
    refused.what = Refused{Refusal::kBadMatcherArgument, "a pattern that does not compile"};

    mirror.Accept(refused);

    REQUIRE(mirror.WhyRefused().has_value());
    CHECK(mirror.WhyRefused()->why == Refusal::kBadMatcherArgument);
    CHECK(mirror.WhyRefused()->detail == "a patt");
}

TEST_CASE("a mirror that is refused has no view: what it held is gone, in another generation") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 3)));
    const ViewState with_rows = mirror.State();
    Answer refused;
    refused.id = Ask(mirror);
    refused.what = Refused{Refusal::kBadMatcherArgument, {}};

    mirror.Accept(refused);
    const ViewState after_refusal = mirror.State();
    refused.id = Ask(mirror);
    mirror.Accept(refused);

    CHECK(with_rows.end_row == 3);
    CHECK(after_refusal.end_row == 0);
    CHECK(after_refusal.generation > with_rows.generation);
    CHECK_FALSE(after_refusal.caught_up);
    // Refused again with nothing held: nothing more to forget.
    CHECK(mirror.State().generation == after_refusal.generation);
}

TEST_CASE("a refusal is said, until an answer to a later question comes") {
    ViewMirror mirror(kAsker, SmallOptions());
    Answer refused;
    refused.id = Ask(mirror);
    refused.what = Refused{Refusal::kTooManyViews, {}};

    mirror.Accept(refused);
    const std::optional<Refused> after_refusal = mirror.WhyRefused();
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 3)));

    REQUIRE(after_refusal.has_value());
    CHECK(after_refusal->why == Refusal::kTooManyViews);
    CHECK_FALSE(mirror.WhyRefused().has_value());
}

TEST_CASE("a refusal that is not of the question on its way is not said") {
    ViewMirror mirror(kAsker, SmallOptions());
    Answer refused;
    refused.id = Ask(mirror) + 100;
    refused.what = Refused{Refusal::kTooManyViews, {}};

    mirror.Accept(refused);

    CHECK_FALSE(mirror.WhyRefused().has_value());
}

TEST_CASE("nothing is taken from an answer of another protocol") {
    ViewMirror mirror(kAsker, SmallOptions());
    Answer answer = AnswerTo(Ask(mirror), SeenOf(5, 3));
    answer.protocol = taildex::kProtocol + 1;

    mirror.Accept(answer);

    CHECK(mirror.State().end_row == 0);
    REQUIRE(mirror.WhyRefused().has_value());
    CHECK(mirror.WhyRefused()->why == Refusal::kUnknownProtocol);
}

TEST_CASE("a mirror that leaves says so once, and the responder drops its view") {
    Ends ends;
    ends.WriteLines(3);
    ends.Settle();
    const std::optional<Question> on_its_way = ends.mirror.TakeQuestion();
    REQUIRE(on_its_way.has_value());

    const Question leaving = ends.mirror.Leaving();
    const Answer left = ends.responder.Reply(leaving);

    REQUIRE(std::holds_alternative<Leave>(leaving.what));
    CHECK(std::get<Leave>(leaving.what).asker == kAsker);
    CHECK(leaving.id > on_its_way->id);
    CHECK(std::holds_alternative<taildex::Left>(left.what));
    CHECK(ends.responder.Views().empty());
}

TEST_CASE("a mirror that has left asks nothing and takes nothing") {
    ViewMirror mirror(kAsker, SmallOptions());
    mirror.Accept(AnswerTo(Ask(mirror), SeenOf(5, 3)));
    (void)mirror.Rows(1, 0, 3);
    const std::uint64_t on_its_way = Ask(mirror);
    Seen more = SeenOf(5, 9);
    more.rows = {RowOf(0, "late")};

    const Question leaving = mirror.Leaving();
    const Accepted accepted = mirror.Accept(AnswerTo(on_its_way, more));
    Answer left;
    left.id = leaving.id;
    left.what = taildex::Left{kAsker};
    mirror.Accept(left);

    CHECK_FALSE(mirror.TakeQuestion().has_value());
    CHECK_FALSE(mirror.TakeQuestion().has_value());
    CHECK(accepted.rows_arrived.empty());
    CHECK(mirror.State().end_row == 3);
    CHECK_FALSE(mirror.WantsToAsk());
}

TEST_CASE("a mirror wants to ask when rows were read that it lacks and nothing is on its way") {
    Ends ends;
    ends.WriteLines(300);
    ends.Settle();
    const bool when_nothing_was_read = ends.mirror.WantsToAsk();

    ends.Read(100, 2);
    const bool after_reading = ends.mirror.WantsToAsk();
    const std::optional<Question> question = ends.mirror.TakeQuestion();
    REQUIRE(question.has_value());
    const bool while_on_its_way = ends.mirror.WantsToAsk();
    ends.mirror.Accept(ends.responder.Reply(*question));

    CHECK_FALSE(when_nothing_was_read);
    CHECK(after_reading);
    CHECK_FALSE(while_on_its_way);
    CHECK_FALSE(ends.mirror.WantsToAsk());
}

TEST_CASE("with the other end in the same process, whatever is read is there") {
    Ends ends;
    ends.Write("I one\nE two\n  under two\n");
    ends.WriteLines(500);
    ViewMirror mirror(kAsker + 1, SmallOptions(), [&ends](const Question& question) {
        return ends.responder.Reply(question);
    });
    mirror.Accept(ends.responder.Reply(*mirror.TakeQuestion()));
    ends.Drive();
    mirror.Accept(ends.responder.Reply(*mirror.TakeQuestion()));
    const std::uint64_t generation = mirror.State().generation;

    const RowsHere rows = mirror.Rows(generation, 200, 100);
    const std::optional<RecordRows> record = mirror.RecordOf(generation, 2);
    const std::optional<Counts> counts = mirror.CountsSoFar();
    const std::optional<std::vector<StreamState>> streams = mirror.Streams();

    REQUIRE(rows.rows.size() == 100);
    for (const std::optional<Row>& row : rows.rows) REQUIRE(row.has_value());
    CHECK(rows.rows.front()->text == "I line 197");
    REQUIRE(record.has_value());
    CHECK(record->first_row == 1);
    CHECK(record->row_count == 2);
    CHECK(counts.has_value());
    CHECK(streams.has_value());
    CHECK_FALSE(mirror.WantsToAsk());
}

TEST_CASE("with the other end in the same process, a read that finds another generation says so") {
    Ends ends;
    ends.WriteLines(500);
    ViewMirror mirror(kAsker + 1, SmallOptions(), [&ends](const Question& question) {
        return ends.responder.Reply(question);
    });
    mirror.Accept(ends.responder.Reply(*mirror.TakeQuestion()));
    ends.Drive();
    mirror.Accept(ends.responder.Reply(*mirror.TakeQuestion()));
    const std::uint64_t generation = mirror.State().generation;

    ends.source->Replace("I all new\n");
    ends.Drive();
    const RowsHere rows = mirror.Rows(generation, 200, 10);

    CHECK(rows.stale);
    CHECK(rows.rows.empty());
    CHECK(mirror.State().generation == generation + 1);
    CHECK(mirror.State().end_row == 1);
}

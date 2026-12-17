// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The responder: the end of an exchange that is beside the session. Streams
// are written in the letter format of support/letter_levels.h.
//
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>
#include <variant>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "support/letter_levels.h"
#include "support/test_matchers.h"
#include "taildex/exchange.h"
#include "taildex/format.h"
#include "taildex/memory_source.h"
#include "taildex/responder.h"
#include "taildex/session.h"
#include "taildex/view.h"

using taildex::MemorySource;
using taildex::Level;
using taildex::Answer;
using taildex::AskerId;
using taildex::DriveBudget;
using taildex::Filter;
using taildex::Leave;
using taildex::Left;
using taildex::Look;
using taildex::Question;
using taildex::Refusal;
using taildex::Refused;
using taildex::Responder;
using taildex::ResponderOptions;
using taildex::Row;
using taildex::RowRange;
using taildex::Seen;
using taildex::Session;
using taildex::StreamOptions;
using taildex::ViewHeld;
using taildex::ViewState;
using taildex::Wanted;

namespace {

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
constexpr std::uint64_t kNoRow = std::numeric_limits<std::uint64_t>::max();
constexpr AskerId kAsker = 7;

// A session over two streams the test goes on writing to, and a responder on
// it.
struct Far {
    Far() : Far(ResponderOptions{}) {}

    explicit Far(const ResponderOptions& options) : responder(session, options) {
        taildex::testing::AddTestMatchers(session);
        for (MemorySource*& source : sources) {
            StreamOptions stream_options;
            stream_options.format = std::make_shared<taildex::testing::LetterLevels>();
            auto owned = std::make_unique<MemorySource>("");
            source = owned.get();
            session.AddStream("stream", std::move(owned), std::move(stream_options));
        }
    }

    // Writes to the first stream and drives until it is all in every view.
    void Write(const std::string& text) {
        sources[0]->Append(text);
        DriveToTheEnd();
    }

    void WriteLines(int count) {
        std::string text;
        for (int line = 0; line < count; ++line) text += "I line " + std::to_string(line) + "\n";
        Write(text);
    }

    void DriveToTheEnd() {
        responder.Drive(DriveBudget{kNoBudget, kNoBudget});
        responder.Drive(DriveBudget{kNoBudget, kNoBudget});
    }

    Answer Ask(const Look& look) {
        Question question;
        question.id = ++last_id;
        question.what = look;
        return responder.Reply(question);
    }

    // The answer to a Look that must be answered.
    Seen See(const Look& look) {
        const Answer answer = Ask(look);
        REQUIRE(std::holds_alternative<Seen>(answer.what));
        return std::get<Seen>(answer.what);
    }

    std::array<MemorySource*, 2> sources = {nullptr, nullptr};
    Session session;
    Responder responder;
    std::uint64_t last_id = 0;
};

Look LookOf(AskerId asker) {
    Look look;
    look.asker = asker;
    look.filter_serial = 1;
    return look;
}

Filter OnlyErrors() {
    Filter filter;
    filter.levels.fill(false);
    filter.levels[LevelIndex(Level::kError)] = true;
    return filter;
}

Filter WithWord(std::string word) {
    Filter filter;
    filter.words = {std::move(word)};
    return filter;
}

// The texts of an answer's rows, in the order of their row numbers.
std::vector<std::string> Texts(std::vector<Row> rows) {
    std::sort(rows.begin(), rows.end(), [](const Row& a, const Row& b) { return a.row < b.row; });

    std::vector<std::string> texts;
    for (const Row& row : rows) texts.push_back(row.text);

    return texts;
}

using Lines = std::vector<std::string>;

Refusal WhyRefused(const Answer& answer) {
    REQUIRE(std::holds_alternative<Refused>(answer.what));
    return std::get<Refused>(answer.what).why;
}

}  // namespace

TEST_CASE("an asker that has not asked before is given a view, and told where it stands") {
    Far far;
    far.Write("I one\nE two\n");

    const Seen first = far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    const Seen second = far.See(LookOf(kAsker));

    // The view is made by the first question and filled by the next drive.
    CHECK(first.asker == kAsker);
    CHECK(first.filter_serial == 1);
    CHECK(first.state.end_row == 0);
    CHECK(second.state.generation == first.state.generation);
    CHECK(second.state.end_row == 2);
    CHECK(second.state.caught_up);
    CHECK(far.responder.Views().size() == 1);
}

TEST_CASE("an answer carries the id of its question") {
    Far far;
    Question question;
    question.id = 4711;
    question.what = LookOf(kAsker);

    const Answer answer = far.responder.Reply(question);

    CHECK(answer.id == 4711);
    CHECK(answer.protocol == taildex::kProtocol);
}

TEST_CASE("each asker has a view of its own, with its own filter") {
    Far far;
    far.Write("I one\nE two\n");
    Look errors = LookOf(8);
    errors.filter = OnlyErrors();
    far.See(LookOf(kAsker));
    far.See(errors);
    far.DriveToTheEnd();

    const Seen all = far.See(LookOf(kAsker));
    const Seen only_errors = far.See(errors);

    CHECK(all.state.end_row == 2);
    CHECK(only_errors.state.end_row == 1);
    CHECK(all.state.generation != only_errors.state.generation);
    CHECK(far.responder.Views().size() == 2);
}

TEST_CASE("a filter with a higher serial is applied, and the answer says which the view has") {
    Far far;
    far.Write("I one\nE two\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    const Seen before = far.See(LookOf(kAsker));
    Look errors = LookOf(kAsker);
    errors.filter = OnlyErrors();
    errors.filter_serial = 2;

    const Seen at_once = far.See(errors);
    far.DriveToTheEnd();
    const Seen after = far.See(errors);

    CHECK(at_once.filter_serial == 2);
    CHECK(at_once.state.generation != before.state.generation);
    CHECK(at_once.state.end_row == 0);
    CHECK(after.state.end_row == 1);
}

TEST_CASE("a filter whose serial is not higher is left alone, so the same question twice does not start a view over") {
    Far far;
    far.Write("I one\nE two\n");
    Look errors = LookOf(kAsker);
    errors.filter = OnlyErrors();
    errors.filter_serial = 5;
    far.See(errors);
    far.DriveToTheEnd();
    const Seen before = far.See(errors);
    Look older = LookOf(kAsker);
    older.filter_serial = 4;

    const Seen again = far.See(errors);
    const Seen after_older = far.See(older);

    CHECK(again.state.generation == before.state.generation);
    CHECK(again.state.end_row == 1);
    CHECK(after_older.state.generation == before.state.generation);
    CHECK(after_older.filter_serial == 5);
    CHECK(after_older.state.end_row == 1);
}

TEST_CASE("under the same number, a filter that differs in any part is applied and the same filter is not") {
    Far far;
    far.Write("I one\nE two\n");
    Look look = LookOf(kAsker);
    look.filter.words = {"one"};
    look.filter.streams_left_out = {1};
    std::uint64_t generation = far.See(look).state.generation;
    const auto starts_the_view_over = [&far, &generation](const Look& asked) {
        const std::uint64_t now = far.See(asked).state.generation;
        const bool started_over = now != generation;
        generation = now;
        return started_over;
    };

    const bool the_same_again = starts_the_view_over(look);
    look.filter.words = {"two"};
    const bool other_words = starts_the_view_over(look);
    look.filter.streams_left_out = {0};
    const bool other_streams = starts_the_view_over(look);
    look.filter.levels[LevelIndex(Level::kInfo)] = false;
    const bool other_levels = starts_the_view_over(look);
    const bool the_last_again = starts_the_view_over(look);

    CHECK_FALSE(the_same_again);
    CHECK(other_words);
    CHECK(other_streams);
    CHECK(other_levels);
    CHECK_FALSE(the_last_again);
}

TEST_CASE("rows are given when the question is of the view's generation, and not when it is of another") {
    Far far;
    far.Write("I one\nI two\nI three\nI four\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    const Seen state = far.See(LookOf(kAsker));
    Look look = LookOf(kAsker);
    look.rows = {RowRange{1, 2}};

    look.generation = state.state.generation;
    const Seen of_this_generation = far.See(look);
    look.generation = state.state.generation + 1;
    const Seen of_another = far.See(look);

    CHECK(Texts(of_this_generation.rows) == Lines{"I two", "I three"});
    CHECK(of_another.rows.empty());
}

TEST_CASE("rows at the end are given whatever generation the question is of") {
    Far far;
    far.Write("I one\nI two\nI three\nI four\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    Look look = LookOf(kAsker);
    look.rows_at_end = 3;

    const Seen seen = far.See(look);
    look.rows_at_end = 100;
    const Seen more_than_there_are = far.See(look);

    CHECK(Texts(seen.rows) == Lines{"I two", "I three", "I four"});
    CHECK(seen.rows.front().row == 1);
    CHECK(more_than_there_are.rows.size() == 4);
}

TEST_CASE("an asker that holds the end it knows is sent only the rows that came since") {
    Far far;
    far.Write("I one\nI two\nI three\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    Look look = LookOf(kAsker);
    look.generation = far.See(LookOf(kAsker)).state.generation;
    look.rows_at_end = 10;
    look.rows_at_end_from = 3;

    const Seen nothing_new = far.See(look);
    far.Write("I four\nI five\n");
    const Seen two_new = far.See(look);
    look.rows_at_end = 1;
    const Seen only_the_last = far.See(look);
    look.rows_at_end = 10;
    look.rows_at_end_from = 1'000;
    const Seen holds_more_than_there_is = far.See(look);
    look.generation += 1;
    const Seen of_another_generation = far.See(look);

    CHECK(nothing_new.rows.empty());
    CHECK(Texts(two_new.rows) == Lines{"I four", "I five"});
    CHECK(Texts(only_the_last.rows) == Lines{"I five"});
    CHECK(holds_more_than_there_is.rows.empty());
    // What it holds is of a generation that is gone: it is sent the end.
    CHECK(of_another_generation.rows.size() == 5);
}

TEST_CASE("a row is in an answer once, however what was asked for overlaps") {
    Far far;
    far.Write("I one\nI two\nI three\nI four\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    Look look = LookOf(kAsker);
    look.generation = far.See(LookOf(kAsker)).state.generation;
    look.rows_at_end = 2;
    look.rows = {RowRange{0, 3}, RowRange{1, 3}, RowRange{0, 4}};

    const Seen seen = far.See(look);

    CHECK(Texts(seen.rows) == Lines{"I one", "I two", "I three", "I four"});
}

TEST_CASE("ranges that are outside the view, or as large as a number can be, give what the view has of them") {
    Far far;
    far.Write("I one\nI two\nI three\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    Look look = LookOf(kAsker);
    look.generation = far.See(LookOf(kAsker)).state.generation;

    look.rows = {RowRange{3, 5}, RowRange{kNoRow, kNoRow}, RowRange{kNoRow, 1}, RowRange{100, 0}};
    const Seen outside = far.See(look);
    look.rows = {RowRange{1, kNoRow}};
    const Seen to_the_end = far.See(look);
    look.rows = {};
    look.rows_at_end = kNoRow;
    const Seen all_at_end = far.See(look);

    CHECK(outside.rows.empty());
    CHECK(Texts(to_the_end.rows) == Lines{"I two", "I three"});
    CHECK(all_at_end.rows.size() == 3);
}

TEST_CASE("an answer carries no more rows than it may, the end first") {
    ResponderOptions options;
    options.max_rows_per_answer = 5;
    Far far(options);
    far.WriteLines(20);
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    Look look = LookOf(kAsker);
    look.generation = far.See(LookOf(kAsker)).state.generation;
    look.rows = {RowRange{0, 10}};
    look.rows_at_end = 3;

    const Seen seen = far.See(look);

    CHECK(Texts(seen.rows) == Lines{"I line 0", "I line 1", "I line 17", "I line 18", "I line 19"});
}

TEST_CASE("an answer stops adding rows once their text is past its limit, and always carries one") {
    ResponderOptions options;
    options.max_text_bytes_per_answer = 20;
    Far far(options);
    far.WriteLines(20);
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    Look look = LookOf(kAsker);
    look.generation = far.See(LookOf(kAsker)).state.generation;
    look.rows = {RowRange{0, 10}};

    const Seen seen = far.See(look);
    options.max_text_bytes_per_answer = 0;
    Far stingy(options);
    stingy.WriteLines(3);
    stingy.See(LookOf(kAsker));
    stingy.DriveToTheEnd();
    look.generation = stingy.See(LookOf(kAsker)).state.generation;
    const Seen one = stingy.See(look);

    // Eight bytes a row: the third takes the text past twenty.
    CHECK(Texts(seen.rows) == Lines{"I line 0", "I line 1", "I line 2"});
    CHECK(Texts(one.rows) == Lines{"I line 0"});
}

TEST_CASE("the record a row is in is given for a row of the view's generation") {
    Far far;
    far.Write("I one\nE two\n  under two\n  more\nI three\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    Look look = LookOf(kAsker);
    look.generation = far.See(LookOf(kAsker)).state.generation;

    look.record_of = 2;
    const Seen found = far.See(look);
    look.record_of = 5;
    const Seen outside = far.See(look);
    look.record_of = 2;
    look.generation += 1;
    const Seen of_another_generation = far.See(look);

    REQUIRE(found.record.has_value());
    CHECK(found.record->row == 2);
    CHECK(found.record->record.first_row == 1);
    CHECK(found.record->record.row_count == 3);
    CHECK_FALSE(outside.record.has_value());
    CHECK_FALSE(of_another_generation.record.has_value());
}

TEST_CASE("the row a line is, is given whatever generation the asker knew, once the view has come to the line") {
    Far far;
    far.Write("I one\nE two\n  under two\nI three\nE four\n");
    Look look = LookOf(kAsker);
    look.filter = OnlyErrors();
    look.row_of = taildex::LineOfStream{0, 4};

    // Nothing is looked at yet: the line may be in the view, and is not known to be.
    const Seen too_soon = far.See(look);
    far.DriveToTheEnd();

    // The asker knows of no generation at all, and is answered.
    const Seen found = far.See(look);
    look.row_of = taildex::LineOfStream{0, 3};
    const Seen left_out = far.See(look);
    look.row_of = taildex::LineOfStream{0, 9};
    const Seen no_such_line = far.See(look);
    look.row_of = taildex::LineOfStream{5, 0};
    const Seen no_such_stream = far.See(look);

    CHECK_FALSE(too_soon.line.has_value());
    REQUIRE(found.line.has_value());
    CHECK(found.line->line == taildex::LineOfStream{0, 4});
    CHECK(found.line->where.row == 2);
    CHECK(found.line->where.is_in_view);
    // "I three" is not in a view of errors: the error after it is where to look.
    REQUIRE(left_out.line.has_value());
    CHECK(left_out.line->where.row == 2);
    CHECK_FALSE(left_out.line->where.is_in_view);
    CHECK_FALSE(no_such_line.line.has_value());
    CHECK_FALSE(no_such_stream.line.has_value());
}

TEST_CASE("counts and streams are given when they are asked for") {
    Far far;
    far.Write("I one\nE two\nE three\n");
    Look look = LookOf(kAsker);

    const Seen plain = far.See(look);
    look.counts = Wanted::kYes;
    look.streams = Wanted::kYes;
    const Seen with_both = far.See(look);

    CHECK_FALSE(plain.counts.has_value());
    CHECK_FALSE(plain.streams.has_value());
    REQUIRE(with_both.counts.has_value());
    CHECK(with_both.counts->by_level[LevelIndex(Level::kError)] == 2);
    CHECK(with_both.counts->by_level[LevelIndex(Level::kInfo)] == 1);
    REQUIRE(with_both.streams.has_value());
    CHECK(with_both.streams->size() == 2);
    CHECK(with_both.streams->front().line_count == 3);
}

TEST_CASE("a question of another protocol is refused, with its id") {
    Far far;
    Question question;
    question.protocol = taildex::kProtocol + 1;
    question.id = 9;
    question.what = LookOf(kAsker);

    const Answer answer = far.responder.Reply(question);

    CHECK(WhyRefused(answer) == Refusal::kUnknownProtocol);
    CHECK(answer.id == 9);
    CHECK(far.responder.Views().empty());
}

TEST_CASE("a new asker is refused when as many views are held as may be, and the ones that have a view are not") {
    ResponderOptions options;
    options.max_views = 2;
    Far far(options);
    far.See(LookOf(1));
    far.See(LookOf(2));

    const Answer third = far.Ask(LookOf(3));
    const Answer first_again = far.Ask(LookOf(1));
    far.responder.Drop(2);
    const Answer third_again = far.Ask(LookOf(3));

    CHECK(WhyRefused(third) == Refusal::kTooManyViews);
    CHECK(std::holds_alternative<Seen>(first_again.what));
    CHECK(std::holds_alternative<Seen>(third_again.what));
}

TEST_CASE("fewer views allowed than are held drops none, and lets no new asker in until fewer are held") {
    Far far;
    far.See(LookOf(1));
    far.See(LookOf(2));
    far.See(LookOf(3));
    ResponderOptions fewer = far.responder.Options();
    fewer.max_views = 2;

    far.responder.SetOptions(fewer);
    const Answer held_before = far.Ask(LookOf(3));
    const Answer new_asker = far.Ask(LookOf(4));
    far.responder.Drop(1);
    const Answer still_as_many_as_may_be = far.Ask(LookOf(4));
    far.responder.Drop(2);
    const Answer fewer_than_may_be = far.Ask(LookOf(4));

    CHECK(std::holds_alternative<Seen>(held_before.what));
    CHECK(WhyRefused(new_asker) == Refusal::kTooManyViews);
    CHECK(WhyRefused(still_as_many_as_may_be) == Refusal::kTooManyViews);
    CHECK(std::holds_alternative<Seen>(fewer_than_may_be.what));
    CHECK(far.responder.Options().max_views == 2);
}

TEST_CASE("a smaller filter allowed than a held view has refuses its asker, and the view goes quiet") {
    Far far;
    Look look = LookOf(1);
    look.filter.words = {"one", "two", "three"};
    far.See(look);
    ResponderOptions smaller = far.responder.Options();
    smaller.max_filter_words = 2;

    far.responder.SetOptions(smaller);
    far.DriveToTheEnd();
    const Answer answer = far.Ask(look);
    const std::vector<ViewHeld> held = far.responder.Views();

    CHECK(WhyRefused(answer) == Refusal::kFilterTooLarge);
    REQUIRE(held.size() == 1);
    CHECK(held[0].drives_since_asked == 2);
}

TEST_CASE("smaller answers allowed are what the next answer is") {
    Far far;
    far.WriteLines(100);
    Look look = LookOf(1);
    look.rows = {{0, 50}};
    far.See(look);
    far.DriveToTheEnd();
    look.generation = far.See(look).state.generation;
    const std::size_t rows_before = far.See(look).rows.size();
    ResponderOptions smaller = far.responder.Options();
    smaller.max_rows_per_answer = 7;

    far.responder.SetOptions(smaller);
    const std::size_t rows_after = far.See(look).rows.size();

    CHECK(rows_before == 50);
    CHECK(rows_after == 7);
}

TEST_CASE("a filter's matcher runs beside the session, and the asker is shown what it lets through") {
    Far far;
    far.Write("I one\n  wanted\nI two\nE wanted too\n");
    Look look = LookOf(1);
    look.filter.matcher = "has";
    look.filter.matcher_argument = "wanted";
    far.See(look);
    far.DriveToTheEnd();
    look.generation = far.See(look).state.generation;
    look.rows = {{0, 10}};

    const Seen seen = far.See(look);

    Lines texts;
    for (const Row& row : seen.rows) texts.push_back(row.text);
    CHECK(texts == Lines{"I one", "  wanted", "E wanted too"});
}

TEST_CASE("a filter that names a matcher the session was not given is refused, and makes no view") {
    Far far;
    Look look = LookOf(1);
    look.filter.matcher = "nobody gave this";

    const Answer answer = far.Ask(look);

    CHECK(WhyRefused(answer) == Refusal::kUnknownMatcher);
    CHECK(far.responder.Views().empty());
}

TEST_CASE("an argument a matcher does not take is refused with what the matcher said, as much as a refusal carries") {
    ResponderOptions options;
    options.max_refusal_detail_bytes = 8;
    Far far(options);
    Look look = LookOf(1);
    look.filter.matcher = "lines";
    look.filter.matcher_argument = "many";

    const Answer answer = far.Ask(look);

    CHECK(WhyRefused(answer) == Refusal::kBadMatcherArgument);
    CHECK(std::get<Refused>(answer.what).detail == "not a nu");
    CHECK(far.responder.Views().empty());
}

TEST_CASE("a view that is held keeps its filter when the next one cannot be applied") {
    Far far;
    far.Write("I one\nE two\n");
    Look look = LookOf(1);
    look.filter = OnlyErrors();
    far.See(look);
    far.DriveToTheEnd();
    const ViewState before = far.See(look).state;
    Look bad = look;
    bad.filter_serial = 2;
    bad.filter.matcher = "lines";
    bad.filter.matcher_argument = "many";

    const Answer refused = far.Ask(bad);
    const ViewState after = far.See(look).state;

    CHECK(WhyRefused(refused) == Refusal::kBadMatcherArgument);
    CHECK(after.generation == before.generation);
    CHECK(after.end_row == 1);
}

TEST_CASE("another matcher or another argument under the same serial is another filter") {
    Far far;
    far.Write("I alpha\nI beta\nI end\n");
    Look look = LookOf(1);
    look.filter.matcher = "has";
    look.filter.matcher_argument = "alpha";
    far.See(look);
    far.DriveToTheEnd();
    const ViewState first = far.See(look).state;
    look.filter.matcher_argument = "beta";

    far.See(look);
    far.DriveToTheEnd();
    look.rows = {{0, 10}};
    look.generation = far.See(look).state.generation;
    const Seen seen = far.See(look);

    CHECK(seen.state.generation != first.generation);
    REQUIRE(seen.rows.size() == 1);
    CHECK(seen.rows[0].text == "I beta");

    // And another matcher with the same argument.
    look.filter.matcher = "lines";
    look.filter.matcher_argument = "1";
    look.rows.clear();
    far.See(look);
    far.DriveToTheEnd();
    const ViewState by_has = seen.state;
    look.filter.matcher = "has";
    far.See(look);
    far.DriveToTheEnd();
    const ViewState by_lines_then_has = far.See(look).state;

    CHECK(by_lines_then_has.generation > by_has.generation + 1);
    CHECK(by_lines_then_has.end_row == 0);
}

TEST_CASE("an asker whose matcher threw is told so, and is shown a view again when it asks with a later filter") {
    Far far;
    far.Write("I one\nI boom\nI end\n");
    Look look = LookOf(1);
    look.filter.matcher = "throws";
    look.filter.matcher_argument = "boom";
    const Answer made = far.Ask(look);
    far.DriveToTheEnd();

    const Answer failed = far.Ask(look);
    const Answer failed_again = far.Ask(look);
    look.filter_serial = 2;
    look.filter.matcher_argument = "nothing says this";
    far.See(look);
    far.DriveToTheEnd();

    CHECK(std::holds_alternative<Seen>(made.what));
    CHECK(WhyRefused(failed) == Refusal::kMatcherFailed);
    CHECK(std::get<Refused>(failed.what).detail == "thrown at boom");
    CHECK(WhyRefused(failed_again) == Refusal::kMatcherFailed);
    CHECK(far.See(look).state.end_row == 3);
}

TEST_CASE("what a refusal carries of the matcher's words is cut between characters") {
    ResponderOptions options;
    options.max_refusal_detail_bytes = 5;
    Far far(options);
    far.session.AddMatcher("says", [](std::string_view) {
        taildex::MatcherMade made;
        made.error = "caf\xC3\xA9 \xE2\x82\xAC!";
        return made;
    });
    Look whole = LookOf(1);
    whole.filter.matcher = "says";
    const Answer five_bytes = far.Ask(whole);
    ResponderOptions shorter = options;
    shorter.max_refusal_detail_bytes = 4;
    far.responder.SetOptions(shorter);
    const Answer four_bytes = far.Ask(whole);
    shorter.max_refusal_detail_bytes = 8;
    far.responder.SetOptions(shorter);
    const Answer eight_bytes = far.Ask(whole);

    CHECK(std::get<Refused>(five_bytes.what).detail == "caf\xC3\xA9");
    CHECK(std::get<Refused>(four_bytes.what).detail == "caf");
    CHECK(std::get<Refused>(eight_bytes.what).detail == "caf\xC3\xA9 ");
}

TEST_CASE("a matcher's name and argument longer than the responder takes are refused") {
    ResponderOptions options;
    options.max_matcher_name_bytes = 3;
    options.max_matcher_argument_bytes = 5;
    Far far(options);
    Look long_name = LookOf(1);
    long_name.filter.matcher = "lines";
    long_name.filter.matcher_argument = "2";
    Look long_argument = LookOf(2);
    long_argument.filter.matcher = "has";
    long_argument.filter.matcher_argument = "123456";
    Look at_the_limits = LookOf(3);
    at_the_limits.filter.matcher = "has";
    at_the_limits.filter.matcher_argument = "12345";

    CHECK(WhyRefused(far.Ask(long_name)) == Refusal::kFilterTooLarge);
    CHECK(WhyRefused(far.Ask(long_argument)) == Refusal::kFilterTooLarge);
    CHECK(std::holds_alternative<Seen>(far.Ask(at_the_limits).what));
}

TEST_CASE("a filter larger than the responder takes is refused, and makes no view") {
    ResponderOptions options;
    options.max_filter_words = 2;
    options.max_filter_word_bytes = 4;
    options.max_filter_streams = 1;
    options.max_filter_stream_names = 2;
    options.max_filter_stream_name_bytes = 5;
    Far far(options);
    Look many_names = LookOf(5);
    many_names.filter.stream_names = {"a", "b", "c"};
    Look long_name = LookOf(6);
    long_name.filter.stream_names = {"abcdef"};
    Look many_words = LookOf(1);
    many_words.filter.words = {"a", "b", "c"};
    Look long_word = LookOf(2);
    long_word.filter.words = {"abcde"};
    Look many_streams = LookOf(3);
    many_streams.filter.streams_left_out = {0, 1};
    Look at_the_limits = LookOf(4);
    at_the_limits.filter.words = {"abcd", "b"};
    at_the_limits.filter.streams_left_out = {1};
    at_the_limits.filter.stream_names = {"abcde", "b"};

    CHECK(WhyRefused(far.Ask(many_names)) == Refusal::kFilterTooLarge);
    CHECK(WhyRefused(far.Ask(long_name)) == Refusal::kFilterTooLarge);
    CHECK(WhyRefused(far.Ask(many_words)) == Refusal::kFilterTooLarge);
    CHECK(WhyRefused(far.Ask(long_word)) == Refusal::kFilterTooLarge);
    CHECK(WhyRefused(far.Ask(many_streams)) == Refusal::kFilterTooLarge);
    CHECK(far.responder.Views().empty());
    CHECK(std::holds_alternative<Seen>(far.Ask(at_the_limits).what));
}

TEST_CASE("an asker that leaves has its view dropped, and one that asks again is given another") {
    Far far;
    far.Write("I one\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    const Seen before = far.See(LookOf(kAsker));
    Question leave;
    leave.id = 3;
    leave.what = Leave{kAsker};

    const Answer left = far.responder.Reply(leave);
    const std::size_t views_after_leaving = far.responder.Views().size();
    const Answer left_again = far.responder.Reply(leave);
    const Seen after = far.See(LookOf(kAsker));

    REQUIRE(std::holds_alternative<Left>(left.what));
    CHECK(std::get<Left>(left.what).asker == kAsker);
    CHECK(left.id == 3);
    CHECK(views_after_leaving == 0);
    CHECK(std::holds_alternative<Left>(left_again.what));
    CHECK(after.state.generation != before.state.generation);
    CHECK(after.state.end_row == 0);
}

TEST_CASE("a responder says how many drives have gone by since each view was asked about") {
    Far far;
    far.See(LookOf(1));
    far.See(LookOf(2));

    far.responder.Drive(DriveBudget{kNoBudget, kNoBudget});
    far.responder.Drive(DriveBudget{kNoBudget, kNoBudget});
    far.See(LookOf(2));
    far.responder.Drive(DriveBudget{kNoBudget, kNoBudget});

    const std::vector<ViewHeld> views = far.responder.Views();
    REQUIRE(views.size() == 2);
    CHECK(views[0].asker == 1);
    CHECK(views[0].drives_since_asked == 3);
    CHECK(views[1].asker == 2);
    CHECK(views[1].drives_since_asked == 1);
}

TEST_CASE("a view that was dropped is made again by its asker's next question, with another generation") {
    Far far;
    far.Write("I one\nI two\n");
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    const Seen before = far.See(LookOf(kAsker));

    far.responder.Drop(kAsker);
    far.responder.Drop(kAsker);
    const std::size_t views_when_dropped = far.responder.Views().size();
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();
    const Seen after = far.See(LookOf(kAsker));

    CHECK(views_when_dropped == 0);
    CHECK(after.state.generation != before.state.generation);
    CHECK(after.state.end_row == 2);
}

TEST_CASE("a view made for an asker never has the generation the asker says it holds") {
    Far far;
    std::uint64_t last_given = far.See(LookOf(1)).state.generation;
    far.responder.Drop(1);

    // The asker says it holds the very generation the next view would get.
    for (int round = 0; round < 6; ++round) {
        Look look = LookOf(2);
        look.generation = last_given + 1;
        const Seen seen = far.See(look);
        far.responder.Drop(2);

        INFO("round " << round);
        CHECK(seen.state.generation != look.generation);
        last_given = seen.state.generation;
    }
}

TEST_CASE("a responder has nothing to do once its session has nothing to read and every view has looked at all its rows") {
    Far far;
    std::string text;
    for (int line = 0; line < 200; ++line) text += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(text);
    Look look = LookOf(kAsker);
    look.filter = WithWord("line");

    const bool with_nothing_read = far.responder.HasNothingToDo();
    far.responder.Drive(DriveBudget{kNoBudget, 0});
    const bool with_no_view = far.responder.HasNothingToDo();
    far.See(look);
    const bool with_a_view_not_advanced = far.responder.HasNothingToDo();
    far.responder.Drive(DriveBudget{kNoBudget, 500});
    const bool with_a_view_behind = far.responder.HasNothingToDo();
    far.DriveToTheEnd();
    const bool with_all_done = far.responder.HasNothingToDo();
    // A stream that cannot be read keeps a view from having caught up, and
    // leaves nothing to do all the same.
    far.sources[1]->MakeUnreadable("permission denied");
    far.DriveToTheEnd();

    CHECK_FALSE(with_nothing_read);
    CHECK(with_no_view);
    CHECK_FALSE(with_a_view_not_advanced);
    CHECK_FALSE(with_a_view_behind);
    CHECK(with_all_done);
    CHECK(far.responder.HasNothingToDo());
    CHECK_FALSE(far.See(look).state.caught_up);
}


TEST_CASE("a drive reads the streams and gives every view the same budget of its own") {
    Far far;
    std::string text;
    for (int line = 0; line < 200; ++line) text += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(text);
    Look one = LookOf(1);
    one.filter = WithWord("line");
    Look two = LookOf(2);
    two.filter = WithWord("line");
    far.See(one);
    far.See(two);

    const taildex::ViewState session_state = far.responder.Drive(DriveBudget{kNoBudget, 0});
    far.responder.Drive(DriveBudget{0, 500});
    const Seen first = far.See(one);
    const Seen second = far.See(two);

    // Each row of a word filter costs a unit and its text.
    CHECK(session_state.end_row == 200);
    CHECK(first.state.end_row > 0);
    CHECK(first.state.end_row < 200);
    CHECK(second.state.end_row == first.state.end_row);
}

TEST_CASE("a view says how much it holds") {
    Far far;
    far.WriteLines(100);
    far.See(LookOf(kAsker));
    far.DriveToTheEnd();

    const std::vector<ViewHeld> views = far.responder.Views();

    REQUIRE(views.size() == 1);
    CHECK(views.front().memory_bytes > 0);
}

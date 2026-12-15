// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "format/format.h"
#include "session/session.h"
#include "synth/synthetic_log.h"
#include "taildex/memory_source.h"
#include "taildex/source.h"

using taildex::MemorySource;
using taildex::SourceCondition;
using taildex::format::Level;
using taildex::session::RecordRows;
using taildex::session::Row;
using taildex::session::RowsRead;
using taildex::session::Session;
using taildex::session::StreamOptions;
using taildex::session::StreamState;
using taildex::session::ViewState;

namespace {

using namespace std::chrono_literals;

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
constexpr std::size_t kEveryRow = std::numeric_limits<std::size_t>::max();

const std::string kPythonLog =
    "2026-12-14 07:40:29,782 - planner.route - INFO - frame queue depth 3\n"
    "2026-12-14 07:40:29,782 - planner.route - ERROR - lookup failed\n"
    "Traceback (most recent call last):\n"
    "KeyError: 'missing'\n"
    "2026-12-14 07:40:29,782 - root - WARNING - carrying on\n";

StreamOptions PythonOptions() {
    StreamOptions options;
    options.format = taildex::format::PythonLoggingFormat(0s);
    return options;
}

// A session over one stream the test goes on writing to.
struct OneStream {
    explicit OneStream(std::string text, StreamOptions options = {}) {
        auto owned = std::make_unique<MemorySource>(std::move(text));
        source = owned.get();
        session.AddStream("app", std::move(owned), std::move(options));
    }

    MemorySource* source = nullptr;
    Session session;
};

std::vector<std::string> TextsOf(Session& session) {
    std::vector<std::string> texts;
    for (const Row& row : session.ReadRows(session.State().generation, 0, kEveryRow).rows) {
        texts.push_back(row.text);
    }

    return texts;
}

// Somebody looking at a view, who knows only what view states tell: what
// they hold is updated from the difference between the state they saw last
// and the state they see now, and from nothing else.
class Onlooker {
 public:
    void Look(Session& session) {
        const ViewState now = session.State();

        if (now.generation != seen_.generation) {
            texts_.clear();
            seen_ = ViewState{};
            seen_.generation = now.generation;
        }

        const RowsRead added = session.ReadRows(now.generation, seen_.end_row, kEveryRow);
        for (const Row& row : added.rows) texts_.push_back(row.text);
        seen_ = now;
    }

    [[nodiscard]] const std::vector<std::string>& Texts() const { return texts_; }

 private:
    ViewState seen_;
    std::vector<std::string> texts_;
};

}  // namespace

TEST_CASE("a session has nothing to read once every stream is read up or cannot be read") {
    Session session;
    std::string text;
    for (int line = 0; line < 500; ++line) text += "line " + std::to_string(line) + "\n";
    auto unreadable = std::make_unique<MemorySource>("three\n");
    MemorySource* const broken = unreadable.get();
    session.AddStream("readable", std::make_unique<MemorySource>(text), StreamOptions{});
    session.AddStream("unreadable", std::move(unreadable), StreamOptions{});
    broken->MakeUnreadable("permission denied");

    const bool before_any_poll = session.HasNothingToRead();
    session.Poll(100);
    const bool on_a_small_budget = session.HasNothingToRead();
    const ViewState state = session.Poll(kNoBudget);
    const bool when_read = session.HasNothingToRead();
    session.AddStream("added later", std::make_unique<MemorySource>("late\n"), StreamOptions{});
    const bool with_a_stream_not_looked_at = session.HasNothingToRead();
    session.Poll(kNoBudget);

    // It has not caught up, and never will: one stream cannot be read. But
    // polling it again would do nothing.
    CHECK_FALSE(before_any_poll);
    CHECK_FALSE(on_a_small_budget);
    CHECK_FALSE(state.caught_up);
    CHECK(state.end_row == 500);
    CHECK(when_read);
    CHECK_FALSE(with_a_stream_not_looked_at);
    CHECK(session.HasNothingToRead());
}

TEST_CASE("a session with no stream has nothing to read") {
    const Session session;

    CHECK(session.HasNothingToRead());
}

TEST_CASE("a session with no stream has an empty view") {
    Session session;

    const ViewState state = session.Poll(kNoBudget);

    CHECK(state.end_row == 0);
    CHECK(state.first_row == 0);
    CHECK(state.caught_up);
}

TEST_CASE("the rows of a view are the lines of its stream") {
    OneStream one("one\ntwo\n\nfour\n");

    const ViewState state = one.session.Poll(kNoBudget);

    CHECK(state.end_row == 4);
    CHECK(state.caught_up);
    CHECK(TextsOf(one.session) == std::vector<std::string>{"one", "two", "", "four"});
}

TEST_CASE("a row says what its format read off it, and takes its level from the index") {
    OneStream one(kPythonLog, PythonOptions());
    const ViewState state = one.session.Poll(kNoBudget);

    const RowsRead read = one.session.ReadRows(state.generation, 0, kEveryRow);

    REQUIRE(read.rows.size() == 5);
    const Row& error = read.rows[1];
    CHECK(error.row == 1);
    CHECK(error.line == 1);
    CHECK(error.starts_record);
    CHECK(error.level == Level::kError);
    CHECK(error.time_nanos == std::optional<std::int64_t>(1'797'234'029'782'000'000));
    CHECK(error.name == "planner.route");
    CHECK(error.text.substr(error.message_offset) == "lookup failed");

    // A row that carries a record on is as severe, and has nothing of its own.
    const Row& traceback = read.rows[2];
    CHECK_FALSE(traceback.starts_record);
    CHECK(traceback.level == Level::kError);
    CHECK_FALSE(traceback.time_nanos.has_value());
    CHECK(traceback.name.empty());
    CHECK(traceback.message_offset == 0);
    CHECK(traceback.text == "Traceback (most recent call last):");
}

TEST_CASE("a row's level is the index's, not a second reading of its text") {
    // The level of this line is past what a format is shown when the line is
    // indexed, so the index has none for it. Reading the whole text again
    // would find ERROR, and the row would then disagree with what the view
    // counts and filters by.
    const std::string long_name(taildex::index::kClassifyBytes, 'n');
    OneStream one("2026-12-14 07:40:29,782 - " + long_name + " - ERROR - out of reach\n", PythonOptions());
    const ViewState state = one.session.Poll(kNoBudget);

    const RowsRead read = one.session.ReadRows(state.generation, 0, 1);

    REQUIRE(read.rows.size() == 1);
    CHECK(read.rows[0].starts_record);
    CHECK(read.rows[0].level == Level::kNone);
    CHECK(read.rows[0].name == long_name);
}

TEST_CASE("new lines are new rows at the end, and no row before them changes") {
    OneStream one("one\ntwo\n");
    const ViewState before = one.session.Poll(kNoBudget);

    one.source->Append("three\nfour\n");
    const ViewState after = one.session.Poll(kNoBudget);

    CHECK(after.generation == before.generation);
    CHECK(before.end_row == 2);
    CHECK(after.end_row == 4);
    CHECK(TextsOf(one.session) == std::vector<std::string>{"one", "two", "three", "four"});
}

TEST_CASE("a poll reads no more than its budget, and polls add up to the whole stream") {
    OneStream one("one\ntwo\nthree\nfour\nfive\n");

    const ViewState first = one.session.Poll(5);
    ViewState state = first;
    int polls = 1;
    while (!state.caught_up) {
        state = one.session.Poll(5);
        ++polls;
    }

    CHECK(first.end_row == 1);
    CHECK_FALSE(first.caught_up);
    CHECK(polls > 2);
    CHECK(state.end_row == 5);
    CHECK(state.generation == first.generation);
}

TEST_CASE("a stream that is not the one that was read starts a new generation") {
    OneStream one("one\ntwo\nthree\n");
    const ViewState before = one.session.Poll(kNoBudget);

    one.source->Truncate(0);
    one.source->Append("alpha\nbeta\n");
    const ViewState after = one.session.Poll(kNoBudget);

    CHECK(after.generation != before.generation);
    CHECK(after.end_row == 2);
    CHECK(TextsOf(one.session) == std::vector<std::string>{"alpha", "beta"});
}

TEST_CASE("rows asked for by a generation that is gone are not given") {
    OneStream one("one\ntwo\nthree\n");
    const ViewState before = one.session.Poll(kNoBudget);
    one.source->Replace("alpha\n");
    const ViewState after = one.session.Poll(kNoBudget);

    const RowsRead stale = one.session.ReadRows(before.generation, 0, kEveryRow);

    CHECK(stale.stale);
    CHECK(stale.rows.empty());
    CHECK(stale.state.generation == after.generation);
    CHECK(stale.state.end_row == 1);
}

TEST_CASE("somebody who looked at one session is not taken in by the next, when the next starts elsewhere") {
    // A session is dropped when nobody looks, and made again when somebody
    // does. Whoever kept looking across that has row numbers of the first in
    // hand, and the second may hold the same streams in another order.
    taildex::session::SessionOptions later;
    later.first_generation = 1000;
    Session first;
    Session second(later);
    first.AddStream("app", std::make_unique<MemorySource>("one\ntwo\n"), StreamOptions{});
    second.AddStream("app", std::make_unique<MemorySource>("two\none\n"), StreamOptions{});
    const ViewState seen = first.Poll(kNoBudget);
    const ViewState now = second.Poll(kNoBudget);

    const RowsRead asked_with_the_old_generation = second.ReadRows(seen.generation, 0, kEveryRow);

    CHECK(now.generation == 1000);
    CHECK(seen.generation != now.generation);
    CHECK(asked_with_the_old_generation.stale);
    CHECK(asked_with_the_old_generation.rows.empty());
}

TEST_CASE("a session's generations go on from where it was told to start") {
    taildex::session::SessionOptions options;
    options.first_generation = 41;
    Session session(options);
    auto owned = std::make_unique<MemorySource>("one\n");
    MemorySource* const source = owned.get();
    session.AddStream("app", std::move(owned), StreamOptions{});
    const ViewState before = session.Poll(kNoBudget);

    source->Replace("two\n");
    const ViewState after = session.Poll(kNoBudget);

    CHECK(before.generation == 41);
    CHECK(after.generation == 42);
}

TEST_CASE("a read gives the rows the view has, and no more than were asked for") {
    OneStream one("one\ntwo\nthree\nfour\n");
    const ViewState state = one.session.Poll(kNoBudget);

    const RowsRead middle = one.session.ReadRows(state.generation, 1, 2);
    const RowsRead past_the_end = one.session.ReadRows(state.generation, 3, 10);
    const RowsRead beyond = one.session.ReadRows(state.generation, 9, 10);

    REQUIRE(middle.rows.size() == 2);
    CHECK(middle.rows[0].text == "two");
    CHECK(middle.rows[1].row == 2);
    REQUIRE(past_the_end.rows.size() == 1);
    CHECK(past_the_end.rows[0].text == "four");
    CHECK(beyond.rows.empty());
    CHECK_FALSE(beyond.stale);
}

TEST_CASE("the record of a row is the rows from its first line to its last") {
    OneStream one(kPythonLog, PythonOptions());
    const ViewState state = one.session.Poll(kNoBudget);

    const std::optional<RecordRows> of_its_first_row = one.session.RecordOf(state.generation, 1);
    const std::optional<RecordRows> of_its_last_row = one.session.RecordOf(state.generation, 3);
    const std::optional<RecordRows> of_a_single_row = one.session.RecordOf(state.generation, 4);

    REQUIRE(of_its_first_row.has_value());
    CHECK(of_its_first_row->first_row == 1);
    CHECK(of_its_first_row->row_count == 3);
    REQUIRE(of_its_last_row.has_value());
    CHECK(of_its_last_row->first_row == 1);
    CHECK(of_its_last_row->row_count == 3);
    REQUIRE(of_a_single_row.has_value());
    CHECK(of_a_single_row->first_row == 4);
    CHECK(of_a_single_row->row_count == 1);
}

TEST_CASE("there is no record of a row the view does not have") {
    OneStream one("one\ntwo\n");
    const ViewState state = one.session.Poll(kNoBudget);

    CHECK_FALSE(one.session.RecordOf(state.generation, 2).has_value());
    CHECK_FALSE(one.session.RecordOf(state.generation + 1, 0).has_value());
}

TEST_CASE("a session says what each stream was when it last looked") {
    OneStream one("one\ntwo\n");
    one.session.Poll(kNoBudget);
    const std::vector<StreamState> readable = one.session.Streams();

    one.source->MakeUnreadable("permission denied");
    const ViewState state = one.session.Poll(kNoBudget);
    const std::vector<StreamState> unreadable = one.session.Streams();

    REQUIRE(readable.size() == 1);
    CHECK(readable[0].name == "app");
    CHECK(readable[0].condition == SourceCondition::kReadable);
    CHECK(readable[0].line_count == 2);
    CHECK(readable[0].caught_up);
    REQUIRE(unreadable.size() == 1);
    CHECK(unreadable[0].condition == SourceCondition::kUnreadable);
    CHECK(unreadable[0].error == "permission denied");
    // What was read is still there, and the view does not claim to be whole.
    CHECK(state.end_row == 2);
    CHECK_FALSE(state.caught_up);
}

TEST_CASE("a row whose text cannot be read says why and keeps what the index knows of it") {
    OneStream one(kPythonLog, PythonOptions());
    const ViewState state = one.session.Poll(kNoBudget);

    one.source->MakeUnreadable("input/output error");
    const RowsRead read = one.session.ReadRows(state.generation, 1, 1);

    REQUIRE(read.rows.size() == 1);
    CHECK(read.rows[0].error == "input/output error");
    CHECK(read.rows[0].text.empty());
    CHECK(read.rows[0].starts_record);
    CHECK(read.rows[0].level == Level::kError);
}

TEST_CASE("a session counts the records in its view, by level and by stream") {
    Session session;
    session.AddStream(
        "first",
        std::make_unique<MemorySource>(
            "2026-12-14 07:40:29,782 - a - INFO - one\n"
            "  under one\n"
            "2026-12-14 07:40:29,783 - a - ERROR - two\n"
            "Traceback (most recent call last):\n"
            "2026-12-14 07:40:29,784 - a - ERROR - three\n"),
        PythonOptions());
    session.AddStream(
        "second",
        std::make_unique<MemorySource>("no timestamp here\n2026-12-14 07:40:29,785 - b - WARNING - four\n"),
        PythonOptions());

    const ViewState state = session.Poll(kNoBudget);
    const taildex::session::Counts counts = session.CountsSoFar();

    // Seven rows, five records: the lines under a record are not records.
    CHECK(counts.generation == state.generation);
    CHECK(counts.end_row == 7);
    CHECK(counts.by_level[static_cast<std::size_t>(Level::kInfo)] == 1);
    CHECK(counts.by_level[static_cast<std::size_t>(Level::kError)] == 2);
    CHECK(counts.by_level[static_cast<std::size_t>(Level::kWarn)] == 1);
    CHECK(counts.by_level[static_cast<std::size_t>(Level::kNone)] == 1);
    CHECK(counts.by_stream == std::vector<std::uint64_t>{3, 2});
}

TEST_CASE("a record is counted when its first line is a row, the last one too") {
    OneStream one("2026-12-14 07:40:29,782 - a - ERROR - the only record\n", PythonOptions());

    one.session.Poll(kNoBudget);

    CHECK(one.session.CountsSoFar().by_level[static_cast<std::size_t>(Level::kError)] == 1);
}

TEST_CASE("lines read after their record was placed are not counted as another record") {
    Session session;
    auto first = std::make_unique<MemorySource>("2026-12-14 07:40:29,782 - a - INFO - one\n");
    auto second = std::make_unique<MemorySource>("");
    MemorySource* const first_source = first.get();
    MemorySource* const second_source = second.get();
    session.AddStream("first", std::move(first), PythonOptions());
    session.AddStream("second", std::move(second), PythonOptions());
    session.Poll(kNoBudget);
    second_source->Append("2026-12-14 07:40:29,783 - b - ERROR - two\n");
    session.Poll(kNoBudget);

    // The rest of the first record, read after the other stream's row.
    first_source->Append("  under one\n");
    const ViewState state = session.Poll(kNoBudget);
    const taildex::session::Counts counts = session.CountsSoFar();

    CHECK(state.end_row == 3);
    CHECK(counts.by_level[static_cast<std::size_t>(Level::kInfo)] == 1);
    CHECK(counts.by_stream == std::vector<std::uint64_t>{1, 1});
}

TEST_CASE("counts are of the rows the view has, at every step, and start again with a generation") {
    std::mt19937_64 random(41);
    OneStream one("", PythonOptions());

    for (int step = 0; step < 300; ++step) {
        const std::uint64_t what = random() % 10;
        if (what < 5) {
            one.source->Append(what % 2 == 0 ? "2026-12-14 07:40:29,782 - a - ERROR - e\n" : "  under\n");
        } else if (what == 5) {
            one.source->Replace("2026-12-14 07:40:29,782 - a - INFO - i\n");
        } else {
            one.session.Poll(random() % 90);

            // Counted again from the rows themselves.
            const taildex::session::Counts counts = one.session.CountsSoFar();
            const RowsRead rows = one.session.ReadRows(counts.generation, 0, kEveryRow);
            std::uint64_t errors = 0;
            std::uint64_t records = 0;
            for (const Row& row : rows.rows) {
                if (row.starts_record) ++records;
                if (row.starts_record && row.level == Level::kError) ++errors;
            }

            INFO("step " << step);
            REQUIRE(counts.end_row == rows.rows.size());
            REQUIRE(counts.by_level[static_cast<std::size_t>(Level::kError)] == errors);
            REQUIRE(counts.by_stream == std::vector<std::uint64_t>{records});
        }
    }
}

TEST_CASE("a session says how far its generations got, so that the next one can start above") {
    taildex::session::SessionOptions options;
    options.first_generation = 10;
    Session first(options);
    auto owned = std::make_unique<MemorySource>("one\n");
    MemorySource* const source = owned.get();
    first.AddStream("app", std::move(owned), StreamOptions{});
    const std::uint64_t at_the_start = first.LastGeneration();
    first.Poll(kNoBudget);
    source->Replace("two\n");
    first.Poll(kNoBudget);
    source->Replace("three\n");
    const ViewState last_state = first.Poll(kNoBudget);

    CHECK(at_the_start == 10);
    CHECK(last_state.generation == 12);
    CHECK(first.LastGeneration() == 12);
}

TEST_CASE("what a session holds for a flood grows with its lines and with nothing else") {
    const taildex::synth::GeneratedLog short_flood = taildex::synth::Generate(taildex::synth::FloodSpec(300));
    const taildex::synth::GeneratedLog long_flood = taildex::synth::Generate(taildex::synth::FloodSpec(1200));
    OneStream shorter(short_flood.text, PythonOptions());
    OneStream longer(long_flood.text, PythonOptions());

    const ViewState short_state = shorter.session.Poll(kNoBudget);
    const ViewState long_state = longer.session.Poll(kNoBudget);

    const double short_bytes_a_row =
        static_cast<double>(shorter.session.MemoryBytes()) / static_cast<double>(short_state.end_row);
    const double long_bytes_a_row =
        static_cast<double>(longer.session.MemoryBytes()) / static_cast<double>(long_state.end_row);
    CHECK(long_state.end_row == 4 * short_state.end_row);
    CHECK(long_bytes_a_row < 3.0);
    CHECK(long_bytes_a_row <= short_bytes_a_row);
}

TEST_CASE("somebody who knows only the view's states ends up holding the view") {
    // Whatever happens to the stream, and whenever they look.
    std::mt19937_64 random(31);

    for (int round = 0; round < 200; ++round) {
        OneStream one("");
        Onlooker onlooker;
        int next_line = 0;

        for (int step = 0; step < 60; ++step) {
            const std::uint64_t what = random() % 10;
            if (what < 6) {
                for (std::uint64_t lines = random() % 5; lines > 0; --lines) {
                    one.source->Append("line " + std::to_string(next_line++) + "\n");
                }
            } else if (what == 6) {
                one.source->Truncate(0);
            } else if (what == 7) {
                one.source->Replace("replaced " + std::to_string(next_line++) + "\n");
            } else {
                one.session.Poll(1 + random() % 40);
                if (random() % 2 == 0) onlooker.Look(one.session);
            }
        }

        while (!one.session.Poll(kNoBudget).caught_up) {
        }
        onlooker.Look(one.session);

        INFO("round " << round);
        REQUIRE(onlooker.Texts() == TextsOf(one.session));
    }
}

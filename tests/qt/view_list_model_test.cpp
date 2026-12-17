// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The Qt list model of a view, under QAbstractItemModelTester, which fails
// when a model's signals and its answers disagree. The tester is in its
// fatal mode, so a failure ends the process and the test with it.
//
// The model is fed two ways. With the view in this process, by LocalViews.
// With the view somewhere else, by the test, over a wire that loses, repeats
// and reorders (support/bad_wire.h). Streams are written in the letter format
// of support/letter_levels.h.
//
#include <algorithm>
#include <array>
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <variant>
#include <vector>

#include <QAbstractItemModel>
#include <QAbstractItemModelTester>
#include <QCoreApplication>
#include <QModelIndex>
#include <QObject>
#include <QString>
#include <QTest>
#include <QVariant>
#include <catch2/catch_test_macros.hpp>

#include "support/bad_wire.h"
#include "support/letter_levels.h"
#include "support/test_matchers.h"
#include "taildex/exchange.h"
#include "taildex/format.h"
#include "taildex/matcher.h"
#include "taildex/memory_source.h"
#include "taildex/mirror.h"
#include "taildex/qt/local_views.h"
#include "taildex/qt/view_list_model.h"
#include "taildex/responder.h"
#include "taildex/session.h"
#include "taildex/source.h"
#include "taildex/view.h"

#include "rigs.h"

namespace {

using taildex::MemorySource;
using taildex::Level;
using taildex::qt::LocalViews;
using taildex::qt::LocalViewsOptions;
using taildex::qt::ViewListModel;
using taildex::Answer;
using taildex::AskerId;
using taildex::DriveBudget;
using taildex::Filter;
using taildex::MirrorOptions;
using taildex::Question;
using taildex::Responder;
using taildex::Row;
using taildex::Seen;
using taildex::Session;
using taildex::StreamOptions;
using taildex::View;
using taildex::testing::Again;
using taildex::testing::BadWire;


using taildex::qt_testing::AnswerOf;
using taildex::qt_testing::AskedId;
using taildex::qt_testing::Far;
using taildex::qt_testing::IsHere;
using taildex::qt_testing::kAsker;
using taildex::qt_testing::kNoBudget;
using taildex::qt_testing::Lines;
using taildex::qt_testing::Local;
using taildex::qt_testing::NextRandom;
using taildex::qt_testing::OnlyErrors;
using taildex::qt_testing::Remote;
using taildex::qt_testing::RowOf;
using taildex::qt_testing::Signals;
using taildex::qt_testing::SmallMirror;
using taildex::qt_testing::TextAt;

}  // namespace

// ------------------------------------------------- a view in this process

TEST_CASE("a model of a view in this process shows the view's rows") {
    Local local;
    local.far.sources[0]->Append("I one\nE two\n  under two\n");

    local.TickToTheEnd();

    CHECK(local.Texts() == Lines{"I one", "E two", "  under two"});
    CHECK(local.model->caughtUp());
    CHECK(local.model->viewRowCount() == 3);
}

TEST_CASE("rows that arrive are inserted at the end of the model, and the rest stay") {
    Local local;
    local.far.sources[0]->Append("I one\nI two\n");
    local.TickToTheEnd();
    const Signals sent(*local.model);

    local.far.sources[0]->Append("I three\nI four\nI five\n");
    local.views.Tick();

    CHECK(sent.insertions == 1);
    CHECK(sent.inserted_first == 2);
    CHECK(sent.inserted_last == 4);
    CHECK(sent.resets == 0);
    CHECK(local.Texts() == Lines{"I one", "I two", "I three", "I four", "I five"});
}

TEST_CASE("a tick that finds nothing new sends the model nothing") {
    Local local;
    local.far.sources[0]->Append("I one\nI two\n");
    local.TickToTheEnd();
    const Signals sent(*local.model);

    local.views.Tick();
    local.views.Tick();

    CHECK(sent.All() == 0);
}

TEST_CASE("a stream that is replaced resets the model") {
    Local local;
    local.far.sources[0]->Append("I one\nI two\nI three\n");
    local.TickToTheEnd();
    const Signals sent(*local.model);

    local.far.sources[0]->Replace("I alpha\n");
    local.TickToTheEnd();

    CHECK(sent.resets >= 1);
    CHECK(local.Texts() == Lines{"I alpha"});
}

TEST_CASE("a flood sends the model one insertion a tick, however many lines it brought") {
    Local local;
    local.TickToTheEnd();
    const Signals sent(*local.model);

    for (int tick = 0; tick < 10; ++tick) {
        std::string lines;
        for (int line = 0; line < 500; ++line) lines += "retry " + std::to_string(line) + "\n";
        local.far.sources[0]->Append(lines);
        local.views.Tick();
    }

    CHECK(local.model->rowCount() == 5000);
    CHECK(sent.insertions == 10);
    CHECK(sent.All() == 10);
}

TEST_CASE("another filter resets the model once, and it fills again") {
    Local local;
    local.far.sources[0]->Append("I one\nE two\n");
    local.TickToTheEnd();
    const Signals sent(*local.model);

    local.model->SetFilter(OnlyErrors());
    const int rows_when_emptied = local.model->rowCount();
    local.TickToTheEnd();

    CHECK(sent.resets == 1);
    CHECK(rows_when_emptied == 0);
    CHECK(local.Texts() == Lines{"E two"});
}

TEST_CASE("with the view in this process no row is ever empty, and nothing is said from inside a read") {
    Local local;
    std::string lines;
    for (int line = 0; line < 3'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    local.far.sources[0]->Append(lines);
    local.TickToTheEnd();
    const Signals sent(*local.model);
    std::uint64_t random = 0x9E3779B97F4A7C15ULL;

    bool all_here = true;
    for (int read = 0; read < 500; ++read) {
        const int row = static_cast<int>(NextRandom(random) % 3'000);
        all_here = all_here && IsHere(*local.model, row) && TextAt(*local.model, row) == "I line " + std::to_string(row);
    }

    CHECK(all_here);
    CHECK(sent.All() == 0);
}

TEST_CASE("the model of a view in this process stays right through anything that happens") {
    // Qt's checker is watching throughout.
    Local local;
    std::uint64_t random = 0x2545F4914F6CDD1DULL;
    Filter filter;

    for (int step = 0; step < 3000; ++step) {
        const std::uint64_t what = NextRandom(random) % 12;
        MemorySource& source = *local.far.sources[NextRandom(random) % 2];
        if (what < 5) {
            source.Append(NextRandom(random) % 3 == 0 ? "E line\n" : (NextRandom(random) % 2 == 0 ? "I line\n" : "  under\n"));
        } else if (what == 5) {
            source.Truncate(NextRandom(random) % 20);
        } else if (what == 6) {
            source.Replace("E replaced\n");
        } else if (what == 7) {
            filter = NextRandom(random) % 2 == 0 ? OnlyErrors() : Filter{};
            local.model->SetFilter(filter);
        } else if (what == 8 && local.model->rowCount() > 0) {
            (void)TextAt(*local.model, static_cast<int>(NextRandom(random) % static_cast<std::uint64_t>(local.model->rowCount())));
        } else {
            local.views.SetBudget(DriveBudget{1 + NextRandom(random) % 60, NextRandom(random) % 40});
            local.views.Tick();
        }
    }
    local.TickToTheEnd();

    CHECK(local.Texts() == local.far.Texts(filter));
}

TEST_CASE("a tick reads and advances as much as its budget allows") {
    Local local;
    std::string lines;
    for (int line = 0; line < 500; ++line) lines += "I line " + std::to_string(line) + "\n";
    local.far.sources[0]->Append(lines);

    local.views.SetBudget(DriveBudget{100, kNoBudget});
    local.views.Tick();
    local.views.Tick();
    const int rows_on_a_small_budget = local.model->rowCount();
    local.TickToTheEnd();

    CHECK(rows_on_a_small_budget > 0);
    CHECK(rows_on_a_small_budget < 500);
    CHECK(local.model->rowCount() == 500);
}

TEST_CASE("models are named from the name their maker was told, one after another") {
    Far far;
    LocalViewsOptions options;
    options.first_asker = 50;
    LocalViews views(far.responder, options);

    const std::unique_ptr<ViewListModel> first(views.NewModel(nullptr));
    const std::unique_ptr<ViewListModel> second(views.NewModel(nullptr));

    CHECK(first->Asker() == 50);
    CHECK(second->Asker() == 51);
}

TEST_CASE("a model that is destroyed has its view dropped") {
    Far far;
    LocalViews views(far.responder);
    std::unique_ptr<ViewListModel> first(views.NewModel(nullptr));
    std::unique_ptr<ViewListModel> second(views.NewModel(nullptr));
    views.Tick();
    const std::size_t views_with_both = far.responder.Views().size();

    first.reset();
    views.Tick();

    CHECK(views_with_both == 2);
    REQUIRE(far.responder.Views().size() == 1);
    CHECK(far.responder.Views().front().asker == second->Asker());
}

TEST_CASE("a model that is refused the view it held is reset once, and has no rows") {
    Local local;
    local.far.sources[0]->Append("I one\nE two\nI three\n");
    Filter with_words;
    with_words.words = {"one", "o"};
    local.model->SetFilter(with_words);
    local.TickToTheEnd();
    const int rows_held = local.model->rowCount();
    const Signals sent(*local.model);
    taildex::ResponderOptions fewer_words = local.far.responder.Options();
    fewer_words.max_filter_words = 1;

    local.far.responder.SetOptions(fewer_words);
    local.TickToTheEnd();

    CHECK(rows_held == 1);
    CHECK(sent.resets == 1);
    CHECK(local.model->rowCount() == 0);
    REQUIRE(local.model->WhyRefused().has_value());
    CHECK(local.model->WhyRefused()->why == taildex::Refusal::kFilterTooLarge);
}

TEST_CASE("a model whose matcher threw is reset, has no rows, and says what was thrown") {
    Local local;
    taildex::testing::AddTestMatchers(local.far.session);
    local.far.sources[0]->Append("I one\nI two\n");
    Filter filter;
    filter.matcher = "throws";
    filter.matcher_argument = "boom";
    local.model->SetFilter(filter);
    local.TickToTheEnd();
    const int rows_held = local.model->rowCount();

    local.far.sources[0]->Append("I boom\n");
    local.TickToTheEnd();

    CHECK(rows_held == 2);
    CHECK(local.model->rowCount() == 0);
    REQUIRE(local.model->WhyRefused().has_value());
    CHECK(local.model->WhyRefused()->why == taildex::Refusal::kMatcherFailed);
    CHECK(local.model->WhyRefused()->detail == "thrown at boom");
}

TEST_CASE("a filter set on a model is taken across at once, not at the next tick") {
    int argc = 1;
    char name[] = "taildex_qt_tests";
    char* argv[] = {name, nullptr};
    QCoreApplication application(argc, argv);
    Far far;
    far.sources[0]->Append("I one\nE two\n");
    LocalViewsOptions options;
    options.tick = std::chrono::hours(1);
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));
    views.Tick();
    views.Tick();
    views.Start();
    const int rows_unfiltered = model->rowCount();

    // The next tick is an hour away.
    model->SetFilter(OnlyErrors());
    for (int turn = 0; turn < 200 && model->rowCount() != 1; ++turn) QTest::qWait(1);
    const int rows_of_errors = model->rowCount();
    views.SetTicking(taildex::qt::Ticking::kPaused);
    model->SetFilter(Filter{});
    QTest::qWait(30);

    // And while the ticks are paused, a filter that is set waits with them.
    CHECK(rows_unfiltered == 2);
    CHECK(rows_of_errors == 1);
    CHECK(model->rowCount() == 0);
}

TEST_CASE("how far apart ticks are can be changed while they run") {
    int argc = 1;
    char name[] = "taildex_qt_tests";
    char* argv[] = {name, nullptr};
    QCoreApplication application(argc, argv);
    Far far;
    LocalViewsOptions options;
    options.tick = std::chrono::hours(1);
    LocalViews views(far.responder, options);
    int ticks = 0;
    QObject::connect(&views, &LocalViews::ticked, [&ticks] { ++ticks; });

    // An hour apart: none comes. Then five milliseconds apart: they come,
    // and the one that was waiting an hour does not have to be waited for.
    views.Start();
    QTest::qWait(60);
    const int ticks_an_hour_apart = ticks;
    views.SetTick(std::chrono::milliseconds(5));
    QTest::qWait(200);
    const int ticks_five_milliseconds_apart = ticks;
    views.SetTick(std::chrono::hours(1));
    QTest::qWait(60);

    CHECK(ticks_an_hour_apart == 0);
    CHECK(ticks_five_milliseconds_apart >= 5);
    CHECK(ticks == ticks_five_milliseconds_apart);
}

TEST_CASE("a longer wait between ticks, set while a log is being read, does not hold the reading up") {
    int argc = 1;
    char name[] = "taildex_qt_tests";
    char* argv[] = {name, nullptr};
    QCoreApplication application(argc, argv);
    Far far;
    std::string lines;
    for (int line = 0; line < 20'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    LocalViewsOptions options;
    options.tick = std::chrono::milliseconds(5);
    options.work_for = std::chrono::milliseconds(1);
    options.budget = DriveBudget{4'096, 4'096};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));

    views.Tick();
    const bool done_after_one = views.HasNothingToDo();
    views.Start();
    views.SetTick(std::chrono::hours(1));
    for (int turn = 0; turn < 2'000 && !views.HasNothingToDo(); ++turn) QTest::qWait(1);

    CHECK_FALSE(done_after_one);
    CHECK(views.HasNothingToDo());
    CHECK(model->rowCount() == 20'000);
}

// A matcher that takes its time over every line: fifty microseconds, by the
// clock, so that it is as slow in a build that is checked as in one that is
// not.
class SlowMatcher final : public taildex::Matcher {
 public:
    void Begin() override {}
    bool Take(std::string_view) override {
        const auto until = std::chrono::steady_clock::now() + std::chrono::microseconds(50);
        while (std::chrono::steady_clock::now() < until) {
        }
        return true;
    }
};

TEST_CASE("a slow matcher makes drives smaller, not ticks longer") {
    Far far;
    far.session.AddMatcher("slow", [](std::string_view) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<SlowMatcher>();
        return made;
    });
    std::string lines;
    for (int line = 0; line < 12'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    // A budget that would take all of it in one drive, six tenths of a
    // second of matching, and a tick that is to work for five milliseconds.
    LocalViewsOptions options;
    options.work_for = std::chrono::milliseconds(5);
    options.budget = DriveBudget{kNoBudget, 1024 * 1024};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));
    Filter filter;
    filter.matcher = "slow";
    model->SetFilter(filter);

    views.Tick();
    views.Tick();
    std::vector<std::chrono::nanoseconds> tick_times;
    for (int tick = 0; tick < 10'000 && !views.HasNothingToDo(); ++tick) {
        const auto started = std::chrono::steady_clock::now();
        views.Tick();
        tick_times.push_back(std::chrono::steady_clock::now() - started);
    }

    // With the budget as it was set, the first drive would have done it all.
    // It took many ticks instead, and once the budget had come down, the
    // usual one was short.
    REQUIRE(views.HasNothingToDo());
    CHECK(model->rowCount() == 12'000);
    REQUIRE(tick_times.size() > 20);
    std::sort(tick_times.begin(), tick_times.end());
    CHECK(tick_times[tick_times.size() / 2] < std::chrono::milliseconds(40));
}

TEST_CASE("a drive that took too long is followed by smaller ones, with no rest between") {
    Far far;
    far.session.AddMatcher("slow", [](std::string_view) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<SlowMatcher>();
        return made;
    });
    std::string lines;
    for (int line = 0; line < 12'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    LocalViewsOptions options;
    options.work_for = std::chrono::milliseconds(5);
    options.budget = DriveBudget{kNoBudget, 1024 * 1024};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));
    Filter filter;
    filter.matcher = "slow";
    model->SetFilter(filter);
    views.Tick();
    views.Tick();
    const bool was_still_working = !views.HasNothingToDo();

    // A budget set while it works is used whole at once: a drive of it is a
    // thousand lines and more, fifty milliseconds of matching, and what is
    // left is ten such drives. Halved until a drive fits, it is many more.
    views.SetBudget(DriveBudget{kNoBudget, 16 * 1024});
    int ticks = 0;
    do {
        views.Tick();
        ++ticks;
    } while (!views.HasNothingToDo() && ticks < 100'000);

    REQUIRE(was_still_working);
    CHECK(model->rowCount() == 12'000);
    CHECK(ticks > 40);
}

// A source that counts how often it is looked at, which is once a drive.
class CountedSource final : public taildex::Source {
 public:
    explicit CountedSource(std::string text) : inner_(std::move(text)) {}

    taildex::SourceState Stat() override {
        ++looks;
        return inner_.Stat();
    }
    taildex::Chunk Read(std::uint64_t offset, std::size_t max) override { return inner_.Read(offset, max); }

    int looks = 0;

 private:
    MemorySource inner_;
};

TEST_CASE("work that begins small is soon given the whole budget when its drives are quick") {
    Session session;
    std::string lines;
    for (int line = 0; line < 300'000; ++line) lines += "line\n";
    auto owned = std::make_unique<CountedSource>(lines);
    CountedSource* const source = owned.get();
    session.AddStream("stream", std::move(owned), StreamOptions{});
    Responder responder(session);
    LocalViewsOptions options;
    options.work_for = std::chrono::milliseconds(1'000);
    options.budget = DriveBudget{kNoBudget, 64 * 1024};
    LocalViews views(responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));

    for (int tick = 0; tick < 100 && !views.HasNothingToDo(); ++tick) views.Tick();

    // Ten doublings from a thousandth of the budget, and then five drives of
    // all of it. Left at a thousandth it would be thousands.
    REQUIRE(views.HasNothingToDo());
    CHECK(model->rowCount() == 300'000);
    CHECK(source->looks < 100);
}

TEST_CASE("a budget of nothing to read stays nothing, however it is cut") {
    Far far;
    far.sources[0]->Append("I a\nI b\nI c\n");
    LocalViewsOptions options;
    options.work_for = std::chrono::milliseconds(5);
    options.budget = DriveBudget{0, kNoBudget};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));

    for (int tick = 0; tick < 5; ++tick) views.Tick();

    CHECK(model->rowCount() == 0);
}

TEST_CASE("how long a tick works can be changed while it runs") {
    Far far;
    std::string lines;
    for (int line = 0; line < 20'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    LocalViewsOptions options = Local::Options();
    options.budget = DriveBudget{4'096, 4'096};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));

    // One drive a tick reads a little of it. A tick that may work for a
    // minute reads the rest.
    views.Tick();
    const bool done_with_one_drive = views.HasNothingToDo();
    views.SetWorkFor(std::chrono::minutes(1));
    views.Tick();
    views.Tick();

    CHECK_FALSE(done_with_one_drive);
    CHECK(views.HasNothingToDo());
    CHECK(model->rowCount() == 20'000);
}

TEST_CASE("when a tick leaves nothing to do the model holds all of its view, and a page the last counts") {
    Far far;
    std::string lines;
    for (int line = 0; line < 3'000; ++line) lines += (line % 7 == 0 ? "E line " : "I line ") + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    // A drive that reads little and one drive a tick: reading the stream and
    // then filling the filtered view take many ticks each.
    LocalViewsOptions options = Local::Options();
    options.budget = DriveBudget{2'048, 2'048};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));
    // A page: it reads the counts each time the model has heard.
    std::optional<taildex::Counts> counts_read;
    QObject::connect(model.get(), &ViewListModel::heard, [&model, &counts_read] { counts_read = model->CountsSoFar(); });

    // A filter set while the stream is still being read, and then ticks
    // until one says that nothing is left to do.
    views.Tick();
    model->SetFilter(OnlyErrors());
    int ticks = 0;
    do {
        views.Tick();
        ++ticks;
    } while (!views.HasNothingToDo() && ticks < 10'000);

    std::vector<std::string> texts;
    for (int row = 0; row < model->rowCount(); ++row) texts.push_back(TextAt(*model, row));
    REQUIRE(views.HasNothingToDo());
    CHECK(ticks > 10);
    CHECK(model->caughtUp());
    CHECK(texts == far.Texts(OnlyErrors()));
    CHECK(texts.size() == 429);
    REQUIRE(counts_read.has_value());
    CHECK(counts_read->end_row == 3'000);
    CHECK(counts_read->by_level[LevelIndex(Level::kError)] == 429);
    CHECK(counts_read->by_level[LevelIndex(Level::kInfo)] == 2'571);

    // And a filter set when all is quiet: the tick that takes it across has
    // something to do, so the same wait ends with the whole of the new view.
    model->SetFilter(taildex::Filter{});
    int ticks_after = 0;
    do {
        views.Tick();
        ++ticks_after;
    } while (!views.HasNothingToDo() && ticks_after < 10'000);

    CHECK(ticks_after > 1);
    CHECK(model->rowCount() == 3'000);
    CHECK(TextAt(*model, 2'999) == "I line 2999");
}

TEST_CASE("while something is behind, ticks follow one another and a log is read without waiting for the next") {
    int argc = 1;
    char name[] = "taildex_qt_tests";
    char* argv[] = {name, nullptr};
    QCoreApplication application(argc, argv);
    Far far;
    std::string lines;
    for (int line = 0; line < 20'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    // A tick an hour apart, a drive that reads little, and a tick that works
    // for a millisecond: only ticks that follow at once get through this.
    LocalViewsOptions options;
    options.tick = std::chrono::hours(1);
    options.work_for = std::chrono::milliseconds(1);
    options.budget = DriveBudget{4'096, 4'096};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));
    int ticks = 0;
    QObject::connect(&views, &LocalViews::ticked, [&ticks] { ++ticks; });

    views.Tick();
    const bool done_after_one = views.HasNothingToDo();
    views.Start();
    for (int turn = 0; turn < 2'000 && !views.HasNothingToDo(); ++turn) QTest::qWait(1);
    const int ticks_to_catch_up = ticks;
    QTest::qWait(30);

    CHECK_FALSE(done_after_one);
    CHECK(views.HasNothingToDo());
    CHECK(model->caughtUp());
    CHECK(model->rowCount() == 20'000);
    CHECK(ticks_to_catch_up > 2);
    // With nothing to do, the next tick is an hour away.
    CHECK(ticks <= ticks_to_catch_up + 1);
}

TEST_CASE("a tick with time to work goes on driving until nothing is behind") {
    Far far;
    std::string lines;
    for (int line = 0; line < 20'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    LocalViewsOptions options;
    options.work_for = std::chrono::hours(1);
    options.budget = DriveBudget{4'096, 4'096};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));

    const taildex::qt_testing::Signals sent(*model);

    // The first tick's question makes the view; the second fills it.
    views.Tick();
    const bool done_once_the_view_was_made = views.HasNothingToDo();
    views.Tick();

    // A view that was just made has everything to look at.
    CHECK_FALSE(done_once_the_view_was_made);
    CHECK(views.HasNothingToDo());
    CHECK(model->rowCount() == 20'000);
    // Many drives, and the model told once at the end of each tick.
    CHECK(sent.insertions == 1);
}

TEST_CASE("a model that was refused, and a stream that cannot be read, leave nothing to do") {
    Far far;
    far.sources[0]->Append("I one\nI two\n");
    far.sources[1]->MakeUnreadable("permission denied");
    LocalViews views(far.responder);
    const std::unique_ptr<ViewListModel> unreadable_keeps_it_behind(views.NewModel(nullptr));
    const std::unique_ptr<ViewListModel> refused(views.NewModel(nullptr));
    Filter too_many_words;
    too_many_words.words.assign(33, "word");
    refused->SetFilter(too_many_words);

    for (int tick = 0; tick < 4; ++tick) views.Tick();

    // Neither model has caught up, and neither ever will.
    CHECK_FALSE(unreadable_keeps_it_behind->caughtUp());
    CHECK(unreadable_keeps_it_behind->rowCount() == 2);
    REQUIRE(refused->WhyRefused().has_value());
    CHECK(refused->WhyRefused()->why == taildex::Refusal::kFilterTooLarge);
    CHECK(views.HasNothingToDo());
}

TEST_CASE("there is something to do while the session has more to read, or a model's view more to look at") {
    Far far;
    std::string lines;
    for (int line = 0; line < 2'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    LocalViewsOptions options;
    options.work_for = std::chrono::milliseconds(0);
    options.budget = DriveBudget{4'096, kNoBudget};
    LocalViews views(far.responder, options);

    // No model at all, and a session that has read a little.
    views.Tick();
    const bool done_with_the_session_behind = views.HasNothingToDo();
    views.SetBudget(DriveBudget{kNoBudget, 100});
    views.Tick();
    const bool done_with_no_model = views.HasNothingToDo();
    // The session is read up; a view with a word to look for is not.
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));
    Filter with_a_word;
    with_a_word.words = {"line"};
    model->SetFilter(with_a_word);
    views.Tick();
    views.Tick();
    const bool done_with_the_view_behind = views.HasNothingToDo();
    views.SetBudget(DriveBudget{kNoBudget, kNoBudget});
    views.Tick();
    views.Tick();

    CHECK_FALSE(done_with_the_session_behind);
    CHECK(done_with_no_model);
    CHECK_FALSE(done_with_the_view_behind);
    CHECK(views.HasNothingToDo());
    CHECK(model->rowCount() == 2'000);
}

TEST_CASE("a tick with no time to work drives once, however far behind") {
    Far far;
    std::string lines;
    for (int line = 0; line < 20'000; ++line) lines += "I line " + std::to_string(line) + "\n";
    far.sources[0]->Append(lines);
    LocalViewsOptions options;
    options.work_for = std::chrono::milliseconds(0);
    options.budget = DriveBudget{4'096, 4'096};
    LocalViews views(far.responder, options);
    const std::unique_ptr<ViewListModel> model(views.NewModel(nullptr));

    views.Tick();
    views.Tick();
    views.Tick();

    CHECK(model->rowCount() > 0);
    CHECK(model->rowCount() < 2'000);
    CHECK_FALSE(views.HasNothingToDo());
}

TEST_CASE("when the maker of models goes, the views of the models that are left are dropped") {
    Far far;
    auto views = std::make_unique<LocalViews>(far.responder);
    std::unique_ptr<ViewListModel> destroyed_first(views->NewModel(nullptr));
    const std::unique_ptr<ViewListModel> left(views->NewModel(nullptr));
    views->Tick();
    destroyed_first.reset();
    const std::size_t views_before = far.responder.Views().size();

    views.reset();

    CHECK(views_before == 1);
    CHECK(far.responder.Views().empty());
}

TEST_CASE("the tick is a timer that can be paused") {
    int argc = 1;
    char name[] = "taildex_qt_tests";
    char* argv[] = {name, nullptr};
    QCoreApplication application(argc, argv);
    Far far;
    LocalViewsOptions options;
    options.tick = std::chrono::milliseconds(1);
    LocalViews views(far.responder, options);
    int ticks = 0;
    QObject::connect(&views, &LocalViews::ticked, [&ticks] { ++ticks; });

    views.Start();
    for (int turn = 0; turn < 400 && ticks < 3; ++turn) QTest::qWait(5);
    views.SetTicking(taildex::qt::Ticking::kPaused);
    const int ticks_when_paused = ticks;
    QTest::qWait(30);

    CHECK(ticks_when_paused >= 3);
    CHECK(ticks == ticks_when_paused);
}

// --------------------------------------------------- a view somewhere else

TEST_CASE("a row whose text has not arrived is a row all the same, and is said to have changed when it comes") {
    Remote remote;
    std::string lines;
    for (int line = 0; line < 300; ++line) lines += "I line " + std::to_string(line) + "\n";
    remote.far.sources[0]->Append(lines);
    remote.Settle();
    for (const Answer& answer : remote.wire.DeliverEverything()) remote.model.Accept(answer);
    const Signals sent(remote.model);

    const bool here_before = IsHere(remote.model, 100);
    const QVariant text_before = remote.model.data(remote.model.index(100, 0), ViewListModel::TextRole);
    const int said_while_reading = sent.All();
    remote.GoodRound();
    remote.GoodRound();

    CHECK(remote.model.rowCount() == 300);
    CHECK_FALSE(here_before);
    CHECK_FALSE(text_before.isValid());
    CHECK(said_while_reading == 0);
    // The block of 64 that row 100 is in.
    CHECK(sent.changes == 1);
    CHECK(sent.changed_first == 64);
    CHECK(sent.changed_last == 127);
    CHECK(sent.insertions == 0);
    CHECK(IsHere(remote.model, 100));
    CHECK(TextAt(remote.model, 100) == "I line 100");
}

TEST_CASE("rows that come with the news of them are not said to have changed") {
    Remote remote;
    remote.far.sources[0]->Append("I one\nI two\n");
    remote.Settle();
    for (const Answer& answer : remote.wire.DeliverEverything()) remote.model.Accept(answer);
    const Signals sent(remote.model);

    // As a list that sits at the end does, the last row is read.
    (void)TextAt(remote.model, 1);
    remote.far.sources[0]->Append("I three\nI four\n");
    remote.GoodRound();
    remote.GoodRound();
    CHECK(sent.insertions == 1);
    CHECK(sent.inserted_first == 2);
    CHECK(sent.inserted_last == 3);
    CHECK(sent.changes == 0);
    CHECK(IsHere(remote.model, 3));
}

TEST_CASE("a model that lacks rows asks to ask, once, after the read and not within it") {
    int argc = 1;
    char name[] = "taildex_qt_tests";
    char* argv[] = {name, nullptr};
    QCoreApplication application(argc, argv);
    Remote remote;
    std::string lines;
    for (int line = 0; line < 300; ++line) lines += "I line " + std::to_string(line) + "\n";
    remote.far.sources[0]->Append(lines);
    remote.Settle();
    for (const Answer& answer : remote.wire.DeliverEverything()) remote.model.Accept(answer);
    int asked_to_ask = 0;
    QObject::connect(&remote.model, &ViewListModel::wantsToAsk, [&asked_to_ask] { ++asked_to_ask; });

    (void)TextAt(remote.model, 100);
    (void)TextAt(remote.model, 101);
    (void)TextAt(remote.model, 200);
    const int within_the_reads = asked_to_ask;
    QCoreApplication::processEvents();
    QCoreApplication::processEvents();

    CHECK(within_the_reads == 0);
    CHECK(asked_to_ask == 1);
}

TEST_CASE("a model asks to ask again each time it comes to lack rows") {
    int argc = 1;
    char name[] = "taildex_qt_tests";
    char* argv[] = {name, nullptr};
    QCoreApplication application(argc, argv);
    Remote remote;
    std::string lines;
    for (int line = 0; line < 300; ++line) lines += "I line " + std::to_string(line) + "\n";
    remote.far.sources[0]->Append(lines);
    remote.Settle();
    for (const Answer& answer : remote.wire.DeliverEverything()) remote.model.Accept(answer);
    int asked_to_ask = 0;
    QObject::connect(&remote.model, &ViewListModel::wantsToAsk, [&asked_to_ask] { ++asked_to_ask; });

    (void)TextAt(remote.model, 100);
    QCoreApplication::processEvents();
    remote.GoodRound();
    remote.GoodRound();
    for (const Answer& answer : remote.wire.DeliverEverything()) remote.model.Accept(answer);
    (void)TextAt(remote.model, 200);
    QCoreApplication::processEvents();

    CHECK(asked_to_ask == 2);
}

TEST_CASE("an answer that starts another generation resets the model and says no row changed") {
    Remote remote;
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 3, {RowOf(0, "old")}));
    const std::string before = TextAt(remote.model, 0);
    (void)TextAt(remote.model, 1);
    const Signals sent(remote.model);

    remote.model.Accept(AnswerOf(AskedId(remote.model), 9, 0, 3, {RowOf(1, "new")}));

    CHECK(before == "old");
    CHECK(sent.resets == 1);
    CHECK(sent.changes == 0);
    // The row read before the reset is not what the model gives after it.
    CHECK_FALSE(IsHere(remote.model, 0));
    CHECK(TextAt(remote.model, 1) == "new");
}

TEST_CASE("an index of a row the model no longer has reads as nothing") {
    Remote remote;
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 10, {RowOf(9, "nine")}));
    const QModelIndex last = remote.model.index(9, 0);
    const bool here_before = remote.model.data(last, ViewListModel::HereRole).toBool();

    remote.model.Accept(AnswerOf(AskedId(remote.model), 9, 0, 2, {}));

    CHECK(here_before);
    CHECK_FALSE(remote.model.data(last, ViewListModel::HereRole).isValid());
    CHECK_FALSE(remote.model.data(last, ViewListModel::TextRole).isValid());
}

TEST_CASE("a model says when it has heard an answer") {
    Remote remote;
    int heard = 0;
    QObject::connect(&remote.model, &ViewListModel::heard, [&heard] { ++heard; });

    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 3, {}));
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 3, {}));

    CHECK(heard == 2);
}

TEST_CASE("where a line is among the model's rows is given once heard, in the model's rows") {
    Local local;
    local.far.sources[0]->Append("I one\nE two\nI three\nE four\n");
    local.TickToTheEnd();
    local.model->SetFilter(OnlyErrors());
    local.TickToTheEnd();

    const std::optional<taildex::RowOfLine> in_view = local.model->RowOf(taildex::LineOfStream{0, 3});
    const std::optional<taildex::RowOfLine> left_out = local.model->RowOf(taildex::LineOfStream{0, 2});
    const std::optional<taildex::RowOfLine> no_such_line = local.model->RowOf(taildex::LineOfStream{0, 40});

    REQUIRE(in_view.has_value());
    CHECK(in_view->row == 1);
    CHECK(in_view->is_in_view);
    // "I three" is left out: the error after it is where to look.
    REQUIRE(left_out.has_value());
    CHECK(left_out->row == 1);
    CHECK_FALSE(left_out->is_in_view);
    CHECK_FALSE(no_such_line.has_value());
}

TEST_CASE("the record of a model row is given in the model's rows") {
    Remote remote;
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 4, 12, {}));
    Answer with_record = AnswerOf(0, 5, 4, 12, {});
    std::get<Seen>(with_record.what).record = taildex::RecordFound{6, taildex::RecordRows{5, 3}};

    const std::optional<taildex::RecordRows> before = remote.model.RecordOf(2);
    with_record.id = AskedId(remote.model);
    remote.model.Accept(with_record);
    const std::optional<taildex::RecordRows> record = remote.model.RecordOf(2);

    // View rows 5 to 7 are the model's rows 1 to 3.
    CHECK_FALSE(before.has_value());
    REQUIRE(record.has_value());
    CHECK(record->first_row == 1);
    CHECK(record->row_count == 3);
}

TEST_CASE("the record of a row is given no further than the model goes") {
    // Without Qt's checker: it would go through the rows.
    ViewListModel model(kAsker, SmallMirror());
    const std::uint64_t most_rows = static_cast<std::uint64_t>(std::numeric_limits<int>::max());
    model.Accept(AnswerOf(AskedId(model), 5, 0, 5'000'000'000ULL, {}));
    Answer with_record = AnswerOf(0, 5, 0, 5'000'000'000ULL, {});
    std::get<Seen>(with_record.what).record =
        taildex::RecordFound{most_rows - 1, taildex::RecordRows{most_rows - 2, 10}};
    (void)model.RecordOf(std::numeric_limits<int>::max() - 1);
    with_record.id = AskedId(model);

    model.Accept(with_record);

    const std::optional<taildex::RecordRows> record = model.RecordOf(std::numeric_limits<int>::max() - 1);
    REQUIRE(record.has_value());
    CHECK(record->first_row == most_rows - 2);
    CHECK(record->row_count == 2);
}

TEST_CASE("the model of a view somewhere else stays right across a wire that loses, repeats and reorders") {
    // Qt's checker is watching throughout.
    Remote remote;
    std::uint64_t random = 0xD1B54A32D192ED03ULL;
    Filter filter;
    int lines_written = 0;

    for (int step = 0; step < 4000; ++step) {
        const std::uint64_t what = NextRandom(random) % 20;
        MemorySource& source = *remote.far.sources[NextRandom(random) % 2];
        if (what < 6) {
            const char* beginning = NextRandom(random) % 3 == 0 ? "E n" : (NextRandom(random) % 2 == 0 ? "I n" : "  under n");
            source.Append(beginning + std::to_string(++lines_written) + "\n");
        } else if (what == 6) {
            if (NextRandom(random) % 4 == 0) source.Truncate(NextRandom(random) % 20);
        } else if (what == 7) {
            if (NextRandom(random) % 4 == 0) source.Replace("E replaced\n");
        } else if (what == 8) {
            if (NextRandom(random) % 4 == 0) {
                filter = NextRandom(random) % 2 == 0 ? OnlyErrors() : Filter{};
                remote.model.SetFilter(filter);
            }
        } else if (what < 11) {
            remote.far.responder.Drive(DriveBudget{1 + NextRandom(random) % 200, NextRandom(random) % 100});
        } else if (what < 13) {
            remote.Ask();
        } else if (what < 15) {
            remote.wire.DeliverQuestion(NextRandom(random), NextRandom(random) % 4 == 0 ? Again::kYes : Again::kNo);
        } else if (what < 17) {
            const std::optional<Answer> answer = remote.wire.DeliverAnswer(NextRandom(random), NextRandom(random) % 4 == 0 ? Again::kYes : Again::kNo);
            if (answer) remote.model.Accept(*answer);
        } else if (what == 17) {
            if (NextRandom(random) % 2 == 0) {
                remote.wire.LoseAnswer(NextRandom(random));
            } else if (const std::optional<std::uint64_t> lost = remote.wire.LoseQuestion(NextRandom(random))) {
                if (NextRandom(random) % 2 == 0) remote.model.Lost(*lost);
            }
        } else if (what == 18) {
            if (NextRandom(random) % 16 == 0) remote.far.responder.Drop(kAsker);
        } else if (remote.model.rowCount() > 0) {
            (void)TextAt(remote.model, static_cast<int>(NextRandom(random) % static_cast<std::uint64_t>(remote.model.rowCount())));
        }
    }
    remote.Settle();

    const std::vector<std::string> expected = remote.far.Texts(filter);
    REQUIRE(remote.model.rowCount() == static_cast<int>(expected.size()));
    REQUIRE(lines_written > 500);
    for (int row = 0; row < remote.model.rowCount(); ++row) {
        INFO("row " << row);
        REQUIRE(remote.TextOnceHere(row) == expected[static_cast<std::size_t>(row)]);
    }
}

TEST_CASE("rows that go from the start of a view are removed from the start of the model") {
    Remote remote;
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 10, {RowOf(8, "eight"), RowOf(9, "nine")}));
    const Signals sent(remote.model);

    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 4, 12, {RowOf(11, "eleven")}));

    CHECK(sent.removals == 1);
    CHECK(sent.removed_first == 0);
    CHECK(sent.removed_last == 3);
    CHECK(sent.insertions == 1);
    CHECK(sent.inserted_first == 6);
    CHECK(sent.inserted_last == 7);
    CHECK(remote.model.rowCount() == 8);
    CHECK(remote.model.ViewRow(0) == 4);
    CHECK(TextAt(remote.model, 4) == "eight");
    CHECK(TextAt(remote.model, 7) == "eleven");
}

TEST_CASE("a view whose rows are all gone from the start is an empty model that fills from where the view is") {
    Remote remote;
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 3, {}));
    const Signals sent(remote.model);

    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 7, 9, {RowOf(7, "seven"), RowOf(8, "eight")}));

    CHECK(sent.removals == 1);
    CHECK(sent.removed_last == 2);
    CHECK(sent.insertions == 1);
    CHECK(remote.model.rowCount() == 2);
    CHECK(TextAt(remote.model, 0) == "seven");
}

TEST_CASE("a view with more rows than a model can count is shown up to as many as it can") {
    // Without Qt's checker: it would go through the rows.
    ViewListModel model(kAsker, SmallMirror());
    const std::uint64_t rows_in_view = 5'000'000'000ULL;

    model.Accept(AnswerOf(AskedId(model), 5, 0, rows_in_view, {}));
    const int rows_at_first = model.rowCount();
    model.Accept(AnswerOf(AskedId(model), 5, 0, rows_in_view + 10, {}));

    CHECK(rows_at_first == std::numeric_limits<int>::max());
    CHECK(model.rowCount() == std::numeric_limits<int>::max());
    CHECK(model.viewRowCount() == rows_in_view + 10);
}

TEST_CASE("the roles of a row are what the row says") {
    Remote remote;
    Row row = RowOf(0, "caf\xC3\xA9 says: h\xC3\xA9llo");
    row.stream = 3;
    row.line = 17;
    row.starts_record = true;
    row.cut = true;
    row.level = Level::kWarn;
    row.time_nanos = 1'700'000'000'000'000'000LL;
    row.name = "caf\xC3\xA9";
    row.message_offset = 12;
    Row plain = RowOf(1, "more");
    plain.error = "the stream could not be read";
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 2, {row, plain}));
    const QModelIndex first = remote.model.index(0, 0);
    const QModelIndex second = remote.model.index(1, 0);

    CHECK(remote.model.data(first, ViewListModel::TextRole).toString() == QString::fromUtf8("caf\xC3\xA9 says: h\xC3\xA9llo"));
    CHECK(remote.model.data(first, Qt::DisplayRole).toString() == QString::fromUtf8("caf\xC3\xA9 says: h\xC3\xA9llo"));
    CHECK(remote.model.data(first, ViewListModel::HereRole).toBool());
    CHECK(remote.model.data(first, ViewListModel::LevelRole).toInt() == static_cast<int>(Level::kWarn));
    CHECK(remote.model.data(first, ViewListModel::StreamRole).toUInt() == 3);
    CHECK(remote.model.data(first, ViewListModel::LineRole).toULongLong() == 17);
    CHECK(remote.model.data(first, ViewListModel::StartsRecordRole).toBool());
    CHECK(remote.model.data(first, ViewListModel::CutRole).toBool());
    CHECK(remote.model.data(first, ViewListModel::TimeRole).toLongLong() == 1'700'000'000'000'000'000LL);
    CHECK(remote.model.data(first, ViewListModel::NameRole).toString() == QString::fromUtf8("caf\xC3\xA9"));
    // Twelve bytes are eleven characters: the message begins after "café says: ".
    CHECK(remote.model.data(first, ViewListModel::MessageStartRole).toInt() == 11);
    CHECK(remote.model.data(first, ViewListModel::ErrorRole).toString().isEmpty());
    CHECK_FALSE(remote.model.data(second, ViewListModel::TimeRole).isValid());
    CHECK_FALSE(remote.model.data(second, ViewListModel::StartsRecordRole).toBool());
    CHECK(remote.model.data(second, ViewListModel::ErrorRole).toString() == "the stream could not be read");
    CHECK_FALSE(remote.model.data(remote.model.index(0, 0), Qt::DecorationRole).isValid());
    CHECK(remote.model.roleNames().value(ViewListModel::TextRole) == "text");
    CHECK(remote.model.roleNames().value(ViewListModel::MessageStartRole) == "messageStart");
    CHECK(remote.model.roleNames().size() == 11);
}

TEST_CASE("a model says when the view has caught up and when its row count changes") {
    Remote remote;
    int caught_up_changes = 0;
    int row_count_changes = 0;
    QObject::connect(&remote.model, &ViewListModel::caughtUpChanged, [&caught_up_changes] { ++caught_up_changes; });
    QObject::connect(&remote.model, &ViewListModel::viewRowCountChanged, [&row_count_changes] { ++row_count_changes; });
    remote.far.sources[0]->Append("I one\nI two\n");

    remote.Settle();
    const bool caught_up = remote.model.caughtUp();
    remote.GoodRound();

    CHECK(caught_up);
    CHECK(caught_up_changes == 1);
    CHECK(row_count_changes == 1);
}

TEST_CASE("the record of a model row, the counts and the streams are the mirror's, in the model's rows") {
    Local local;
    local.far.sources[0]->Append("I one\nE two\n  under two\n  more\nI three\n");
    local.TickToTheEnd();

    const std::optional<taildex::RecordRows> record = local.model->RecordOf(2);
    const std::optional<taildex::RecordRows> outside = local.model->RecordOf(5);
    const std::optional<taildex::Counts> counts = local.model->CountsSoFar();
    const std::optional<std::vector<taildex::StreamState>> streams = local.model->Streams();

    REQUIRE(record.has_value());
    CHECK(record->first_row == 1);
    CHECK(record->row_count == 3);
    CHECK_FALSE(outside.has_value());
    REQUIRE(counts.has_value());
    CHECK(counts->by_level[LevelIndex(Level::kError)] == 1);
    REQUIRE(streams.has_value());
    CHECK(streams->size() == 2);
}

TEST_CASE("a model passes on a refusal, a loss and its leaving") {
    Remote remote;
    Answer refused;
    refused.id = AskedId(remote.model);
    refused.what = taildex::Refused{taildex::Refusal::kTooManyViews, {}};

    remote.model.Accept(refused);
    const std::optional<taildex::Refused> why = remote.model.WhyRefused();
    const std::uint64_t asked = AskedId(remote.model);
    const bool waits = !remote.model.TakeQuestion().has_value();
    remote.model.Lost(asked);
    const bool asks_after_loss = remote.model.TakeQuestion().has_value();
    const Question leaving = remote.model.Leaving();

    REQUIRE(why.has_value());
    CHECK(why->why == taildex::Refusal::kTooManyViews);
    CHECK(waits);
    CHECK(asks_after_loss);
    CHECK(std::holds_alternative<taildex::Leave>(leaving.what));
    CHECK_FALSE(remote.model.TakeQuestion().has_value());
    CHECK(remote.model.RoundsSinceAnswer() >= 1);
}

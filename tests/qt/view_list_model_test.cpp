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
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <string>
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

#include "format/format.h"
#include "session/exchange.h"
#include "session/mirror.h"
#include "session/responder.h"
#include "session/session.h"
#include "session/view.h"
#include "support/bad_wire.h"
#include "support/letter_levels.h"
#include "taildex/memory_source.h"
#include "taildex/qt/local_views.h"
#include "taildex/qt/view_list_model.h"

namespace {

using taildex::MemorySource;
using taildex::format::Level;
using taildex::qt::LocalViews;
using taildex::qt::LocalViewsOptions;
using taildex::qt::ViewListModel;
using taildex::session::Answer;
using taildex::session::AskerId;
using taildex::session::DriveBudget;
using taildex::session::Filter;
using taildex::session::MirrorOptions;
using taildex::session::Question;
using taildex::session::Responder;
using taildex::session::Row;
using taildex::session::Seen;
using taildex::session::Session;
using taildex::session::StreamOptions;
using taildex::session::View;
using taildex::testing::Again;
using taildex::testing::BadWire;

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
constexpr AskerId kAsker = 7;

Filter OnlyErrors() {
    Filter filter;
    filter.levels.fill(false);
    filter.levels[static_cast<std::size_t>(Level::kError)] = true;
    return filter;
}

MirrorOptions SmallMirror() {
    MirrorOptions options;
    options.rows_kept = 256;
    options.rows_asked_at_once = 64;
    options.rows_at_end = 8;
    options.rounds_before_asking_again = 3;
    return options;
}

// A session over two streams the test goes on writing to, and a responder
// on it.
struct Far {
    Far() : responder(session) {
        for (MemorySource*& source : sources) {
            StreamOptions options;
            options.format = std::make_shared<taildex::testing::LetterLevels>();
            auto owned = std::make_unique<MemorySource>("");
            source = owned.get();
            session.AddStream("stream", std::move(owned), std::move(options));
        }
    }

    void DriveToTheEnd() {
        responder.Drive(DriveBudget{kNoBudget, kNoBudget});
        responder.Drive(DriveBudget{kNoBudget, kNoBudget});
    }

    // What a view with `filter` shows, as the texts of its rows.
    std::vector<std::string> Texts(const Filter& filter) {
        View view(session, filter);
        view.Advance(kNoBudget);

        std::vector<std::string> texts;
        for (const Row& row : view.ReadRows(view.State().generation, 0, kNoBudget).rows) texts.push_back(row.text);

        return texts;
    }

    std::array<MemorySource*, 2> sources = {nullptr, nullptr};
    Session session;
    Responder responder;
};

std::string TextAt(const ViewListModel& model, int row) {
    return model.data(model.index(row, 0), ViewListModel::TextRole).toString().toStdString();
}

bool IsHere(const ViewListModel& model, int row) {
    return model.data(model.index(row, 0), ViewListModel::HereRole).toBool();
}

// A model of a view in this process, fed by LocalViews, under Qt's checker.
struct Local {
    Local() : views(far.responder, Options()), model(views.NewModel(nullptr)), tester(model.get(), QAbstractItemModelTester::FailureReportingMode::Fatal) {}

    static LocalViewsOptions Options() {
        LocalViewsOptions options;
        options.budget = DriveBudget{kNoBudget, kNoBudget};
        options.mirror = SmallMirror();
        return options;
    }

    // Enough ticks for everything written to be in the model.
    void TickToTheEnd() {
        views.SetBudget(DriveBudget{kNoBudget, kNoBudget});
        for (int tick = 0; tick < 4; ++tick) views.Tick();
    }

    std::vector<std::string> Texts() const {
        std::vector<std::string> texts;
        for (int row = 0; row < model->rowCount(); ++row) texts.push_back(TextAt(*model, row));

        return texts;
    }

    Far far;
    LocalViews views;
    std::unique_ptr<ViewListModel> model;
    QAbstractItemModelTester tester;
};

// A model of a view that is somewhere else: the test carries its questions
// and answers over a bad wire. Under Qt's checker.
struct Remote {
    Remote() : wire(far.responder), model(kAsker, SmallMirror()), tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal) {}

    void Ask() {
        if (std::optional<Question> question = model.TakeQuestion()) wire.Send(std::move(*question));
    }

    // One round on a wire that behaves.
    void GoodRound() {
        far.DriveToTheEnd();
        for (const Answer& answer : wire.DeliverEverything()) model.Accept(answer);
        Ask();
    }

    void Settle() {
        for (int round = 0; round < 12; ++round) GoodRound();
    }

    // The text of a row, read until it has arrived.
    std::string TextOnceHere(int row) {
        for (int round = 0; round < 12 && !IsHere(model, row); ++round) GoodRound();
        REQUIRE(IsHere(model, row));

        return TextAt(model, row);
    }

    Far far;
    BadWire wire;
    ViewListModel model;
    QAbstractItemModelTester tester;
};

// Counts every signal a list would act on.
struct Signals {
    explicit Signals(const QAbstractItemModel& model) {
        QObject::connect(&model, &QAbstractItemModel::rowsInserted, [this](const QModelIndex&, int first, int last) {
            ++insertions;
            inserted_first = first;
            inserted_last = last;
        });
        QObject::connect(&model, &QAbstractItemModel::rowsRemoved, [this](const QModelIndex&, int first, int last) {
            ++removals;
            removed_first = first;
            removed_last = last;
        });
        QObject::connect(&model, &QAbstractItemModel::modelReset, [this] { ++resets; });
        QObject::connect(&model, &QAbstractItemModel::dataChanged, [this](const QModelIndex& first, const QModelIndex& last) {
            ++changes;
            changed_first = first.row();
            changed_last = last.row();
        });
    }

    [[nodiscard]] int All() const { return insertions + removals + resets + changes; }

    int insertions = 0;
    int inserted_first = -1;
    int inserted_last = -1;
    int removals = 0;
    int removed_first = -1;
    int removed_last = -1;
    int resets = 0;
    int changes = 0;
    int changed_first = -1;
    int changed_last = -1;
};

using Lines = std::vector<std::string>;

std::uint64_t NextRandom(std::uint64_t& state) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

// An answer a test made up, about the model's view.
Answer AnswerOf(std::uint64_t id, std::uint64_t generation, std::uint64_t first_row, std::uint64_t end_row, std::vector<Row> rows) {
    Seen seen;
    seen.asker = kAsker;
    seen.filter_serial = 1;
    seen.state.generation = generation;
    seen.state.first_row = first_row;
    seen.state.end_row = end_row;
    seen.rows = std::move(rows);

    Answer answer;
    answer.id = id;
    answer.what = std::move(seen);
    return answer;
}

Row RowOf(std::uint64_t row, std::string text) {
    Row made;
    made.row = row;
    made.text = std::move(text);
    return made;
}

std::uint64_t AskedId(ViewListModel& model) {
    const std::optional<Question> question = model.TakeQuestion();
    REQUIRE(question.has_value());
    return question->id;
}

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

TEST_CASE("the record of a model row is given in the model's rows") {
    Remote remote;
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 4, 12, {}));
    Answer with_record = AnswerOf(0, 5, 4, 12, {});
    std::get<Seen>(with_record.what).record = taildex::session::RecordFound{6, taildex::session::RecordRows{5, 3}};

    const std::optional<taildex::session::RecordRows> before = remote.model.RecordOf(2);
    with_record.id = AskedId(remote.model);
    remote.model.Accept(with_record);
    const std::optional<taildex::session::RecordRows> record = remote.model.RecordOf(2);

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
        taildex::session::RecordFound{most_rows - 1, taildex::session::RecordRows{most_rows - 2, 10}};
    (void)model.RecordOf(std::numeric_limits<int>::max() - 1);
    with_record.id = AskedId(model);

    model.Accept(with_record);

    const std::optional<taildex::session::RecordRows> record = model.RecordOf(std::numeric_limits<int>::max() - 1);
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

    const std::optional<taildex::session::RecordRows> record = local.model->RecordOf(2);
    const std::optional<taildex::session::RecordRows> outside = local.model->RecordOf(5);
    const std::optional<taildex::session::Counts> counts = local.model->CountsSoFar();
    const std::optional<std::vector<taildex::session::StreamState>> streams = local.model->Streams();

    REQUIRE(record.has_value());
    CHECK(record->first_row == 1);
    CHECK(record->row_count == 3);
    CHECK_FALSE(outside.has_value());
    REQUIRE(counts.has_value());
    CHECK(counts->by_level[static_cast<std::size_t>(Level::kError)] == 1);
    REQUIRE(streams.has_value());
    CHECK(streams->size() == 2);
}

TEST_CASE("a model passes on a refusal, a loss and its leaving") {
    Remote remote;
    Answer refused;
    refused.id = AskedId(remote.model);
    refused.what = taildex::session::Refused{taildex::session::Refusal::kTooManyViews};

    remote.model.Accept(refused);
    const std::optional<taildex::session::Refusal> why = remote.model.WhyRefused();
    const std::uint64_t asked = AskedId(remote.model);
    const bool waits = !remote.model.TakeQuestion().has_value();
    remote.model.Lost(asked);
    const bool asks_after_loss = remote.model.TakeQuestion().has_value();
    const Question leaving = remote.model.Leaving();

    CHECK(why == taildex::session::Refusal::kTooManyViews);
    CHECK(waits);
    CHECK(asks_after_loss);
    CHECK(std::holds_alternative<taildex::session::Leave>(leaving.what));
    CHECK_FALSE(remote.model.TakeQuestion().has_value());
    CHECK(remote.model.RoundsSinceAnswer() >= 1);
}

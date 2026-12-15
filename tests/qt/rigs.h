// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// rigs.h - what the tests of the Qt adapter share: a session with a responder
// on it, a model of one of its views fed in this process, a model fed over a
// wire that misbehaves, and a count of the signals a list would act on.
// Streams are written in the letter format of support/letter_levels.h.
//
#include <array>
#include <chrono>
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

namespace taildex::qt_testing {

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

inline constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
inline constexpr AskerId kAsker = 7;

inline Filter OnlyErrors() {
    Filter filter;
    filter.levels.fill(false);
    filter.levels[static_cast<std::size_t>(Level::kError)] = true;
    return filter;
}

inline MirrorOptions SmallMirror() {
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

inline std::string TextAt(const ViewListModel& model, int row) {
    return model.data(model.index(row, 0), ViewListModel::TextRole).toString().toStdString();
}

inline bool IsHere(const ViewListModel& model, int row) {
    return model.data(model.index(row, 0), ViewListModel::HereRole).toBool();
}

// A model of a view in this process, fed by LocalViews, under Qt's checker.
struct Local {
    Local() : views(far.responder, Options()), model(views.NewModel(nullptr)), tester(model.get(), QAbstractItemModelTester::FailureReportingMode::Fatal) {}

    // One drive a tick, so that a test says exactly what each tick may do.
    static LocalViewsOptions Options() {
        LocalViewsOptions options;
        options.work_for = std::chrono::milliseconds(0);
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

inline std::uint64_t NextRandom(std::uint64_t& state) {
    state ^= state << 13;
    state ^= state >> 7;
    state ^= state << 17;
    return state;
}

// An answer a test made up, about the model's view.
inline Answer AnswerOf(std::uint64_t id, std::uint64_t generation, std::uint64_t first_row, std::uint64_t end_row, std::vector<Row> rows) {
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

inline Row RowOf(std::uint64_t row, std::string text) {
    Row made;
    made.row = row;
    made.text = std::move(text);
    return made;
}

inline std::uint64_t AskedId(ViewListModel& model) {
    const std::optional<Question> question = model.TakeQuestion();
    REQUIRE(question.has_value());
    return question->id;
}

}  // namespace taildex::qt_testing

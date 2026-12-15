// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// A view says where it stands in three numbers (session.h). This holds that
// to the thing it was made for: a Qt list model that knows nothing but those
// numbers, checked by QAbstractItemModelTester, which fails when a model's
// signals and its answers disagree. The tester is in its fatal mode, so a
// failure ends the process and the test with it.
//
// The model here is the least that will do. The adapter the library will
// ship is another piece of work; this is the proof that the view's states
// are enough to drive one.
//
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <string>
#include <utility>

#include <QAbstractItemModelTester>
#include <QAbstractListModel>
#include <QModelIndex>
#include <QString>
#include <QVariant>
#include <catch2/catch_test_macros.hpp>

#include "format/format.h"
#include "session/session.h"
#include "session/view.h"
#include "taildex/memory_source.h"

namespace {

using taildex::MemorySource;
using taildex::session::RowsRead;
using taildex::session::Session;
using taildex::session::StreamOptions;
using taildex::session::ViewState;

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();

// Whatever says where a view stands and gives its rows: a session, or a
// filtered view on one.
class RowsToShow {
 public:
    virtual ~RowsToShow() = default;

    virtual RowsRead ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) = 0;
};

class SessionRows final : public RowsToShow {
 public:
    explicit SessionRows(Session& session) : session_(session) {}

    RowsRead ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) override {
        return session_.ReadRows(generation, first_row, max_rows);
    }

 private:
    Session& session_;
};

class FilteredRows final : public RowsToShow {
 public:
    explicit FilteredRows(taildex::session::View& view) : view_(view) {}

    RowsRead ReadRows(std::uint64_t generation, std::uint64_t first_row, std::size_t max_rows) override {
        return view_.ReadRows(generation, first_row, max_rows);
    }

 private:
    taildex::session::View& view_;
};

// A list of a view's rows, told of the view only through its states.
class ViewListModel final : public QAbstractListModel {
 public:
    explicit ViewListModel(RowsToShow& rows) : session_(rows) {}

    int rowCount(const QModelIndex& parent = QModelIndex()) const override {
        if (parent.isValid()) return 0;

        return static_cast<int>(shown_.end_row - shown_.first_row);
    }

    QVariant data(const QModelIndex& index, int role = Qt::DisplayRole) const override {
        if (!index.isValid() || role != Qt::DisplayRole) return {};

        const std::uint64_t row = shown_.first_row + static_cast<std::uint64_t>(index.row());
        const RowsRead read = session_.ReadRows(shown_.generation, row, 1);
        if (read.rows.empty()) return {};

        return QString::fromStdString(read.rows.front().text);
    }

    // The view stands at `now`. What changed is the difference from where it
    // stood when this was last called, and each kind of difference is one
    // pair of signals.
    void Show(const ViewState& now) {
        if (now.generation != shown_.generation) {
            beginResetModel();
            shown_ = now;
            endResetModel();
            return;
        }

        if (now.first_row > shown_.first_row) {
            beginRemoveRows(QModelIndex(), 0, static_cast<int>(now.first_row - shown_.first_row) - 1);
            shown_.first_row = now.first_row;
            endRemoveRows();
        }

        if (now.end_row > shown_.end_row) {
            const int first = rowCount();
            beginInsertRows(QModelIndex(), first, first + static_cast<int>(now.end_row - shown_.end_row) - 1);
            shown_.end_row = now.end_row;
            endInsertRows();
        }
    }

 private:
    RowsToShow& session_;
    ViewState shown_;
};

// A session over one stream the test goes on writing to, and a model of it
// under Qt's checker.
struct Watched {
    explicit Watched(std::string text)
        : rows(session), model(rows), tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal) {
        auto owned = std::make_unique<MemorySource>(std::move(text));
        source = owned.get();
        session.AddStream("app", std::move(owned), StreamOptions{});
    }

    void PollAndShow(std::size_t budget_bytes = kNoBudget) { model.Show(session.Poll(budget_bytes)); }

    QString TextAt(int row) const { return model.data(model.index(row, 0)).toString(); }

    MemorySource* source = nullptr;
    Session session;
    SessionRows rows;
    ViewListModel model;
    QAbstractItemModelTester tester;
};

// "E text" is an error and "I text" is information; a line that begins with
// neither carries a record on.
class LetterLevels final : public taildex::format::Format {
 public:
    taildex::format::ParsedLine Parse(std::string_view line) const override {
        taildex::format::ParsedLine parsed;
        parsed.message = line;
        if (line.size() < 2 || line[1] != ' ' || (line[0] != 'E' && line[0] != 'I')) return parsed;

        parsed.starts_record = true;
        parsed.level = line[0] == 'E' ? taildex::format::Level::kError : taildex::format::Level::kInfo;
        return parsed;
    }
};

taildex::session::Filter OnlyErrors() {
    taildex::session::Filter filter;
    filter.levels.fill(false);
    filter.levels[static_cast<std::size_t>(taildex::format::Level::kError)] = true;
    return filter;
}

// Two streams in one session, a filtered view on it, and a model of that view
// under Qt's checker.
struct WatchedView {
    WatchedView() : view(session, OnlyErrors()), rows(view), model(rows), tester(&model, QAbstractItemModelTester::FailureReportingMode::Fatal) {
        for (MemorySource*& source : sources) {
            StreamOptions options;
            options.format = std::make_shared<LetterLevels>();
            auto owned = std::make_unique<MemorySource>("");
            source = owned.get();
            session.AddStream("stream", std::move(owned), std::move(options));
        }
    }

    void PollAndShow(std::size_t session_budget, std::size_t view_budget) {
        session.Poll(session_budget);
        model.Show(view.Advance(view_budget));
    }

    MemorySource* sources[2] = {nullptr, nullptr};
    Session session;
    taildex::session::View view;
    FilteredRows rows;
    ViewListModel model;
    QAbstractItemModelTester tester;
};

}  // namespace

TEST_CASE("a model that knows only the view's states shows the view's rows") {
    Watched watched("one\ntwo\nthree\n");

    watched.PollAndShow();

    CHECK(watched.model.rowCount() == 3);
    CHECK(watched.TextAt(0) == "one");
    CHECK(watched.TextAt(2) == "three");
}

TEST_CASE("rows that arrive are inserted at the end of the model, and the rest stay") {
    Watched watched("one\ntwo\n");
    watched.PollAndShow();
    int inserted_first = -1;
    int inserted_last = -1;
    int resets = 0;
    QObject::connect(&watched.model, &QAbstractItemModel::rowsInserted,
                     [&](const QModelIndex&, int first, int last) {
                         inserted_first = first;
                         inserted_last = last;
                     });
    QObject::connect(&watched.model, &QAbstractItemModel::modelReset, [&] { ++resets; });

    watched.source->Append("three\nfour\nfive\n");
    watched.PollAndShow();

    CHECK(inserted_first == 2);
    CHECK(inserted_last == 4);
    CHECK(resets == 0);
    CHECK(watched.model.rowCount() == 5);
    CHECK(watched.TextAt(1) == "two");
    CHECK(watched.TextAt(4) == "five");
}

TEST_CASE("a poll that finds nothing new sends the model nothing") {
    Watched watched("one\ntwo\n");
    watched.PollAndShow();
    int signals_sent = 0;
    QObject::connect(&watched.model, &QAbstractItemModel::rowsInserted, [&] { ++signals_sent; });
    QObject::connect(&watched.model, &QAbstractItemModel::rowsRemoved, [&] { ++signals_sent; });
    QObject::connect(&watched.model, &QAbstractItemModel::modelReset, [&] { ++signals_sent; });

    watched.PollAndShow();
    watched.PollAndShow();

    CHECK(signals_sent == 0);
}

TEST_CASE("a new generation resets the model") {
    Watched watched("one\ntwo\nthree\n");
    watched.PollAndShow();
    int resets = 0;
    QObject::connect(&watched.model, &QAbstractItemModel::modelReset, [&] { ++resets; });

    watched.source->Truncate(0);
    watched.source->Append("alpha\n");
    watched.PollAndShow();

    CHECK(resets == 1);
    CHECK(watched.model.rowCount() == 1);
    CHECK(watched.TextAt(0) == "alpha");
}

TEST_CASE("a flood sends the model one insertion a poll, however many lines it brought") {
    Watched watched("");
    watched.PollAndShow();
    int insertions = 0;
    QObject::connect(&watched.model, &QAbstractItemModel::rowsInserted, [&] { ++insertions; });

    for (int poll = 0; poll < 10; ++poll) {
        std::string lines;
        for (int line = 0; line < 500; ++line) lines += "retry " + std::to_string(line) + "\n";
        watched.source->Append(lines);
        watched.PollAndShow();
    }

    CHECK(watched.model.rowCount() == 5000);
    CHECK(insertions == 10);
}

TEST_CASE("the model stays right through anything that happens to the stream") {
    // Qt's checker is watching throughout: a signal that does not match what
    // the model then answers ends the test.
    Watched watched("");
    std::uint64_t random = 0x9E3779B97F4A7C15ULL;
    const auto next = [&random] {
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        return random;
    };

    for (int step = 0; step < 3000; ++step) {
        const std::uint64_t what = next() % 10;
        if (what < 5) {
            watched.source->Append("line " + std::to_string(step) + "\n");
        } else if (what == 5) {
            watched.source->Truncate(next() % 20);
        } else if (what == 6) {
            watched.source->Replace("replaced\n");
        } else {
            watched.PollAndShow(1 + next() % 60);
        }
    }
    watched.PollAndShow();

    const ViewState state = watched.session.State();
    CHECK(watched.model.rowCount() == static_cast<int>(state.end_row));
}

TEST_CASE("a model of a filtered view of two streams shows the rows that pass") {
    WatchedView watched;
    watched.sources[0]->Append("I one\nE two\n  under two\n");
    watched.sources[1]->Append("E three\nI four\n");

    watched.PollAndShow(kNoBudget, kNoBudget);

    CHECK(watched.model.rowCount() == 3);
    CHECK(watched.model.data(watched.model.index(0, 0)).toString() == "E two");
    CHECK(watched.model.data(watched.model.index(1, 0)).toString() == "  under two");
    CHECK(watched.model.data(watched.model.index(2, 0)).toString() == "E three");
}

TEST_CASE("another filter resets the model once, and it fills again") {
    WatchedView watched;
    watched.sources[0]->Append("I one\nE two\n");
    watched.PollAndShow(kNoBudget, kNoBudget);
    int resets = 0;
    QObject::connect(&watched.model, &QAbstractItemModel::modelReset, [&] { ++resets; });

    watched.view.SetFilter(taildex::session::Filter{});
    watched.model.Show(watched.view.State());
    const int rows_when_emptied = watched.model.rowCount();
    watched.PollAndShow(kNoBudget, kNoBudget);

    CHECK(resets == 1);
    CHECK(rows_when_emptied == 0);
    CHECK(watched.model.rowCount() == 2);
}

TEST_CASE("the model of a filtered view stays right through anything that happens") {
    // Qt's checker is watching throughout.
    WatchedView watched;
    std::uint64_t random = 0x2545F4914F6CDD1DULL;
    const auto next = [&random] {
        random ^= random << 13;
        random ^= random >> 7;
        random ^= random << 17;
        return random;
    };

    for (int step = 0; step < 3000; ++step) {
        const std::uint64_t what = next() % 12;
        MemorySource& source = *watched.sources[next() % 2];
        if (what < 5) {
            source.Append(next() % 3 == 0 ? "E line\n" : (next() % 2 == 0 ? "I line\n" : "  under\n"));
        } else if (what == 5) {
            source.Truncate(next() % 20);
        } else if (what == 6) {
            source.Replace("E replaced\n");
        } else if (what == 7) {
            watched.view.SetFilter(next() % 2 == 0 ? OnlyErrors() : taildex::session::Filter{});
            watched.model.Show(watched.view.State());
        } else {
            watched.PollAndShow(1 + next() % 60, next() % 40);
        }
    }
    watched.session.Poll(kNoBudget);
    while (!watched.view.Advance(kNoBudget).caught_up) watched.session.Poll(kNoBudget);
    watched.model.Show(watched.view.State());

    CHECK(watched.model.rowCount() == static_cast<int>(watched.view.State().end_row));
}

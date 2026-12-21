// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// The window of rows that are on the screen, under QAbstractItemModelTester
// in its fatal mode. It stands on a ViewListModel that the rigs in rigs.h
// feed.
//
#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <variant>
#include <vector>

#include <QAbstractItemModelTester>
#include <QObject>
#include <catch2/catch_test_macros.hpp>

#include "rigs.h"
#include "taildex/exchange.h"
#include "taildex/qt/row_window_model.h"
#include "taildex/qt/view_list_model.h"
#include "taildex/responder.h"

namespace {

using taildex::qt::RowWindowModel;
using taildex::qt::ViewListModel;
using taildex::qt_testing::AnswerOf;
using taildex::qt_testing::AskedId;
using taildex::qt_testing::Lines;
using taildex::qt_testing::Local;
using taildex::qt_testing::NextRandom;
using taildex::qt_testing::OnlyErrors;
using taildex::qt_testing::Remote;
using taildex::qt_testing::RowOf;
using taildex::qt_testing::Signals;
using taildex::qt_testing::TextAt;
using taildex::DriveBudget;
using taildex::Filter;

// A window on a model of a view in this process, under Qt's checker.
struct Windowed {
    Windowed() : window(*local.model), tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal) {}

    void WriteLines(int count) {
        std::string text;
        for (int line = 0; line < count; ++line) text += "I line " + std::to_string(lines_written++) + "\n";
        local.far.sources[0]->Append(text);
        local.TickToTheEnd();
    }

    std::vector<std::string> Texts() const {
        std::vector<std::string> texts;
        for (int row = 0; row < window.rowCount(); ++row) {
            texts.push_back(window.data(window.index(row, 0), ViewListModel::TextRole).toString().toStdString());
        }

        return texts;
    }

    Local local;
    RowWindowModel window;
    QAbstractItemModelTester tester;
    int lines_written = 0;
};

}  // namespace

TEST_CASE("a window has the rows of its source from its first row on, as many as fit") {
    Windowed windowed;
    windowed.WriteLines(100);
    windowed.window.setWindowRows(3);

    windowed.window.setFirstRow(40);

    CHECK(windowed.Texts() == Lines{"I line 40", "I line 41", "I line 42"});
    CHECK(windowed.window.firstRow() == 40);
    CHECK(windowed.window.sourceRows() == 100);
    CHECK(windowed.window.roleNames() == windowed.local.model->roleNames());
}

TEST_CASE("a window with no rows to its name is empty") {
    Windowed windowed;
    windowed.WriteLines(10);

    CHECK(windowed.window.rowCount() == 0);
    CHECK(windowed.window.windowRows() == 0);
}

TEST_CASE("a window that follows the end stays at the end as rows arrive, and says every row changed") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);
    const Signals sent(windowed.window);
    int first_row_changes = 0;
    QObject::connect(&windowed.window, &RowWindowModel::firstRowChanged, [&first_row_changes] { ++first_row_changes; });

    windowed.WriteLines(5);

    CHECK(windowed.window.followsEnd());
    CHECK(windowed.Texts() == Lines{"I line 12", "I line 13", "I line 14"});
    CHECK(sent.changes == 1);
    CHECK(sent.changed_first == 0);
    CHECK(sent.changed_last == 2);
    CHECK(sent.insertions == 0);
    CHECK(sent.resets == 0);
    CHECK(first_row_changes == 1);
}

TEST_CASE("moving a window away from the end stops it following, and rows that arrive then leave it alone") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);
    int follows_changes = 0;
    QObject::connect(&windowed.window, &RowWindowModel::followsEndChanged, [&follows_changes] { ++follows_changes; });

    windowed.window.setFirstRow(2);
    const Signals sent(windowed.window);
    int source_rows_changes = 0;
    QObject::connect(&windowed.window, &RowWindowModel::sourceRowsChanged, [&source_rows_changes] { ++source_rows_changes; });
    windowed.WriteLines(5);

    CHECK_FALSE(windowed.window.followsEnd());
    CHECK(follows_changes == 1);
    CHECK(windowed.Texts() == Lines{"I line 2", "I line 3", "I line 4"});
    CHECK(sent.All() == 0);
    CHECK(source_rows_changes == 1);
    CHECK(windowed.window.sourceRows() == 15);
}

TEST_CASE("moving a window to the end makes it follow again") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);
    windowed.window.setFirstRow(2);

    windowed.window.setFirstRow(7);
    const bool follows_at_the_end = windowed.window.followsEnd();
    windowed.WriteLines(1);

    CHECK(follows_at_the_end);
    CHECK(windowed.Texts() == Lines{"I line 8", "I line 9", "I line 10"});
}

TEST_CASE("a window is put as near to the row asked for as the source allows") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);

    windowed.window.setFirstRow(500);
    const int past_the_end = windowed.window.firstRow();
    windowed.window.setFirstRow(-5);
    const int before_the_start = windowed.window.firstRow();

    CHECK(past_the_end == 7);
    CHECK(before_the_start == 0);
    CHECK(windowed.Texts() == Lines{"I line 0", "I line 1", "I line 2"});
}

TEST_CASE("a window is scrolled by rows, as far as there are rows and no further") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);
    windowed.window.setFirstRow(4);

    windowed.window.scrollBy(2);
    const int down_two = windowed.window.firstRow();
    windowed.window.scrollBy(-3);
    const int up_three = windowed.window.firstRow();
    windowed.window.scrollBy(std::numeric_limits<int>::max());
    const int all_the_way_down = windowed.window.firstRow();
    const bool follows_at_the_end = windowed.window.followsEnd();
    windowed.window.scrollBy(std::numeric_limits<int>::min());

    CHECK(down_two == 6);
    CHECK(up_three == 3);
    CHECK(all_the_way_down == 7);
    CHECK(follows_at_the_end);
    CHECK(windowed.window.firstRow() == 0);
    CHECK_FALSE(windowed.window.followsEnd());
}

TEST_CASE("a window larger than its source has the source's rows, and rows are inserted at its end as they arrive") {
    Windowed windowed;
    windowed.window.setWindowRows(5);
    windowed.WriteLines(2);
    const Signals sent(windowed.window);

    windowed.WriteLines(2);

    CHECK(windowed.Texts() == Lines{"I line 0", "I line 1", "I line 2", "I line 3"});
    CHECK(sent.insertions == 1);
    CHECK(sent.inserted_first == 2);
    CHECK(sent.inserted_last == 3);
    CHECK(sent.changes == 0);
    CHECK(windowed.window.firstRow() == 0);
}

TEST_CASE("a window that is made taller or shorter gains and loses rows at its end") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);
    windowed.window.setFirstRow(2);
    const Signals sent(windowed.window);
    int window_rows_changes = 0;
    QObject::connect(&windowed.window, &RowWindowModel::windowRowsChanged, [&window_rows_changes] { ++window_rows_changes; });

    windowed.window.setWindowRows(5);
    const std::vector<std::string> taller = windowed.Texts();
    windowed.window.setWindowRows(5);
    windowed.window.setWindowRows(2);
    const std::vector<std::string> shorter = windowed.Texts();
    windowed.window.setWindowRows(-4);

    CHECK(taller == Lines{"I line 2", "I line 3", "I line 4", "I line 5", "I line 6"});
    CHECK(shorter == Lines{"I line 2", "I line 3"});
    CHECK(sent.insertions == 1);
    CHECK(sent.inserted_first == 3);
    CHECK(sent.inserted_last == 4);
    CHECK(sent.removals == 2);
    CHECK(sent.changes == 0);
    CHECK(window_rows_changes == 3);
    CHECK(windowed.window.rowCount() == 0);
    CHECK(windowed.window.windowRows() == 0);
}

TEST_CASE("a window that follows the end and is made taller shows more of the end") {
    Windowed windowed;
    windowed.window.setWindowRows(2);
    windowed.WriteLines(10);

    windowed.window.setWindowRows(4);

    CHECK(windowed.Texts() == Lines{"I line 6", "I line 7", "I line 8", "I line 9"});
    CHECK(windowed.window.followsEnd());
}

TEST_CASE("when a window loses rows and moves at once, the rows that stay read as they did until it says they changed") {
    Windowed windowed;
    windowed.window.setWindowRows(5);
    windowed.WriteLines(10);
    QString top_as_rows_went;
    QObject::connect(&windowed.window, &QAbstractItemModel::rowsAboutToBeRemoved, [&] {
        top_as_rows_went = windowed.window.data(windowed.window.index(0, 0), ViewListModel::TextRole).toString();
    });

    // It follows the end, so a shorter window is also one that begins later.
    windowed.window.setWindowRows(3);

    CHECK(top_as_rows_went == "I line 5");
    CHECK(windowed.Texts() == Lines{"I line 7", "I line 8", "I line 9"});
}

TEST_CASE("a window says it follows, or does not, only when that changes") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);
    int follows_changes = 0;
    QObject::connect(&windowed.window, &RowWindowModel::followsEndChanged, [&follows_changes] { ++follows_changes; });

    windowed.window.setFollowsEnd(true);
    windowed.window.setFirstRow(7);
    windowed.window.scrollBy(5);
    const int while_it_went_on_following = follows_changes;
    windowed.window.setFollowsEnd(false);
    windowed.window.setFollowsEnd(false);

    CHECK(while_it_went_on_following == 0);
    CHECK(follows_changes == 1);
}

TEST_CASE("an index of a row the window no longer has reads as nothing") {
    Windowed windowed;
    windowed.window.setWindowRows(5);
    windowed.WriteLines(10);
    windowed.window.setFirstRow(0);
    const QModelIndex last = windowed.window.index(4, 0);
    const bool valid_before = windowed.window.data(last, ViewListModel::TextRole).isValid();

    windowed.window.setWindowRows(2);

    CHECK(valid_before);
    CHECK_FALSE(windowed.window.data(last, ViewListModel::TextRole).isValid());
}

TEST_CASE("a source that is reset with rows already in it puts its window at the end only when it follows") {
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(2);
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 10, {}));

    remote.model.Accept(AnswerOf(AskedId(remote.model), 6, 0, 20, {}));
    const int first_while_following = window.firstRow();
    window.setFirstRow(3);
    remote.model.Accept(AnswerOf(AskedId(remote.model), 7, 0, 30, {}));

    CHECK(first_while_following == 18);
    CHECK(window.firstRow() == 0);
    CHECK(window.rowCount() == 2);
}

TEST_CASE("a window told to follow the end goes there") {
    Windowed windowed;
    windowed.window.setWindowRows(3);
    windowed.WriteLines(10);
    windowed.window.setFirstRow(1);

    windowed.window.setFollowsEnd(true);
    const std::vector<std::string> at_the_end = windowed.Texts();
    windowed.window.setFollowsEnd(false);
    windowed.WriteLines(4);

    CHECK(at_the_end == Lines{"I line 7", "I line 8", "I line 9"});
    CHECK(windowed.Texts() == Lines{"I line 7", "I line 8", "I line 9"});
    CHECK_FALSE(windowed.window.followsEnd());
}

TEST_CASE("a source that is reset leaves a window that follows at the end, and one that does not on its line") {
    Windowed windowed;
    windowed.window.setWindowRows(2);
    windowed.local.far.sources[0]->Append("I one\nE two\nI three\nE four\nE five\n");
    windowed.local.TickToTheEnd();
    const Signals sent(windowed.window);

    windowed.local.model->SetFilter(OnlyErrors());
    const std::vector<std::string> held_while_following = windowed.Texts();
    windowed.local.TickToTheEnd();
    const std::vector<std::string> following = windowed.Texts();

    // On "E four", and not following: every line is shown again, and the
    // window is still on "E four", which is another row now.
    windowed.window.setFirstRow(1);
    windowed.window.setFollowsEnd(false);
    REQUIRE(windowed.Texts() == Lines{"E four", "E five"});
    windowed.local.model->SetFilter(Filter{});
    const std::vector<std::string> held_while_seeking = windowed.Texts();
    const bool seeks = windowed.window.seeksItsLine();
    windowed.local.TickToTheEnd();

    // One reset for each filter: the window held its rows until the new view
    // had its own, and was reset once then.
    CHECK(sent.resets == 2);
    CHECK(held_while_following == Lines{"E four", "E five"});
    CHECK(following == Lines{"E four", "E five"});
    CHECK(held_while_seeking == Lines{"E four", "E five"});
    CHECK(seeks);
    CHECK_FALSE(windowed.window.seeksItsLine());
    CHECK(windowed.Texts() == Lines{"E four", "E five"});
    CHECK(windowed.window.firstRow() == 3);
    CHECK_FALSE(windowed.window.followsEnd());
}

TEST_CASE("a window whose line the new view leaves out goes to the row after where it would be") {
    Windowed windowed;
    windowed.window.setWindowRows(2);
    windowed.local.far.sources[0]->Append("I one\nE two\nI three\nI four\nE five\nI six\n");
    windowed.local.TickToTheEnd();
    windowed.window.setFirstRow(2);
    REQUIRE(windowed.Texts() == Lines{"I three", "I four"});

    windowed.local.model->SetFilter(OnlyErrors());
    windowed.local.TickToTheEnd();

    // "I three" is not an error; the error after it is "E five", the last.
    CHECK(windowed.window.firstRow() == 0);
    CHECK(windowed.Texts() == Lines{"E two", "E five"});
    CHECK_FALSE(windowed.window.seeksItsLine());
}

TEST_CASE("a window is put on a line somebody kept, once the view says where the line is") {
    Windowed windowed;
    windowed.window.setWindowRows(2);
    windowed.local.far.sources[0]->Append("I one\nE two\nI three\nE four\nE five\n");
    windowed.local.TickToTheEnd();
    REQUIRE(windowed.window.followsEnd());

    windowed.window.ShowFromLine(taildex::LineOfStream{0, 1});
    windowed.local.TickToTheEnd();

    CHECK(windowed.Texts() == Lines{"E two", "I three"});
    CHECK(windowed.window.firstRow() == 1);
    CHECK_FALSE(windowed.window.followsEnd());
    CHECK_FALSE(windowed.window.seeksItsLine());
    REQUIRE(windowed.window.FirstLine().has_value());
    CHECK(*windowed.window.FirstLine() == taildex::LineOfStream{0, 1});
}

TEST_CASE("a window that seeks its line stops when it is moved or told to follow the end") {
    // A view somewhere else, which has not said where the line is.
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(4);
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 300, {}));

    window.ShowFromLine(taildex::LineOfStream{0, 99});
    const bool seeks = window.seeksItsLine();
    const int rows_while_seeking = window.rowCount();
    window.setFollowsEnd(true);
    const int first_when_following = window.firstRow();
    const bool seeks_when_following = window.seeksItsLine();

    window.ShowFromLine(taildex::LineOfStream{0, 99});
    window.scrollBy(-10);

    CHECK(seeks);
    CHECK(rows_while_seeking == 0);
    CHECK_FALSE(seeks_when_following);
    CHECK(first_when_following == 296);
    CHECK_FALSE(window.seeksItsLine());
    CHECK(window.rowCount() == 4);
    CHECK_FALSE(window.followsEnd());
}

TEST_CASE("a window whose line is nowhere in a view that has everything is at the view's start") {
    Windowed windowed;
    windowed.window.setWindowRows(2);
    windowed.local.far.sources[0]->Append("I one\nE two\nI three\n");
    windowed.local.TickToTheEnd();

    windowed.window.ShowFromLine(taildex::LineOfStream{0, 99});
    windowed.local.TickToTheEnd();
    // One more round: the view said it has everything, and still no line.
    windowed.local.views.Tick();

    CHECK_FALSE(windowed.window.seeksItsLine());
    CHECK(windowed.window.firstRow() == 0);
    CHECK(windowed.Texts() == Lines{"I one", "E two"});
}

TEST_CASE("a row of the source that changes is said to have changed where it is in the window") {
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(4);
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 300, {}));
    window.setFirstRow(100);
    const bool here_before = window.data(window.index(2, 0), ViewListModel::HereRole).toBool();
    const Signals sent(window);

    // The block of 64 rows that the window's rows are in arrives.
    std::vector<taildex::Row> rows;
    for (std::uint64_t row = 64; row < 128; ++row) rows.push_back(RowOf(row, "row " + std::to_string(row)));
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 300, rows));

    CHECK_FALSE(here_before);
    CHECK(sent.changes == 1);
    CHECK(sent.changed_first == 0);
    CHECK(sent.changed_last == 3);
    CHECK(window.data(window.index(2, 0), ViewListModel::TextRole).toString() == "row 102");
}

TEST_CASE("a change to rows of the source that are outside the window is not said") {
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(4);
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 300, {}));
    window.setFirstRow(200);
    (void)remote.model.data(remote.model.index(100, 0), ViewListModel::TextRole);
    const Signals sent(window);

    std::vector<taildex::Row> rows;
    for (std::uint64_t row = 64; row < 128; ++row) rows.push_back(RowOf(row, "row " + std::to_string(row)));
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 300, rows));

    CHECK(sent.All() == 0);
}

TEST_CASE("when rows go from the start of the source, a window stays on the rows it had") {
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(2);
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 0, 10, {RowOf(6, "six"), RowOf(7, "seven"), RowOf(8, "eight"), RowOf(9, "nine")}));
    window.setFirstRow(6);
    const Signals sent(window);

    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 4, 10, {}));
    const int first_after_four_went = window.firstRow();
    const QString top_after_four_went = window.data(window.index(0, 0), ViewListModel::TextRole).toString();
    const int said_after_four_went = sent.All();
    // Its own rows go: it is left on what is now the start.
    remote.model.Accept(AnswerOf(AskedId(remote.model), 5, 8, 10, {}));

    CHECK(first_after_four_went == 2);
    CHECK(top_after_four_went == "six");
    CHECK(said_after_four_went == 0);
    CHECK(window.firstRow() == 0);
    CHECK(window.data(window.index(0, 0), ViewListModel::TextRole).toString() == "eight");
    CHECK(sent.changes == 1);
    CHECK(window.sourceRows() == 2);
}

TEST_CASE("a window stays right through anything that happens to it and to its source") {
    // Qt's checker is watching the window throughout.
    Windowed windowed;
    std::uint64_t random = 0x9E3779B97F4A7C15ULL;
    Filter filter;

    for (int step = 0; step < 3000; ++step) {
        const std::uint64_t what = NextRandom(random) % 12;
        if (what < 4) {
            windowed.local.far.sources[NextRandom(random) % 2]->Append(NextRandom(random) % 3 == 0 ? "E line\n" : "I line\n");
        } else if (what == 4) {
            if (NextRandom(random) % 8 == 0) windowed.local.far.sources[0]->Replace("E replaced\n");
        } else if (what == 5) {
            if (NextRandom(random) % 4 == 0) {
                filter = NextRandom(random) % 2 == 0 ? OnlyErrors() : Filter{};
                windowed.local.model->SetFilter(filter);
            }
        } else if (what == 6) {
            windowed.window.setWindowRows(static_cast<int>(NextRandom(random) % 12));
        } else if (what == 7) {
            windowed.window.setFirstRow(static_cast<int>(NextRandom(random) % 300) - 20);
        } else if (what == 8) {
            windowed.window.scrollBy(static_cast<int>(NextRandom(random) % 9) - 4);
        } else if (what == 9) {
            if (NextRandom(random) % 4 == 0) windowed.window.setFollowsEnd(NextRandom(random) % 2 == 0);
        } else {
            windowed.local.views.SetBudget(DriveBudget{1 + NextRandom(random) % 60, NextRandom(random) % 40});
            windowed.local.views.Tick();
        }

        // The window is always the rows of the source from its first row on.
        const int source_rows = windowed.local.model->rowCount();
        const int first_row = windowed.window.firstRow();
        REQUIRE(first_row >= 0);
        // ...unless it holds the rows of the view before: then it has those,
        // and is not more than a screen of them.
        if (windowed.window.holdsRows()) {
            REQUIRE(windowed.window.rowCount() <= windowed.window.windowRows());
            continue;
        }
        // ...unless it is waiting to hear where its line is: then it has none.
        if (windowed.window.seeksItsLine()) {
            REQUIRE(windowed.window.rowCount() == 0);
            continue;
        }
        REQUIRE(windowed.window.rowCount() == std::min(windowed.window.windowRows(), source_rows - first_row));
        if (windowed.window.followsEnd()) REQUIRE(first_row == std::max(0, source_rows - windowed.window.windowRows()));
    }
    windowed.window.setWindowRows(8);
    windowed.local.TickToTheEnd();

    const std::vector<std::string> expected = windowed.local.far.Texts(filter);
    const std::vector<std::string> shown = windowed.Texts();
    const std::size_t first_row = static_cast<std::size_t>(windowed.window.firstRow());
    REQUIRE(first_row + shown.size() <= expected.size());
    for (std::size_t row = 0; row < shown.size(); ++row) CHECK(shown[row] == expected[first_row + row]);
}

TEST_CASE("a window keeps the rows it had while the new view of another filter has none, and is reset once") {
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(3);
    remote.far.sources[0]->Append("I one\nE two\nI three\nE four\nI five\nE six\n");
    remote.Settle();
    REQUIRE(window.rowCount() == 3);
    const Lines before = {TextAt(remote.model, 3), TextAt(remote.model, 4), TextAt(remote.model, 5)};
    const Signals sent(window);

    remote.model.SetFilter(OnlyErrors());
    Lines held;
    for (int row = 0; row < window.rowCount(); ++row) {
        held.push_back(window.data(window.index(row, 0), ViewListModel::TextRole).toString().toStdString());
    }
    const bool holds = window.holdsRows();
    const int held_source_rows = window.sourceRows();
    const int signals_while_held = sent.All();

    remote.Settle();

    CHECK(holds);
    CHECK(held == before);
    CHECK(held_source_rows == 6);
    CHECK(signals_while_held == 0);
    CHECK_FALSE(window.holdsRows());
    CHECK(sent.resets == 1);
    CHECK(window.sourceRows() == 3);
    CHECK(window.data(window.index(2, 0), ViewListModel::TextRole).toString().toStdString() == "E six");
}

TEST_CASE("a window that holds its rows lets them go when it is moved") {
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(2);
    remote.far.sources[0]->Append("I one\nE two\nI three\nE four\n");
    remote.Settle();

    remote.model.SetFilter(OnlyErrors());
    const bool holds = window.holdsRows();
    window.setFirstRow(0);

    CHECK(holds);
    CHECK_FALSE(window.holdsRows());
    CHECK(window.firstRow() == 0);
}

TEST_CASE("a window holds its rows for two answers at most over a view slow to fill") {
    Remote remote;
    RowWindowModel window(remote.model);
    const QAbstractItemModelTester tester(&window, QAbstractItemModelTester::FailureReportingMode::Fatal);
    window.setWindowRows(2);
    remote.far.sources[0]->Append("I one\nE two\n");
    remote.Settle();

    remote.model.SetFilter(OnlyErrors());
    REQUIRE(window.holdsRows());
    // Two made-up answers that say the new view is filling and has nothing
    // yet: of the filter asked for, of a generation of the far side's own.
    for (int answer = 0; answer < 2; ++answer) {
        const std::optional<taildex::Question> question = remote.model.TakeQuestion();
        REQUIRE(question.has_value());
        taildex::Answer made = AnswerOf(question->id, 99, 0, 0, {});
        std::get<taildex::Seen>(made.what).filter_serial = std::get<taildex::Look>(question->what).filter_serial;
        remote.model.Accept(made);
    }

    CHECK_FALSE(window.holdsRows());
    CHECK(window.rowCount() == 0);
}

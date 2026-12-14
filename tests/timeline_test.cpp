// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <cstdint>

#include <catch2/catch_test_macros.hpp>

#include "session/timeline.h"

using taildex::session::Place;
using taildex::session::RunOfRows;
using taildex::session::Timeline;

TEST_CASE("an empty timeline has no rows") {
    const Timeline timeline;

    CHECK(timeline.RowCount() == 0);
}

TEST_CASE("the rows of one stream are its lines in order") {
    Timeline timeline;

    timeline.Append(0, 0, 3);
    timeline.Append(0, 3, 2);

    REQUIRE(timeline.RowCount() == 5);
    for (std::uint64_t row = 0; row < 5; ++row) {
        const Place place = timeline.At(row);
        CHECK(place.stream == 0);
        CHECK(place.line == row);
    }
}

TEST_CASE("more lines of the stream a timeline ends with cost nothing more") {
    Timeline one_append;
    Timeline many_appends;

    one_append.Append(0, 0, 100'000);
    for (std::uint64_t line = 0; line < 100'000; ++line) many_appends.Append(0, line, 1);

    CHECK(many_appends.RowCount() == 100'000);
    CHECK(many_appends.RunAt(99'999).row_count == 100'000);
    CHECK(many_appends.MemoryBytes() <= one_append.MemoryBytes() * 2);
}

TEST_CASE("rows of several streams are found where they were put") {
    Timeline timeline;

    timeline.Append(0, 0, 2);     // rows 0-1
    timeline.Append(1, 0, 3);     // rows 2-4
    timeline.Append(0, 2, 1);     // row 5
    timeline.Append(1, 3, 4);     // rows 6-9

    CHECK(timeline.RowCount() == 10);
    CHECK(timeline.At(1).stream == 0);
    CHECK(timeline.At(1).line == 1);
    CHECK(timeline.At(2).stream == 1);
    CHECK(timeline.At(4).line == 2);
    CHECK(timeline.At(5).stream == 0);
    CHECK(timeline.At(5).line == 2);
    CHECK(timeline.At(9).stream == 1);
    CHECK(timeline.At(9).line == 6);
}

TEST_CASE("a run is the rows around a row that are consecutive lines of one stream") {
    Timeline timeline;
    timeline.Append(0, 0, 2);
    timeline.Append(1, 0, 3);
    timeline.Append(0, 2, 1);

    const RunOfRows middle = timeline.RunAt(3);

    CHECK(middle.first_row == 2);
    CHECK(middle.row_count == 3);
    CHECK(middle.first.stream == 1);
    CHECK(middle.first.line == 0);
}

TEST_CASE("lines of a stream that do not carry on its last run are a run of their own") {
    Timeline timeline;

    timeline.Append(0, 0, 2);
    timeline.Append(0, 5, 2);

    CHECK(timeline.RunAt(1).row_count == 2);
    CHECK(timeline.At(2).line == 5);
    CHECK(timeline.RunAt(2).first_row == 2);
}

TEST_CASE("appending no lines changes nothing") {
    Timeline timeline;
    timeline.Append(0, 0, 2);

    timeline.Append(1, 0, 0);

    CHECK(timeline.RowCount() == 2);
    CHECK(timeline.RunAt(1).row_count == 2);
}

TEST_CASE("a cleared timeline starts again from nothing") {
    Timeline timeline;
    timeline.Append(0, 0, 2);

    timeline.Clear();
    timeline.Append(1, 7, 1);

    CHECK(timeline.RowCount() == 1);
    CHECK(timeline.At(0).stream == 1);
    CHECK(timeline.At(0).line == 7);
}

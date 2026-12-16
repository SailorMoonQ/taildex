// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <random>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "session/timeline.h"

using taildex::session::kRunsPerBlock;
using taildex::session::Place;
using taildex::session::RunOfRows;
using taildex::session::Timeline;

namespace {

// The same order kept the plain way: a row at a time.
class PlainOrder {
 public:
    void Append(std::uint32_t stream, std::uint64_t line_count) {
        if (stream >= next_line_.size()) next_line_.resize(stream + 1, 0);
        for (std::uint64_t i = 0; i < line_count; ++i) rows_.push_back({stream, next_line_[stream]++});
    }

    [[nodiscard]] std::size_t RowCount() const { return rows_.size(); }
    [[nodiscard]] Place At(std::size_t row) const { return rows_[row]; }
    [[nodiscard]] std::uint64_t LineCount(std::uint32_t stream) const {
        return stream < next_line_.size() ? next_line_[stream] : 0;
    }

    // The rows around `row` that are of its stream.
    [[nodiscard]] RunOfRows RunAt(std::size_t row) const {
        std::size_t first = row;
        while (first > 0 && rows_[first - 1].stream == rows_[row].stream) --first;
        std::size_t end = row + 1;
        while (end < rows_.size() && rows_[end].stream == rows_[row].stream) ++end;

        RunOfRows run;
        run.first_row = first;
        run.row_count = end - first;
        run.first = rows_[first];
        return run;
    }

 private:
    std::vector<Place> rows_;
    std::vector<std::uint64_t> next_line_;
};

void RequireSame(const Timeline& timeline, const PlainOrder& plain) {
    REQUIRE(timeline.RowCount() == plain.RowCount());
    for (std::size_t row = 0; row < plain.RowCount(); ++row) {
        const Place place = timeline.At(row);
        const Place expected = plain.At(row);
        INFO("row " << row);
        REQUIRE(place.stream == expected.stream);
        REQUIRE(place.line == expected.line);
    }
}

}  // namespace

TEST_CASE("an empty timeline has no rows") {
    const Timeline timeline;

    CHECK(timeline.RowCount() == 0);
}

TEST_CASE("the rows of one stream are its lines in order") {
    Timeline timeline;

    timeline.Append(0, 3);
    timeline.Append(0, 2);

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

    one_append.Append(0, 100'000);
    for (std::uint64_t line = 0; line < 100'000; ++line) many_appends.Append(0, 1);

    CHECK(many_appends.RowCount() == 100'000);
    CHECK(many_appends.RunAt(99'999).row_count == 100'000);
    CHECK(many_appends.MemoryBytes() <= one_append.MemoryBytes() * 2);
}

TEST_CASE("rows of several streams are the next lines of each, where they were put") {
    Timeline timeline;

    timeline.Append(0, 2);     // rows 0-1: lines 0-1 of stream 0
    timeline.Append(1, 3);     // rows 2-4: lines 0-2 of stream 1
    timeline.Append(0, 1);     // row 5: line 2 of stream 0
    timeline.Append(1, 4);     // rows 6-9: lines 3-6 of stream 1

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
    timeline.Append(0, 2);
    timeline.Append(1, 3);
    timeline.Append(0, 1);

    const RunOfRows middle = timeline.RunAt(3);

    CHECK(middle.first_row == 2);
    CHECK(middle.row_count == 3);
    CHECK(middle.first.stream == 1);
    CHECK(middle.first.line == 0);
}

TEST_CASE("appending no lines changes nothing") {
    Timeline timeline;
    timeline.Append(0, 2);

    timeline.Append(1, 0);

    CHECK(timeline.RowCount() == 2);
    CHECK(timeline.RunAt(1).row_count == 2);
}

TEST_CASE("a cleared timeline starts again from nothing") {
    Timeline timeline;
    for (std::size_t run = 0; run < 3 * kRunsPerBlock; ++run) timeline.Append(run % 2, 1);

    timeline.Clear();
    timeline.Append(1, 2);

    CHECK(timeline.RowCount() == 2);
    CHECK(timeline.At(0).stream == 1);
    CHECK(timeline.At(0).line == 0);
    CHECK(timeline.At(1).line == 1);
}

TEST_CASE("a timeline of thousands of runs is the order kept a row at a time") {
    std::mt19937_64 random(21);

    for (int round = 0; round < 6; ++round) {
        // A few streams, or more than a byte can number; short runs, with
        // some too long for one byte and for two.
        const std::uint32_t stream_count = round % 2 == 0 ? 3 : 300;
        Timeline timeline;
        PlainOrder plain;
        for (std::size_t run = 0; run < 5 * kRunsPerBlock + 77; ++run) {
            const auto stream = static_cast<std::uint32_t>(random() % stream_count);
            std::uint64_t line_count = 1 + random() % 4;
            if (random() % 50 == 0) line_count = 250 + random() % 20;
            if (random() % 400 == 0) line_count = 65'530 + random() % 20;

            timeline.Append(stream, line_count);
            plain.Append(stream, line_count);
        }

        INFO("round " << round);
        RequireSame(timeline, plain);
    }
}

TEST_CASE("a run is whole where one block of the timeline ends and the next begins") {
    std::mt19937_64 random(22);
    Timeline timeline;
    PlainOrder plain;
    // Two streams and appends of a line or two: the same stream is often
    // appended to twice running, and some of those fall on the end of a block.
    for (std::size_t append = 0; append < 9 * kRunsPerBlock; ++append) {
        const auto stream = static_cast<std::uint32_t>(random() % 2);
        const std::uint64_t line_count = 1 + random() % 2;
        timeline.Append(stream, line_count);
        plain.Append(stream, line_count);
    }

    REQUIRE(timeline.RowCount() == plain.RowCount());
    for (std::size_t row = 0; row < plain.RowCount(); ++row) {
        const RunOfRows run = timeline.RunAt(row);
        const RunOfRows expected = plain.RunAt(row);
        INFO("row " << row);
        REQUIRE(run.first_row == expected.first_row);
        REQUIRE(run.row_count == expected.row_count);
        REQUIRE(run.first.stream == expected.first.stream);
        REQUIRE(run.first.line == expected.first.line);
    }
}

TEST_CASE("the row of a line of a stream is where that line was put") {
    std::mt19937_64 random(23);

    for (int round = 0; round < 4; ++round) {
        const std::uint32_t stream_count = round % 2 == 0 ? 3 : 40;
        Timeline timeline;
        PlainOrder plain;
        for (std::size_t run = 0; run < 6 * kRunsPerBlock + 31; ++run) {
            // Stream 0 is left out of long stretches, so that whole blocks
            // have no line of it.
            const bool stretch_without_first = (run / 700) % 2 == 1;
            const auto stream = static_cast<std::uint32_t>(
                stretch_without_first ? 1 + random() % (stream_count - 1) : random() % stream_count);
            const std::uint64_t line_count = 1 + random() % 3;
            timeline.Append(stream, line_count);
            plain.Append(stream, line_count);
        }

        // Every row, asked for by its stream and line, is itself.
        for (std::size_t row = 0; row < plain.RowCount(); ++row) {
            const Place place = plain.At(row);
            INFO("round " << round << ", row " << row);
            REQUIRE(timeline.RowOf(place.stream, place.line) == row);
        }
        for (std::uint32_t stream = 0; stream <= stream_count; ++stream) {
            INFO("round " << round << ", stream " << stream);
            REQUIRE(timeline.LineCount(stream) == plain.LineCount(stream));
        }
    }
}

TEST_CASE("a block whose longest run is at the edge of a width keeps every count") {
    // 255, 65535 and 4294967295 are the most one, two and four bytes hold.
    for (const std::uint64_t longest : {255ULL, 256ULL, 65'535ULL, 65'536ULL, 4'294'967'295ULL, 4'294'967'296ULL}) {
        Timeline timeline;
        for (std::size_t run = 0; run < kRunsPerBlock; ++run) {
            timeline.Append(run % 2, run == 100 ? longest : 3);
        }
        timeline.Append(2, 5);

        // Run 100 is of stream 0, after fifty runs of three lines of it.
        INFO("longest run " << longest);
        const std::uint64_t first_row_of_long_run = 100 * 3;
        CHECK(timeline.RunAt(first_row_of_long_run).row_count == longest);
        CHECK(timeline.At(first_row_of_long_run + longest - 1).line == 50 * 3 + longest - 1);
        CHECK(timeline.At(first_row_of_long_run + longest).stream == 1);
        CHECK(timeline.At(first_row_of_long_run + longest).line == 50 * 3);
        CHECK(timeline.RowCount() == (kRunsPerBlock - 1) * 3 + longest + 5);
        CHECK(timeline.At(timeline.RowCount() - 1).stream == 2);
        CHECK(timeline.At(timeline.RowCount() - 1).line == 4);
    }
}

TEST_CASE("streams that alternate line by line cost a few bytes a row") {
    Timeline timeline;
    const std::size_t rows = 1000 * kRunsPerBlock;

    for (std::size_t row = 0; row < rows; ++row) timeline.Append(row % 4, 1);

    // A byte for the stream and a byte for the count, and each block's
    // account of what came before it.
    CHECK(static_cast<double>(timeline.MemoryBytes()) / static_cast<double>(rows) < 2.5);
}

namespace {

void RequireSameRun(const RunOfRows& run, const RunOfRows& expected) {
    REQUIRE(run.first_row == expected.first_row);
    REQUIRE(run.row_count == expected.row_count);
    REQUIRE(run.first.stream == expected.first.stream);
    REQUIRE(run.first.line == expected.first.line);
}

}  // namespace

TEST_CASE("a walk gives the run of each row asked about in order") {
    Timeline timeline;
    timeline.Append(0, 2);     // rows 0-1
    timeline.Append(1, 3);     // rows 2-4
    timeline.Append(0, 1);     // row 5
    Timeline::Walk walk(timeline);

    for (std::uint64_t row = 0; row < timeline.RowCount(); ++row) {
        INFO("row " << row);
        RequireSameRun(walk.RunAt(row), timeline.RunAt(row));
    }
    CHECK(walk.RunAt(5).first.line == 2);
}

TEST_CASE("a walk gives a run as long as it has grown since") {
    Timeline timeline;
    timeline.Append(0, 2);
    timeline.Append(1, 1);
    Timeline::Walk walk(timeline);
    REQUIRE(walk.RunAt(2).row_count == 1);

    timeline.Append(1, 4);

    CHECK(walk.RunAt(2).row_count == 5);
    CHECK(walk.RunAt(6).first_row == 2);
}

TEST_CASE("a walk goes on from a block that was full, and from one sealed since") {
    Timeline timeline;
    for (std::size_t run = 0; run < kRunsPerBlock; ++run) timeline.Append(run % 2, 1);
    Timeline::Walk walk(timeline);
    const std::uint64_t last_row = kRunsPerBlock - 1;
    REQUIRE(walk.RunAt(last_row).row_count == 1);

    // The full block's last run grows, and only then does another run seal it.
    timeline.Append(1, 2);
    CHECK(walk.RunAt(last_row + 2).row_count == 3);
    timeline.Append(0, 1);
    timeline.Append(1, 1);

    RequireSameRun(walk.RunAt(last_row + 3), timeline.RunAt(last_row + 3));
    RequireSameRun(walk.RunAt(last_row + 4), timeline.RunAt(last_row + 4));
    CHECK(walk.RunAt(last_row + 4).first.line == kRunsPerBlock / 2 + 2);
}

TEST_CASE("a walk knows the lines of a stream first seen after it began") {
    Timeline timeline;
    timeline.Append(0, 3);
    Timeline::Walk walk(timeline);
    REQUIRE(walk.RunAt(0).row_count == 3);

    timeline.Append(4, 2);
    timeline.Append(0, 1);
    timeline.Append(4, 1);

    CHECK(walk.RunAt(3).first.stream == 4);
    CHECK(walk.RunAt(3).first.line == 0);
    CHECK(walk.RunAt(6).first.line == 2);
}

TEST_CASE("a walk asked about an earlier row, or one far on, gives its run") {
    Timeline timeline;
    for (std::size_t run = 0; run < 5 * kRunsPerBlock; ++run) timeline.Append(static_cast<std::uint32_t>(run % 3), 1 + run % 2);
    Timeline::Walk walk(timeline);
    const std::uint64_t far_row = timeline.RowCount() - 2;

    RequireSameRun(walk.RunAt(10), timeline.RunAt(10));
    RequireSameRun(walk.RunAt(far_row), timeline.RunAt(far_row));
    RequireSameRun(walk.RunAt(4), timeline.RunAt(4));
    RequireSameRun(walk.RunAt(5), timeline.RunAt(5));
}

TEST_CASE("a walk over a timeline that was cleared and filled again is in the new one") {
    Timeline timeline;
    timeline.Append(0, 2);
    timeline.Append(1, 2);
    timeline.Append(0, 2);
    Timeline::Walk walk(timeline);
    REQUIRE(walk.RunAt(5).first.line == 2);

    timeline.Clear();
    timeline.Append(1, 4);
    timeline.Append(0, 3);

    // Row 5 was line 3 of stream 0 before, and the walk stood at its run.
    CHECK(walk.RunAt(5).first_row == 4);
    CHECK(walk.RunAt(5).first.line == 0);
    CHECK(walk.RunAt(5).row_count == 3);
}

TEST_CASE("walks over a timeline that grows and is cleared answer as the order kept a row at a time") {
    std::mt19937 random(20261215);
    const auto below = [&random](std::uint64_t end) { return std::uniform_int_distribution<std::uint64_t>(0, end - 1)(random); };

    for (int round = 0; round < 40; ++round) {
        Timeline timeline;
        PlainOrder plain;
        std::vector<Timeline::Walk> walks(3, Timeline::Walk(timeline));
        std::vector<std::uint64_t> last_asked(walks.size(), 0);
        // Runs of one line mostly, as records that alternate make them, or
        // long ones; few streams at first and more later.
        const bool short_runs = round % 2 == 0;

        for (int step = 0; step < 3000; ++step) {
            const std::uint64_t what = below(100);
            if (what < 1 && round % 4 == 3) {
                timeline.Clear();
                plain = PlainOrder();
            } else if (what < 55) {
                const std::uint32_t stream = static_cast<std::uint32_t>(below(step < 1500 ? 3 : 7));
                const std::uint64_t line_count = short_runs ? 1 + below(2) : 1 + below(40);
                timeline.Append(stream, line_count);
                plain.Append(stream, line_count);
            } else if (plain.RowCount() > 0) {
                // Mostly the row asked about last or one a little further
                // on, as a view asks; now and then any row at all.
                const std::size_t walk = static_cast<std::size_t>(below(walks.size()));
                std::uint64_t row = below(plain.RowCount());
                if (below(10) < 8 && last_asked[walk] < plain.RowCount()) {
                    row = std::min<std::uint64_t>(last_asked[walk] + below(4), plain.RowCount() - 1);
                }
                last_asked[walk] = row;

                INFO("round " << round << ", step " << step << ", row " << row);
                RequireSameRun(walks[walk].RunAt(row), plain.RunAt(static_cast<std::size_t>(row)));
            }
        }
    }
}

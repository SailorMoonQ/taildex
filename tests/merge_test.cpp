// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// Several streams in one view. The streams here are written in a format made
// for the purpose: a line "t" and a digit begins a record at that time, and
// any other line carries a record on. Times of one digit make ties common
// and let a stream's times go backwards, which is where an order is decided.
//
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <random>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "format/format.h"
#include "session/session.h"
#include "support/index_script.h"
#include "taildex/memory_source.h"
#include "taildex/source.h"

using taildex::MemorySource;
using taildex::format::Format;
using taildex::format::ParsedLine;
using taildex::session::Row;
using taildex::session::Session;
using taildex::session::StreamId;
using taildex::session::StreamOptions;
using taildex::session::ViewState;

namespace {

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
constexpr std::size_t kEveryRow = std::numeric_limits<std::size_t>::max();

// "t3 anything" begins a record at time 3.
class TimedFormat final : public Format {
 public:
    ParsedLine Parse(std::string_view line) const override {
        ParsedLine parsed;
        parsed.message = line;
        if (line.size() < 2 || line[0] != 't' || line[1] < '0' || line[1] > '9') return parsed;

        parsed.starts_record = true;
        parsed.time_nanos = line[1] - '0';
        return parsed;
    }
};

StreamOptions Timed(std::uint32_t max_record_lines = 256) {
    StreamOptions options;
    options.format = std::make_shared<TimedFormat>();
    options.max_record_lines = max_record_lines;
    return options;
}

// A session whose streams the test goes on writing to.
struct Streams {
    StreamId Add(std::string text, StreamOptions options = Timed()) {
        auto owned = std::make_unique<MemorySource>(std::move(text));
        sources.push_back(owned.get());
        return session.AddStream("stream " + std::to_string(sources.size()), std::move(owned), std::move(options));
    }

    // A stream with no file yet.
    StreamId AddAbsent() {
        auto owned = std::make_unique<MemorySource>();
        sources.push_back(owned.get());
        return session.AddStream("stream " + std::to_string(sources.size()), std::move(owned), Timed());
    }

    std::vector<MemorySource*> sources;
    Session session;
};

// The view as "stream:text" a row, which is easy to read in a failure.
std::vector<std::string> ViewOf(Session& session) {
    std::vector<std::string> view;
    for (const Row& row : session.ReadRows(session.State().generation, 0, kEveryRow).rows) {
        view.push_back(std::to_string(row.stream) + ":" + row.text);
    }

    return view;
}

using View = std::vector<std::string>;

// Which line of which stream a row is.
struct Placed {
    StreamId stream;
    std::uint64_t line;

    bool operator==(const Placed& other) const { return stream == other.stream && line == other.line; }
};

std::vector<Placed> PlacesOf(Session& session) {
    std::vector<Placed> places;
    for (const Row& row : session.ReadRows(session.State().generation, 0, kEveryRow).rows) {
        places.push_back({row.stream, row.line});
    }

    return places;
}

// THE ORDER OF WHAT IS THERE TO BE READ, worked out from the whole of every
// text at once: the lines of each stream are grouped into records, a record
// that gave no time takes the time of the one before it, and the records are
// taken one at a time, each time from the stream whose next record is
// earliest, the stream added first when two are as early.
std::vector<Placed> OrderOf(const std::vector<std::string>& texts, std::uint32_t max_record_lines) {
    const TimedFormat format;
    struct Record {
        std::uint64_t first_line;
        std::uint64_t line_count;
        std::int64_t time;
    };

    std::vector<std::vector<Record>> records(texts.size());
    for (std::size_t stream = 0; stream < texts.size(); ++stream) {
        taildex::testing::IndexRules rules;
        rules.max_line_bytes = 32 * 1024;
        rules.format = &format;
        rules.max_record_lines = max_record_lines;
        const std::vector<taildex::testing::ExpectedLine> lines = taildex::testing::LinesOf(texts[stream], rules);

        std::int64_t last_time = std::numeric_limits<std::int64_t>::min();
        for (std::size_t line = 0; line < lines.size(); ++line) {
            if (!lines[line].starts_record) {
                ++records[stream].back().line_count;
                continue;
            }

            const std::string text = texts[stream].substr(lines[line].offset, lines[line].length);
            const ParsedLine parsed = format.Parse(text);
            if (parsed.time_nanos) last_time = *parsed.time_nanos;
            records[stream].push_back({line, 1, last_time});
        }
    }

    std::vector<Placed> order;
    std::vector<std::size_t> next(texts.size(), 0);
    while (true) {
        std::size_t earliest = texts.size();
        for (std::size_t stream = 0; stream < texts.size(); ++stream) {
            if (next[stream] == records[stream].size()) continue;
            if (earliest == texts.size() ||
                records[stream][next[stream]].time < records[earliest][next[earliest]].time) {
                earliest = stream;
            }
        }
        if (earliest == texts.size()) break;

        const Record& record = records[earliest][next[earliest]++];
        for (std::uint64_t i = 0; i < record.line_count; ++i) {
            order.push_back({static_cast<StreamId>(earliest), record.first_line + i});
        }
    }

    return order;
}

std::string RandomTimedText(std::mt19937_64& random, std::size_t lines) {
    constexpr std::string_view kLines[] = {"t0 a\n", "t1 b\n", "t1 c\n", "t2 d\n", "t3 e\n", "under\n", "  more\n", "\n"};

    std::string text;
    for (std::size_t i = 0; i < lines; ++i) text += kLines[random() % std::size(kLines)];

    return text;
}

}  // namespace

TEST_CASE("rows of two streams are in order of their records' times") {
    Streams streams;
    streams.Add("t1 a\nt3 b\nt5 c\n");
    streams.Add("t2 x\nt4 y\n");

    const ViewState state = streams.session.Poll(kNoBudget);

    CHECK(state.caught_up);
    CHECK(ViewOf(streams.session) == View{"0:t1 a", "1:t2 x", "0:t3 b", "1:t4 y", "0:t5 c"});
}

TEST_CASE("of records with the same time the one of the stream added first comes first") {
    Streams streams;
    streams.Add("t1 a\nt1 b\n");
    streams.Add("t1 x\nt1 y\n");

    streams.session.Poll(kNoBudget);

    CHECK(ViewOf(streams.session) == View{"0:t1 a", "0:t1 b", "1:t1 x", "1:t1 y"});
}

TEST_CASE("a record and the lines under it stay together") {
    Streams streams;
    streams.Add("t1 a\n  under a\n  more a\nt4 b\n");
    streams.Add("t2 x\n  under x\nt3 y\n");

    streams.session.Poll(kNoBudget);

    CHECK(ViewOf(streams.session) ==
          View{"0:t1 a", "0:  under a", "0:  more a", "1:t2 x", "1:  under x", "1:t3 y", "0:t4 b"});
}

TEST_CASE("a stream keeps its own order when its times go backwards") {
    Streams streams;
    streams.Add("t5 a\nt1 b\n");
    streams.Add("t3 x\n");

    streams.session.Poll(kNoBudget);

    // The second stream's record is earlier than the first stream's first,
    // and "t1 b" cannot come before the "t5 a" that was written before it.
    CHECK(ViewOf(streams.session) == View{"1:t3 x", "0:t5 a", "0:t1 b"});
}

TEST_CASE("a stream that never gives a time comes before the ones that do") {
    Streams streams;
    streams.Add("t1 a\nt2 b\n");
    streams.Add("raw one\nraw two\n");

    streams.session.Poll(kNoBudget);

    CHECK(ViewOf(streams.session) == View{"1:raw one", "1:raw two", "0:t1 a", "0:t2 b"});
}

TEST_CASE("a record that gives no time goes with the record before it in its stream") {
    Streams streams;
    // With records of two lines at most, "third" and "fourth" are records by
    // themselves and have no time of their own.
    streams.Add("t2 a\nsecond\nthird\nfourth\nt6 b\n", Timed(2));
    streams.Add("t1 x\nt4 y\n");

    streams.session.Poll(kNoBudget);

    CHECK(ViewOf(streams.session) ==
          View{"1:t1 x", "0:t2 a", "0:second", "0:third", "0:fourth", "1:t4 y", "0:t6 b"});
}

TEST_CASE("what is there to be read comes out in the same order however the reading is cut up") {
    std::mt19937_64 random(77);

    for (int round = 0; round < 400; ++round) {
        const std::size_t stream_count = 1 + random() % 4;
        const auto max_record_lines = static_cast<std::uint32_t>(1 + random() % 4);
        Streams streams;
        std::vector<std::string> texts;
        for (std::size_t i = 0; i < stream_count; ++i) {
            texts.push_back(RandomTimedText(random, random() % 30));
            streams.Add(texts.back(), Timed(max_record_lines));
        }

        // Budgets from a byte up, so that reads end inside lines and records.
        ViewState state = streams.session.Poll(random() % 40);
        int polls = 1;
        while (!state.caught_up && polls < 100'000) {
            state = streams.session.Poll(1 + random() % 40);
            ++polls;
        }

        INFO("round " << round << ", " << stream_count << " streams");
        REQUIRE(state.caught_up);
        REQUIRE(PlacesOf(streams.session) == OrderOf(texts, max_record_lines));
    }
}

TEST_CASE("streams that go on being written end up whole in the view, each in its own order") {
    std::mt19937_64 random(78);

    for (int round = 0; round < 200; ++round) {
        const std::size_t stream_count = 1 + random() % 3;
        Streams streams;
        std::vector<std::string> texts(stream_count);
        for (std::size_t i = 0; i < stream_count; ++i) streams.Add("");
        const std::uint64_t generation = streams.session.State().generation;

        std::uint64_t rows_seen = 0;
        for (int step = 0; step < 80; ++step) {
            if (random() % 3 != 0) {
                const std::size_t stream = random() % stream_count;
                const std::string more = RandomTimedText(random, random() % 4);
                streams.sources[stream]->Append(more);
                texts[stream] += more;
            } else {
                const ViewState state = streams.session.Poll(random() % 60);

                // The view only grows, and at its end.
                REQUIRE(state.generation == generation);
                REQUIRE(state.end_row >= rows_seen);
                rows_seen = state.end_row;
            }
        }
        while (!streams.session.Poll(kNoBudget).caught_up) {
        }

        // Every line of every stream is a row once, and a stream's lines are
        // in the order it wrote them.
        std::vector<std::uint64_t> next_line(stream_count, 0);
        for (const Placed& place : PlacesOf(streams.session)) {
            INFO("round " << round);
            REQUIRE(place.line == next_line[place.stream]);
            ++next_line[place.stream];
        }
        for (std::size_t stream = 0; stream < stream_count; ++stream) {
            const auto line_count = static_cast<std::uint64_t>(std::count(texts[stream].begin(), texts[stream].end(), '\n'));
            INFO("round " << round << ", stream " << stream);
            REQUIRE(next_line[stream] == line_count);
        }
    }
}

TEST_CASE("rows of a stream wait until a stream that is behind has been read up to their time") {
    Streams streams;
    streams.Add("t5 late\n");
    streams.Add("t1 a\nt2 b\nt3 c\nt4 d\n");

    // Enough to read the first stream whole and one line of the second.
    const ViewState partly = streams.session.Poll(13);
    const View view_partly = ViewOf(streams.session);
    streams.session.Poll(kNoBudget);

    // "t5 late" has been read, and is not a row yet: the second stream may
    // still hold something earlier.
    CHECK_FALSE(partly.caught_up);
    CHECK(view_partly == View{"1:t1 a"});
    CHECK(ViewOf(streams.session) == View{"1:t1 a", "1:t2 b", "1:t3 c", "1:t4 d", "0:t5 late"});
}

TEST_CASE("streams whose times run together are read in step, within the budget") {
    Streams streams;
    std::string long_text;
    for (int line = 0; line < 20'000; ++line) long_text += "t1 a line of some length to read\n";
    streams.Add(long_text);
    streams.Add(long_text);
    streams.Add(long_text);

    // Much less than any of the streams.
    const std::size_t budget = 400 * 1024;
    streams.session.Poll(budget);
    const std::vector<taildex::session::StreamState> states = streams.session.Streams();

    // No stream is read more than a slice ahead of what the view could take,
    // so none is left unread and none is read alone.
    std::uint64_t lines_read = 0;
    for (const taildex::session::StreamState& state : states) {
        CHECK(state.line_count > 1000);
        CHECK_FALSE(state.caught_up);
        lines_read += state.line_count;
    }
    CHECK(lines_read <= budget / 33 + 3);
}

TEST_CASE("what is read ahead of the view stays small however far apart the streams are") {
    // The first stream is all earlier than the second: every row of it must
    // be placed before any of the second, and the second is not read on
    // while it waits.
    Streams streams;
    std::string early;
    std::string late;
    for (int line = 0; line < 50'000; ++line) early += "t1 early line of some length\n";
    for (int line = 0; line < 50'000; ++line) late += "t2 late line of some length\n";
    streams.Add(early);
    streams.Add(late);

    streams.session.Poll(600 * 1024);
    const std::vector<taildex::session::StreamState> states = streams.session.Streams();

    // At most the slice that showed the second stream had nothing earlier.
    CHECK(states[0].line_count > 15'000);
    CHECK(states[1].line_count < 3'000);
}

TEST_CASE("a quiet stream's line is a row as soon as a busy stream has been read up to it") {
    Streams streams;
    std::string busy;
    for (int line = 0; line < 2000; ++line) busy += "t1 busy busy busy busy busy busy\n";
    streams.Add(busy);
    streams.Add("");
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    const std::uint64_t rows_before = streams.session.State().end_row;

    // The busy stream writes a lot more, the quiet one a single line, later.
    streams.sources[0]->Append(busy);
    streams.sources[1]->Append("t2 quiet\n");
    ViewState state = streams.session.Poll(8 * 1024);
    int polls = 1;
    while (!state.caught_up) {
        state = streams.session.Poll(8 * 1024);
        ++polls;
    }

    const View view = ViewOf(streams.session);
    CHECK(state.end_row == rows_before + 2001);
    CHECK(view.back() == "1:t2 quiet");
    CHECK(polls < 20);
}

TEST_CASE("a stream that cannot be read does not hold the others back") {
    Streams streams;
    streams.Add("t1 a\nt2 b\n");
    streams.Add("t1 x\n");
    streams.sources[1]->MakeUnreadable("permission denied");

    const ViewState state = streams.session.Poll(kNoBudget);

    CHECK(ViewOf(streams.session) == View{"0:t1 a", "0:t2 b"});
    CHECK_FALSE(state.caught_up);
    CHECK(streams.session.Streams()[1].error == "permission denied");
}

TEST_CASE("a stream with no file yet does not hold the others back, and joins when it is written") {
    Streams streams;
    streams.Add("t1 a\n");
    streams.AddAbsent();
    const ViewState before = streams.session.Poll(kNoBudget);

    streams.sources[1]->Append("t0 x\n");
    const ViewState after = streams.session.Poll(kNoBudget);

    CHECK(before.end_row == 1);
    CHECK(before.caught_up);
    CHECK(after.generation == before.generation);
    // Earlier by its time, but the view only changes at its end.
    CHECK(ViewOf(streams.session) == View{"0:t1 a", "1:t0 x"});
}

TEST_CASE("a stream added to a view that has rows joins at its end") {
    Streams streams;
    streams.Add("t5 a\nt6 b\n");
    const ViewState before = streams.session.Poll(kNoBudget);

    streams.Add("t1 x\nt7 y\n");
    const ViewState after = streams.session.Poll(kNoBudget);

    CHECK(after.generation == before.generation);
    CHECK(ViewOf(streams.session) == View{"0:t5 a", "0:t6 b", "1:t1 x", "1:t7 y"});
}

TEST_CASE("the last lines of a record, read later, stay with it when nothing came between") {
    Streams streams;
    streams.Add("t1 a\n");
    streams.Add("");
    streams.session.Poll(kNoBudget);

    streams.sources[0]->Append("  under a\n");
    streams.session.Poll(kNoBudget);

    CHECK(ViewOf(streams.session) == View{"0:t1 a", "0:  under a"});
    const auto record = streams.session.RecordOf(streams.session.State().generation, 1);
    REQUIRE(record.has_value());
    CHECK(record->first_row == 0);
    CHECK(record->row_count == 2);
}

TEST_CASE("the rest of a record goes before anything else that waits, to stay with its record") {
    Streams streams;
    streams.Add("t5 a\n");
    streams.Add("");
    streams.session.Poll(kNoBudget);

    // Read in the same poll: the rest of "t5 a", and a record of the other
    // stream that is earlier by its time. Neither can go where its time says,
    // the view only changes at its end; the rest of the record goes first.
    streams.sources[1]->Append("t3 x\n");
    streams.sources[0]->Append("  under a\n");
    streams.session.Poll(kNoBudget);

    CHECK(ViewOf(streams.session) == View{"0:t5 a", "0:  under a", "1:t3 x"});
}

TEST_CASE("the last lines of a record, read after another stream's rows, go to the end") {
    Streams streams;
    streams.Add("t1 a\n");
    streams.Add("");
    streams.session.Poll(kNoBudget);
    streams.sources[1]->Append("t2 x\n");
    streams.session.Poll(kNoBudget);

    streams.sources[0]->Append("  under a\n");
    const ViewState state = streams.session.Poll(kNoBudget);

    // Not put under "t1 a": that would move a row that was already given.
    CHECK(ViewOf(streams.session) == View{"0:t1 a", "1:t2 x", "0:  under a"});
    // Away from its record, it is a group of its own.
    const auto late = streams.session.RecordOf(state.generation, 2);
    REQUIRE(late.has_value());
    CHECK(late->first_row == 2);
    CHECK(late->row_count == 1);
}

TEST_CASE("one stream becoming another starts the whole view over, in order again") {
    Streams streams;
    streams.Add("t1 a\nt3 b\n");
    streams.Add("t2 x\nt4 y\n");
    const ViewState before = streams.session.Poll(kNoBudget);

    streams.sources[1]->Replace("t0 new\n");
    const ViewState after = streams.session.Poll(kNoBudget);

    CHECK(after.generation != before.generation);
    CHECK(after.caught_up);
    CHECK(ViewOf(streams.session) == View{"1:t0 new", "0:t1 a", "0:t3 b"});
}

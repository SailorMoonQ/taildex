// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// Filtered views. The streams are written in a format made for the purpose:
// "t3 E text" begins a record at time 3 with level E (D, I, W or E), and any
// other line carries a record on.
//
#include <algorithm>
#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <memory>
#include <optional>
#include <random>
#include <set>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <catch2/catch_test_macros.hpp>

#include "support/test_matchers.h"
#include "taildex/format.h"
#include "taildex/matcher.h"
#include "taildex/memory_source.h"
#include "taildex/session.h"
#include "taildex/view.h"

using taildex::MemorySource;
using taildex::Format;
using taildex::Level;
using taildex::ParsedLine;
using taildex::Filter;
using taildex::LineOfStream;
using taildex::RowOfLine;
using taildex::StreamNames;
using taildex::Row;
using taildex::RowsRead;
using taildex::Session;
using taildex::StreamId;
using taildex::StreamOptions;
using taildex::View;
using taildex::ViewState;

namespace {

constexpr std::size_t kNoBudget = std::numeric_limits<std::size_t>::max();
constexpr std::size_t kEveryRow = std::numeric_limits<std::size_t>::max();

// "t3 E text" begins a record at time 3, of level E.
class LeveledFormat final : public Format {
 public:
    ParsedLine Parse(std::string_view line) const override {
        ParsedLine parsed;
        parsed.message = line;
        if (line.size() < 4 || line[0] != 't' || line[1] < '0' || line[1] > '9' || line[2] != ' ') return parsed;

        parsed.starts_record = true;
        parsed.time_nanos = line[1] - '0';
        if (line[3] == 'D') parsed.level = Level::kDebug;
        if (line[3] == 'I') parsed.level = Level::kInfo;
        if (line[3] == 'W') parsed.level = Level::kWarn;
        if (line[3] == 'E') parsed.level = Level::kError;
        return parsed;
    }
};

// A session whose streams the test goes on writing to.
struct Streams {
    StreamId Add(std::string text, std::string name = "stream") {
        StreamOptions options;
        options.format = std::make_shared<LeveledFormat>();
        auto owned = std::make_unique<MemorySource>(std::move(text));
        sources.push_back(owned.get());
        return session.AddStream(std::move(name), std::move(owned), std::move(options));
    }

    Streams() { taildex::testing::AddTestMatchers(session); }

    std::vector<MemorySource*> sources;
    Session session;
};

Filter OnlyLevels(std::initializer_list<Level> levels) {
    Filter filter;
    filter.levels.fill(false);
    for (const Level level : levels) filter.levels[LevelIndex(level)] = true;

    return filter;
}

Filter WithWords(std::vector<std::string> words) {
    Filter filter;
    filter.words = std::move(words);
    return filter;
}

// A view's rows as "stream:text".
std::vector<std::string> RowsOf(View& view) {
    std::vector<std::string> rows;
    for (const Row& row : view.ReadRows(view.State().generation, 0, kEveryRow).rows) {
        rows.push_back(std::to_string(row.stream) + ":" + row.text);
    }

    return rows;
}

using Rows = std::vector<std::string>;

std::string LowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }

    return text;
}

// WHAT A FILTER LETS THROUGH, worked out from all of the session's rows at
// once: the rows are grouped into records (a row begins one when it is a
// record's first line or is of another stream than the row above), and a
// record's rows are kept when its level is let through, its stream is not
// left out, every word is in the text of one of its rows, and the matcher
// the filter names, if it names one, lets it through.
Rows Filtered(Session& session, const Filter& filter) {
    const std::vector<Row> rows = session.ReadRows(session.State().generation, 0, kEveryRow).rows;

    Rows kept;
    std::size_t begin = 0;
    while (begin < rows.size()) {
        std::size_t end = begin + 1;
        while (end < rows.size() && !rows[end].starts_record && rows[end].stream == rows[begin].stream) ++end;

        bool passes = filter.levels[LevelIndex(rows[begin].level)];
        for (const StreamId left_out : filter.streams_left_out) {
            if (left_out == rows[begin].stream) passes = false;
        }
        const std::string name = session.Streams()[rows[begin].stream].name;
        const bool is_named = std::find(filter.stream_names.begin(), filter.stream_names.end(), name) != filter.stream_names.end();
        if (is_named != (filter.names_are == taildex::StreamNames::kOnly)) passes = false;
        for (const std::string& word : filter.words) {
            bool found = false;
            for (std::size_t row = begin; row < end; ++row) {
                if (LowerAscii(rows[row].text).find(LowerAscii(word)) != std::string::npos) found = true;
            }
            if (!found) passes = false;
        }

        // The matchers of test_matchers.h, worked out here from what they are
        // said to do. A record that nothing follows may still grow, so "lines"
        // has not been asked of it. A name nobody gave, and an argument that
        // is refused, show nothing.
        if (filter.matcher == "has" || filter.matcher == "holds") {
            bool has = false;
            for (std::size_t row = begin; row < end; ++row) {
                if (rows[row].text.find(filter.matcher_argument) != std::string::npos) has = true;
            }
            if (!has) passes = false;
        } else if (filter.matcher == "needs") {
            // It passes everything, and is held to what its maker said.
            bool has = false;
            for (std::size_t row = begin; row < end; ++row) {
                if (LowerAscii(rows[row].text).find(LowerAscii(filter.matcher_argument)) != std::string::npos) has = true;
            }
            if (!has) passes = false;
        } else if (filter.matcher == "lines") {
            const bool is_a_number = !filter.matcher_argument.empty() &&
                                     filter.matcher_argument.find_first_not_of("0123456789") == std::string::npos;
            const bool has_ended = end < rows.size();
            if (!is_a_number || !has_ended || std::to_string(end - begin) != filter.matcher_argument) passes = false;
        } else if (!filter.matcher.empty()) {
            passes = false;
        }

        for (std::size_t row = begin; passes && row < end; ++row) {
            kept.push_back(std::to_string(rows[row].stream) + ":" + rows[row].text);
        }
        begin = end;
    }

    return kept;
}

void FillUp(Session& session, View& view) {
    while (!session.Poll(kNoBudget).caught_up) {
    }
    while (!view.Advance(kNoBudget).caught_up) {
    }
}

std::string RandomLeveledText(std::mt19937_64& random, std::size_t lines) {
    constexpr std::string_view kLines[] = {
        "t0 I alpha\n", "t1 E beta gamma\n", "t1 W alpha beta\n", "t2 D delta\n", "t3 E ALPHA\n",
        "  under alpha\n", "  under gamma\n", "plain\n", "\n",
        // A word with an escape sequence in the middle of it, bytes that are
        // not UTF-8, and a letter that is not ASCII.
        "t2 I al\x1b[1mpha\n", "t2 W be\xffta\n", "t3 I caf\xC3\xA9 gamma\n",
    };

    std::string text;
    for (std::size_t i = 0; i < lines; ++i) text += kLines[random() % std::size(kLines)];

    return text;
}

Filter RandomFilter(std::mt19937_64& random, std::size_t stream_count) {
    constexpr std::string_view kWords[] = {"alpha", "beta", "GAMMA", "under", "t1", "zzz", "", "\xEF\xBF\xBD", "caf\xC3\xA9", "e\xEF\xBF\xBDt", "\xBD", "\xBF\xBD", "\xEF\xBF"};

    Filter filter;
    for (bool& level : filter.levels) level = random() % 4 != 0;
    if (random() % 3 == 0) filter.streams_left_out.push_back(static_cast<StreamId>(random() % stream_count));
    for (std::uint64_t words = random() % 3; words > 0; --words) {
        filter.words.emplace_back(kWords[random() % std::size(kWords)]);
    }

    constexpr std::string_view kMatchers[] = {"", "", "has", "holds", "needs", "lines", "nobody gave this"};
    constexpr std::string_view kArguments[] = {"alpha", "under", "1", "2", "3", "x", "", "ALPHA", "\xEF\xBF\xBD", "\xBD", "t1 e"};
    filter.matcher = kMatchers[random() % std::size(kMatchers)];
    filter.matcher_argument = kArguments[random() % std::size(kArguments)];

    return filter;
}

// A filter made from `filter` as somebody at a filter field makes one: most
// often one that lets through no more, a letter added to a word, a word
// more, a level less, a stream left out, a matcher where there was none.
// And now and then one that only looks like that: a letter taken away,
// another argument, a level more.
Filter ChangedALittle(std::mt19937_64& random, Filter filter, std::size_t stream_count) {
    constexpr std::string_view kLetters[] = {"a", "t", "e", " ", "\xBD", "1", "A"};
    const std::string_view letter = kLetters[random() % std::size(kLetters)];
    const std::uint64_t what = random() % 12;

    if (what < 3 && !filter.words.empty()) {
        std::string& word = filter.words[random() % filter.words.size()];
        word = random() % 2 == 0 ? word + std::string(letter) : std::string(letter) + word;
    } else if (what < 5) {
        filter.words.emplace_back(random() % 2 == 0 ? "alpha" : "t1");
    } else if (what == 5) {
        filter.levels[random() % filter.levels.size()] = false;
    } else if (what == 6) {
        filter.streams_left_out.push_back(static_cast<StreamId>(random() % stream_count));
    } else if (what == 7 && filter.matcher.empty()) {
        filter.matcher = random() % 2 == 0 ? "holds" : "lines";
        filter.matcher_argument = random() % 2 == 0 ? "alpha" : "2";
    } else if (what == 8 && !filter.words.empty() && !filter.words.front().empty()) {
        filter.words.front().pop_back();
    } else if (what == 9) {
        filter.matcher_argument += "a";
    } else if (what == 10) {
        filter.levels[random() % filter.levels.size()] = true;
    } else if (!filter.streams_left_out.empty()) {
        filter.streams_left_out.pop_back();
    }

    return filter;
}

bool IsPrefix(const Rows& shorter, const Rows& longer) {
    return shorter.size() <= longer.size() && std::equal(shorter.begin(), shorter.end(), longer.begin());
}

}  // namespace

TEST_CASE("a view with no filter is the session's rows") {
    Streams streams;
    streams.Add("t1 I a\n  under a\nt2 E b\n");
    View view(streams.session, Filter{});

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I a", "0:  under a", "0:t2 E b"});
}

TEST_CASE("a level filter keeps the records of the levels let through, with the lines under them") {
    Streams streams;
    streams.Add("t1 I a\n  under a\nt2 E b\n  under b\n  more b\nt3 W c\nt4 E d\n");
    View view(streams.session, OnlyLevels({Level::kError}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t2 E b", "0:  under b", "0:  more b", "0:t4 E d"});
}

TEST_CASE("a record of no level is let through only when no level is") {
    Streams streams;
    streams.Add("raw one\nt1 I a\n");
    View no_level(streams.session, OnlyLevels({Level::kNone}));
    View info(streams.session, OnlyLevels({Level::kInfo}));

    FillUp(streams.session, no_level);
    FillUp(streams.session, info);

    CHECK(RowsOf(no_level) == Rows{"0:raw one"});
    CHECK(RowsOf(info) == Rows{"0:t1 I a"});
}

TEST_CASE("the levels from one on are that level and the worse ones, and no level is below them all") {
    const std::array<bool, taildex::kLevelCount> from_warn = taildex::LevelsFrom(Level::kWarn);
    const std::array<bool, taildex::kLevelCount> from_none = taildex::LevelsFrom(Level::kNone);

    CHECK(from_warn == std::array<bool, taildex::kLevelCount>{false, false, false, false, true, true, true});
    CHECK(from_none == Filter{}.levels);
}

TEST_CASE("a filter of the levels from one on shows its records and the worse ones") {
    Streams streams;
    streams.Add("raw one\nt1 I a\nt2 W b\n  under b\nt3 E c\n");
    Filter filter;
    filter.levels = taildex::LevelsFrom(Level::kWarn);
    View view(streams.session, filter);

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t2 W b", "0:  under b", "0:t3 E c"});
}

TEST_CASE("a stream left out has no rows in the view, and a stream added later has") {
    Streams streams;
    streams.Add("t1 I a\nt3 I c\n");
    streams.Add("t2 I x\n");
    Filter filter;
    filter.streams_left_out.push_back(0);
    View view(streams.session, filter);
    FillUp(streams.session, view);
    const Rows before = RowsOf(view);

    streams.Add("t9 I late\n");
    FillUp(streams.session, view);

    CHECK(before == Rows{"1:t2 I x"});
    CHECK(RowsOf(view) == Rows{"1:t2 I x", "2:t9 I late"});
}

Filter OnlyNamed(std::vector<std::string> names) {
    Filter filter;
    filter.names_are = StreamNames::kOnly;
    filter.stream_names = std::move(names);
    return filter;
}

Filter NotNamed(std::vector<std::string> names) {
    Filter filter;
    filter.stream_names = std::move(names);
    return filter;
}

TEST_CASE("only the streams of the names given are shown, every stream of a name, and one added later by its name") {
    Streams streams;
    streams.Add("t1 I a\nt5 I e\n", "north");
    streams.Add("t2 I x\n", "south");
    streams.Add("t3 I again\n", "north");
    View view(streams.session, OnlyNamed({"north"}));
    FillUp(streams.session, view);
    const Rows before = RowsOf(view);

    // Nobody told the view of these two: one has the name, one has not.
    streams.Add("t7 I started over\n", "north");
    streams.Add("t8 I a stranger\n", "west");
    FillUp(streams.session, view);

    CHECK(before == Rows{"0:t1 I a", "2:t3 I again", "0:t5 I e"});
    CHECK(RowsOf(view) == Rows{"0:t1 I a", "2:t3 I again", "0:t5 I e", "3:t7 I started over"});
    CHECK(RowsOf(view) == Filtered(streams.session, OnlyNamed({"north"})));
}

TEST_CASE("only the streams of no name is no stream, now and later") {
    Streams streams;
    streams.Add("t1 I a\n", "north");
    View view(streams.session, OnlyNamed({}));
    FillUp(streams.session, view);
    const Rows before = RowsOf(view);

    streams.Add("t2 I late\n", "south");
    FillUp(streams.session, view);

    CHECK(before.empty());
    CHECK(RowsOf(view).empty());
    CHECK(view.State().caught_up);
}

TEST_CASE("the streams of the names given are left out, and one added later by its name") {
    Streams streams;
    streams.Add("t1 I a\n", "north");
    streams.Add("t2 I x\n", "south");
    View view(streams.session, NotNamed({"south"}));
    FillUp(streams.session, view);

    streams.Add("t7 I started over\n", "south");
    streams.Add("t8 I a stranger\n", "west");
    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I a", "3:t8 I a stranger"});
}

TEST_CASE("a stream is shown when its number and its name both let it") {
    Streams streams;
    streams.Add("t1 I a\n", "north");
    streams.Add("t2 I b\n", "north");
    streams.Add("t3 I c\n", "south");
    Filter filter = OnlyNamed({"north"});
    filter.streams_left_out = {0};
    View view(streams.session, filter);
    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"1:t2 I b"});
}

TEST_CASE("a line is found among a view's rows: its row, or the first row after where it would be") {
    Streams streams;
    const StreamId first = streams.Add("t1 I a\n under a\nt3 E c\nt5 I e\n");
    const StreamId second = streams.Add("t2 E x\nt4 I y\nt6 E z\n");
    View view(streams.session, OnlyLevels({Level::kError}));
    FillUp(streams.session, view);
    const std::uint64_t generation = view.State().generation;
    REQUIRE(RowsOf(view) == Rows{"1:t2 E x", "0:t3 E c", "1:t6 E z"});

    const auto where = [&](StreamId stream, std::uint64_t line) { return view.RowOf(generation, LineOfStream{stream, line}); };

    // In the view: the row it is.
    REQUIRE(where(second, 0));
    CHECK(where(second, 0)->row == 0);
    CHECK(where(second, 0)->is_in_view);
    CHECK(where(first, 2)->row == 1);
    CHECK(where(first, 2)->is_in_view);
    CHECK(where(second, 2)->row == 2);

    // Left out: the first row after where it would be, and the end when
    // nothing comes after.
    REQUIRE(where(first, 0));
    CHECK(where(first, 0)->row == 0);
    CHECK_FALSE(where(first, 0)->is_in_view);
    CHECK(where(first, 1)->row == 0);
    CHECK(where(second, 1)->row == 2);
    CHECK_FALSE(where(second, 1)->is_in_view);
    CHECK(where(first, 3)->row == 2);
    CHECK_FALSE(where(first, 3)->is_in_view);

    // A line that is no row, a stream that is none, a generation that is gone.
    CHECK_FALSE(where(first, 4));
    CHECK_FALSE(where(7, 0));
    CHECK_FALSE(view.RowOf(generation + 1, LineOfStream{second, 0}));
}

TEST_CASE("a line a view has not looked as far as is not found yet, and is when it has") {
    Streams streams;
    std::string text;
    for (int line = 0; line < 400; ++line) text += "t1 I line\n";
    const StreamId stream = streams.Add(text);
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    View view(streams.session, Filter{});

    // A little of it looked at.
    view.Advance(20);
    const std::uint64_t generation = view.State().generation;
    const std::uint64_t looked_at = view.State().end_row;
    REQUIRE(looked_at > 0);
    REQUIRE(looked_at < 399);

    CHECK(view.RowOf(generation, LineOfStream{stream, 0}));
    CHECK_FALSE(view.RowOf(generation, LineOfStream{stream, 399}));

    FillUp(streams.session, view);

    REQUIRE(view.RowOf(generation, LineOfStream{stream, 399}));
    CHECK(view.RowOf(generation, LineOfStream{stream, 399})->row == 399);
}

TEST_CASE("a line is found in the session's own view when it is a row") {
    Streams streams;
    const StreamId first = streams.Add("t1 I a\nt3 I c\n");
    const StreamId second = streams.Add("t2 I x\n");
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    const std::uint64_t generation = streams.session.State().generation;

    REQUIRE(streams.session.RowOf(generation, LineOfStream{first, 1}));
    CHECK(streams.session.RowOf(generation, LineOfStream{first, 1})->row == 2);
    CHECK(streams.session.RowOf(generation, LineOfStream{second, 0})->is_in_view);
    CHECK_FALSE(streams.session.RowOf(generation, LineOfStream{first, 2}));
    CHECK_FALSE(streams.session.RowOf(generation + 1, LineOfStream{first, 0}));
}

TEST_CASE("finding a line costs a view no memory") {
    Streams streams;
    std::string text;
    for (int line = 0; line < 5000; ++line) text += line % 3 == 0 ? "t1 E line\n" : "t1 I line\n";
    const StreamId stream = streams.Add(text);
    View view(streams.session, OnlyLevels({Level::kError}));
    FillUp(streams.session, view);
    const std::size_t before = view.MemoryBytes();

    for (std::uint64_t line = 0; line < 5000; ++line) {
        const std::optional<RowOfLine> where = view.RowOf(view.State().generation, LineOfStream{stream, line});
        REQUIRE(where);
        REQUIRE(where->is_in_view == (line % 3 == 0));
        // Every third line is a row: the rows before a line are the thirds before it.
        REQUIRE(where->row == (line + 2) / 3);
    }

    CHECK(view.MemoryBytes() == before);
}

TEST_CASE("every word must be in the record, in any of its lines and in any order") {
    Streams streams;
    streams.Add(
        "t1 I camera timeout\n"
        "t2 I timeout\n  on the camera\n"
        "t3 I camera\n"
        "t4 I neither\n");
    View view(streams.session, WithWords({"timeout", "camera"}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I camera timeout", "0:t2 I timeout", "0:  on the camera"});
}

TEST_CASE("a word matches ASCII letters in either case, and other characters as written") {
    Streams streams;
    streams.Add("t1 I Timeout\nt2 I d\xC3\xA9lai\nt3 I D\xC3\x89LAI\n");
    View ascii(streams.session, WithWords({"TIMEout"}));
    View accented(streams.session, WithWords({"d\xC3\xA9lai"}));

    FillUp(streams.session, ascii);
    FillUp(streams.session, accented);

    CHECK(RowsOf(ascii) == Rows{"0:t1 I Timeout"});
    // The capital E with an accent is another character, and is not folded.
    CHECK(RowsOf(accented) == Rows{"0:t2 I d\xC3\xA9lai"});
}

TEST_CASE("a word is looked for in the text a row shows, not in the escapes that coloured it") {
    Streams streams;
    streams.Add("t1 I \x1b[31mtime\x1b[0mout\nt2 I plain [31m here\n");
    View word(streams.session, WithWords({"timeout"}));
    View colour_code(streams.session, WithWords({"[31m"}));

    FillUp(streams.session, word);
    FillUp(streams.session, colour_code);

    CHECK(RowsOf(word) == Rows{"0:t1 I timeout"});
    CHECK(RowsOf(colour_code) == Rows{"0:t2 I plain [31m here"});
}

TEST_CASE("a word is a plain run of characters and no pattern") {
    Streams streams;
    streams.Add("t1 I a.c\nt2 I abc\n");
    View view(streams.session, WithWords({"a.c"}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I a.c"});
}

TEST_CASE("no words, and an empty word, let every record through") {
    Streams streams;
    streams.Add("t1 I a\nt2 I b\n");
    View none(streams.session, WithWords({}));
    View empty(streams.session, WithWords({""}));

    FillUp(streams.session, none);
    FillUp(streams.session, empty);

    CHECK(RowsOf(none).size() == 2);
    CHECK(RowsOf(empty).size() == 2);
}

TEST_CASE("a word is found in a record's line that comes after a line that was cut") {
    // The second line is longer than a line may be and is cut in pieces. The
    // lines of a record are read in one go up to such a line, a piece at a
    // time through it, and in one go again after it.
    StreamOptions options;
    options.format = std::make_shared<LeveledFormat>();
    options.max_line_bytes = 40;
    Session session;
    session.AddStream(
        "stream",
        std::make_unique<MemorySource>(
            "t1 I first line\n"
            "  " + std::string(100, 'x') + " middle " + std::string(30, 'y') + "\n"
            "  the needle is down here\n"
            "t2 I another record\n"),
        options);
    View after_the_cut(session, WithWords({"needle"}));
    View in_a_piece(session, WithWords({"middle"}));

    FillUp(session, after_the_cut);
    FillUp(session, in_a_piece);

    // Six rows: the first line, four pieces of the long one, the last line.
    CHECK(after_the_cut.State().end_row == 6);
    CHECK(in_a_piece.State().end_row == 6);
}

TEST_CASE("a word is found at the end of a record longer than is read at a time") {
    // Fifty lines of thirty thousand bytes: a megabyte and a half of record.
    std::string record = "t1 I a very long record\n";
    for (int line = 0; line < 50; ++line) record += "  " + std::string(30'000, 'x') + "\n";
    record += "  needle\nt2 I next\n";
    Streams streams;
    streams.Add(record);
    View view(streams.session, WithWords({"needle"}));

    FillUp(streams.session, view);

    CHECK(view.State().end_row == 52);
}

TEST_CASE("a record that does not pass yet waits for its lines, and goes in whole when one makes it pass") {
    Streams streams;
    streams.Add("t1 I first line\n");
    View view(streams.session, WithWords({"needle"}));
    FillUp(streams.session, view);
    const Rows before = RowsOf(view);

    streams.sources[0]->Append("  with a needle in it\n");
    FillUp(streams.session, view);

    CHECK(before.empty());
    CHECK(RowsOf(view) == Rows{"0:t1 I first line", "0:  with a needle in it"});
}

TEST_CASE("a record that passed takes the lines that come later") {
    Streams streams;
    streams.Add("t1 I a needle\n");
    View view(streams.session, WithWords({"needle"}));
    FillUp(streams.session, view);

    streams.sources[0]->Append("  more of it\n  and more\n");
    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I a needle", "0:  more of it", "0:  and more"});
}

TEST_CASE("a record that never passes is left out once another follows it") {
    Streams streams;
    streams.Add("t1 I hay\n");
    View view(streams.session, WithWords({"needle"}));
    FillUp(streams.session, view);
    const ViewState while_it_waits = view.State();

    streams.sources[0]->Append("t2 I a needle\n");
    FillUp(streams.session, view);

    // While it waits there is nothing more to do, and the view says so.
    CHECK(while_it_waits.end_row == 0);
    CHECK(while_it_waits.caught_up);
    CHECK(RowsOf(view) == Rows{"0:t2 I a needle"});
}

TEST_CASE("lines placed apart from their record are filtered as a group of their own") {
    Streams streams;
    streams.Add("t1 I first line\n");
    streams.Add("");
    View view(streams.session, WithWords({"needle"}));
    FillUp(streams.session, view);
    streams.sources[1]->Append("t2 I another stream\n");
    FillUp(streams.session, view);

    // The rest of the first record is read after the other stream's row.
    streams.sources[0]->Append("  with a needle in it\n");
    FillUp(streams.session, view);

    // The late line passes by itself and does not bring back the line above.
    CHECK(RowsOf(view) == Rows{"0:  with a needle in it"});
}

// A matcher that writes down what it is asked, and passes a record at the
// line that holds "pass".
struct Asked {
    std::vector<std::string> calls;
};

class WritingMatcher final : public taildex::Matcher {
 public:
    explicit WritingMatcher(Asked& asked) : asked_(asked) {}

    void Begin() override { asked_.calls.emplace_back("begin"); }
    bool Take(std::string_view line) override {
        asked_.calls.emplace_back(line);
        return line.find("pass") != std::string_view::npos;
    }
    bool PassesAtItsEnd() override {
        asked_.calls.emplace_back("end");
        return false;
    }

 private:
    Asked& asked_;
};

Filter WithMatcher(std::string name, std::string argument) {
    Filter filter;
    filter.matcher = std::move(name);
    filter.matcher_argument = std::move(argument);
    return filter;
}

TEST_CASE("a matcher that passes a record at one of its lines lets the whole record through") {
    Streams streams;
    streams.Add("t1 I one\n  wanted here\n  and more\nt2 I two\nt3 E wanted\n");
    View view(streams.session, WithMatcher("has", "wanted"));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I one", "0:  wanted here", "0:  and more", "0:t3 E wanted"});
    CHECK_FALSE(view.Problem().has_value());
}

TEST_CASE("a matcher is one more condition: level, stream, words and it must all hold") {
    Streams streams;
    streams.Add("t1 I wanted alpha\nt2 E wanted alpha\nt3 E wanted beta\nt4 E other alpha\n");
    Filter filter = WithMatcher("has", "wanted");
    filter.levels = taildex::LevelsFrom(Level::kError);
    filter.words = {"alpha"};
    View view(streams.session, filter);

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t2 E wanted alpha"});
}

TEST_CASE("a matcher is asked a record at a time, a line at a time, and no more once it has passed") {
    Streams streams;
    Asked asked;
    streams.session.AddMatcher("writing", [&asked](std::string_view) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<WritingMatcher>(asked);
        return made;
    });
    streams.Add("t1 I a\n  under a\nt2 I pass\n  under pass\nt3 I c\n");
    View view(streams.session, WithMatcher("writing", ""));

    FillUp(streams.session, view);

    // The last record may still grow, so it is not asked how it ends.
    CHECK(asked.calls == std::vector<std::string>{"begin", "t1 I a", "  under a", "end", "begin", "t2 I pass", "begin", "t3 I c"});
    CHECK(RowsOf(view) == Rows{"0:t2 I pass", "0:  under pass"});
}

TEST_CASE("a matcher that has passed is shown no more of a record that is still read for its words") {
    Streams streams;
    Asked asked;
    streams.session.AddMatcher("writing", [&asked](std::string_view) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<WritingMatcher>(asked);
        return made;
    });
    streams.Add("t1 I pass\n  under\n  the word\nt2 I next\n");
    Filter filter = WithMatcher("writing", "");
    filter.words = {"word"};
    View view(streams.session, filter);

    FillUp(streams.session, view);

    CHECK(asked.calls == std::vector<std::string>{"begin", "t1 I pass", "begin", "t2 I next"});
    CHECK(RowsOf(view) == Rows{"0:t1 I pass", "0:  under", "0:  the word"});
}

TEST_CASE("a matcher is shown a line as a row shows it, without the escapes that coloured it") {
    Streams streams;
    Asked asked;
    streams.session.AddMatcher("writing", [&asked](std::string_view) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<WritingMatcher>(asked);
        return made;
    });
    streams.Add("t1 I \x1b[31mred\x1b[0m and \xff\nt2 I next\n");
    View view(streams.session, WithMatcher("writing", ""));

    FillUp(streams.session, view);

    REQUIRE(asked.calls.size() >= 2);
    CHECK(asked.calls[1] == "t1 I red and \xEF\xBF\xBD");
}

TEST_CASE("a record that waits for more of itself is shown each of its lines once, however the view is driven") {
    Streams streams;
    Asked asked;
    streams.session.AddMatcher("writing", [&asked](std::string_view) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<WritingMatcher>(asked);
        return made;
    });
    const StreamId stream = streams.Add("t1 I begins\n");
    View view(streams.session, WithMatcher("writing", ""));
    FillUp(streams.session, view);

    for (const char* line : {"  one\n", "  two\n", "  pass\n", "  after\n"}) {
        streams.sources[stream]->Append(line);
        streams.session.Poll(kNoBudget);
        view.Advance(1);
        view.Advance(kNoBudget);
        view.Advance(kNoBudget);
    }

    CHECK(asked.calls == std::vector<std::string>{"begin", "t1 I begins", "  one", "  two", "  pass"});
    CHECK(RowsOf(view) == Rows{"0:t1 I begins", "0:  one", "0:  two", "0:  pass", "0:  after"});
}

TEST_CASE("a matcher that decides at the end of a record shows it once another record follows") {
    Streams streams;
    const StreamId stream = streams.Add("t1 I one\n  under\nt2 I two\n  under\n");
    View view(streams.session, WithMatcher("lines", "2"));
    FillUp(streams.session, view);
    const Rows while_the_second_may_grow = RowsOf(view);

    streams.sources[stream]->Append("t3 I three\n");
    FillUp(streams.session, view);
    const Rows once_it_has_ended = RowsOf(view);
    streams.sources[stream]->Append("  under\n  and under\nt4 I four\n");
    FillUp(streams.session, view);

    CHECK(while_the_second_may_grow == Rows{"0:t1 I one", "0:  under"});
    CHECK(once_it_has_ended == Rows{"0:t1 I one", "0:  under", "0:t2 I two", "0:  under"});
    CHECK(RowsOf(view) == once_it_has_ended);
}

TEST_CASE("a matcher whose maker says what a record must hold is not shown the records that lack it") {
    Streams streams;
    Asked asked;
    streams.session.AddMatcher("writes", [&asked](std::string_view) {
        taildex::MatcherMade made;
        made.matcher = std::make_unique<WritingMatcher>(asked);
        made.required_text = {"pass"};
        return made;
    });
    std::string text;
    for (int record = 0; record < 3'000; ++record) {
        text += record == 1'500 ? "t1 I this one may PASS\n  and has a line under it\n" : "t1 I nothing here\n  and nothing under it\n";
    }
    streams.Add(text + "t2 I the last, which may grow\n");
    View view(streams.session, WithMatcher("writes", ""));

    FillUp(streams.session, view);

    // Held to its maker's word whatever the case; the matcher itself wants
    // "pass" as written, and does not find it. Of three thousand records it
    // is shown the one that holds the text, and the last, which may yet come
    // to hold it.
    CHECK(RowsOf(view).empty());
    CHECK(asked.calls == std::vector<std::string>{"begin", "t1 I this one may PASS", "  and has a line under it", "end",
                                                  "begin", "t2 I the last, which may grow"});
}

TEST_CASE("text a record must hold is one more condition beside what the matcher says of the record") {
    Streams streams;
    streams.Add("t1 I wanted here\nt1 I WANTED too\n  under it\nt1 I nothing\nt1 E wanted, an error\nt2 I end\n");
    View every_record(streams.session, WithMatcher("needs", "wanted"));
    View as_written(streams.session, WithMatcher("holds", "wanted"));
    Filter with_more = WithMatcher("needs", "wanted");
    with_more.words = {"under"};
    View with_a_word(streams.session, with_more);

    FillUp(streams.session, every_record);
    FillUp(streams.session, as_written);
    FillUp(streams.session, with_a_word);

    CHECK(RowsOf(every_record) == Rows{"0:t1 I wanted here", "0:t1 I WANTED too", "0:  under it", "0:t1 E wanted, an error"});
    CHECK(RowsOf(as_written) == Rows{"0:t1 I wanted here", "0:t1 E wanted, an error"});
    CHECK(RowsOf(with_a_word) == Rows{"0:t1 I WANTED too", "0:  under it"});
}

TEST_CASE("of several texts a record must hold, it must hold each") {
    Streams streams;
    streams.session.AddMatcher("both", [](std::string_view) {
        taildex::MatcherMade made = taildex::testing::MakeNeedsMatcher("first");
        made.required_text.emplace_back("second");
        return made;
    });
    streams.Add("t1 I first only\nt1 I second only\nt1 I second\n  and first under it\nt1 I neither\nt2 I end\n");
    View view(streams.session, WithMatcher("both", ""));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I second", "0:  and first under it"});
}

TEST_CASE("text a record must hold is looked for in what a row shows, as a word is") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 300; ++record) text += "t1 I \x1b[2mnothing\x1b[0m here\n";
    streams.Add(text + "t1 I wan\x1b[1mted\x1b[0m here\nt1 I be\xffta\nt2 I end\n");
    View coloured(streams.session, WithMatcher("needs", "wanted"));
    View not_text(streams.session, WithMatcher("needs", "e\xEF\xBF\xBDt"));

    FillUp(streams.session, coloured);
    FillUp(streams.session, not_text);

    CHECK(RowsOf(coloured) == Rows{"0:t1 I wanted here"});
    CHECK(RowsOf(not_text) == Rows{"0:t1 I be\xEF\xBF\xBDta"});
}

TEST_CASE("a matcher that decides at the end of a record is asked only of records that hold what it must") {
    Streams streams;
    streams.session.AddMatcher("two lines with", [](std::string_view argument) {
        taildex::MatcherMade made = taildex::testing::MakeLinesMatcher("2");
        made.required_text.emplace_back(argument);
        return made;
    });
    std::string text;
    for (int record = 0; record < 500; ++record) text += "t1 I nothing here\n  and nothing under it\n";
    streams.Add(text + "t1 I wanted\n  in two lines\nt1 I wanted in one\nt1 I wanted\n  in\n  three\nt2 I end\n");
    View view(streams.session, WithMatcher("two lines with", "wanted"));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I wanted", "0:  in two lines"});
}

TEST_CASE("a maker that says a record must hold nothing, or the empty text, leaves the matcher to say") {
    Streams streams;
    streams.session.AddMatcher("empty", [](std::string_view argument) {
        taildex::MatcherMade made = taildex::testing::MakeHasMatcher(argument);
        made.required_text = {""};
        return made;
    });
    streams.Add("t1 I alpha\nt1 I beta\nt2 I end\n");
    View view(streams.session, WithMatcher("empty", "beta"));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I beta"});
}

TEST_CASE("a filter that names a matcher nobody gave shows nothing, and says why") {
    Streams streams;
    streams.Add("t1 I one\n");
    const Filter filter = WithMatcher("nobody gave this", "x");
    View view(streams.session, filter);

    FillUp(streams.session, view);

    CHECK(RowsOf(view).empty());
    REQUIRE(view.Problem().has_value());
    CHECK(view.Problem()->fault == taildex::FilterFault::kUnknownMatcher);
    REQUIRE(streams.session.ProblemWith(filter).has_value());
    CHECK(streams.session.ProblemWith(filter)->fault == taildex::FilterFault::kUnknownMatcher);
    CHECK_FALSE(streams.session.ProblemWith(Filter{}).has_value());
}

TEST_CASE("an argument a matcher does not take shows nothing, and says what the matcher said") {
    Streams streams;
    streams.Add("t1 I one\n");
    View view(streams.session, WithMatcher("lines", "many"));

    FillUp(streams.session, view);
    const std::optional<taildex::FilterProblem> problem = view.Problem();
    view.SetFilter(WithMatcher("lines", "1"));

    CHECK(RowsOf(view).empty());
    REQUIRE(problem.has_value());
    CHECK(problem->fault == taildex::FilterFault::kBadMatcherArgument);
    CHECK(problem->detail == "not a number of lines");
    CHECK_FALSE(view.Problem().has_value());
}

TEST_CASE("a matcher that throws has failed: the view empties in another generation, and says what was thrown") {
    Streams streams;
    const StreamId stream = streams.Add("t1 I one\nt2 I two\nt3 I boom\nt4 I four\n");
    View view(streams.session, WithMatcher("throws", "boom"));
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    const ViewState before = view.Advance(2);
    const Rows rows_before = RowsOf(view);

    const ViewState after = view.Advance(kNoBudget);
    streams.sources[stream]->Append("t5 I five\n");
    FillUp(streams.session, view);

    CHECK(rows_before == Rows{"0:t1 I one"});
    CHECK(after.generation > before.generation);
    CHECK(RowsOf(view).empty());
    REQUIRE(view.Problem().has_value());
    CHECK(view.Problem()->fault == taildex::FilterFault::kMatcherFailed);
    CHECK(view.Problem()->detail == "thrown at boom");
}

TEST_CASE("a view whose matcher failed is filled again when its filter is set again") {
    Streams streams;
    streams.Add("t1 I one\nt2 I boom\nt3 I end\n");
    View view(streams.session, WithMatcher("throws", "boom"));
    FillUp(streams.session, view);

    view.SetFilter(WithMatcher("throws", "nothing says this"));
    FillUp(streams.session, view);

    CHECK_FALSE(view.Problem().has_value());
    CHECK(RowsOf(view) == Rows{"0:t1 I one", "0:t2 I boom", "0:t3 I end"});
}

TEST_CASE("a maker that throws, or hands out nothing, has refused its argument") {
    Streams streams;
    streams.session.AddMatcher("thrower", [](std::string_view) -> taildex::MatcherMade { throw std::runtime_error("no good"); });
    streams.session.AddMatcher("nothing", [](std::string_view) { return taildex::MatcherMade{}; });

    const std::optional<taildex::FilterProblem> thrown = streams.session.ProblemWith(WithMatcher("thrower", "x"));
    const std::optional<taildex::FilterProblem> nothing = streams.session.ProblemWith(WithMatcher("nothing", "x"));

    REQUIRE(thrown.has_value());
    CHECK(thrown->fault == taildex::FilterFault::kBadMatcherArgument);
    CHECK(thrown->detail == "no good");
    REQUIRE(nothing.has_value());
    CHECK(nothing->fault == taildex::FilterFault::kBadMatcherArgument);
}

TEST_CASE("an empty maker takes a matcher's name away, and one under the empty name is never asked") {
    Streams streams;
    streams.Add("t1 I one\n");
    streams.session.AddMatcher("has", nullptr);
    streams.session.AddMatcher("", taildex::testing::MakeHasMatcher);
    View no_matcher(streams.session, WithMatcher("", "never asked"));

    FillUp(streams.session, no_matcher);
    const std::optional<taildex::FilterProblem> taken_away = streams.session.ProblemWith(WithMatcher("has", "one"));

    REQUIRE(taken_away.has_value());
    CHECK(taken_away->fault == taildex::FilterFault::kUnknownMatcher);
    CHECK(RowsOf(no_matcher) == Rows{"0:t1 I one"});
}

TEST_CASE("a matcher given again under a name is the one views made afterwards use") {
    Streams streams;
    streams.Add("t1 I alpha\nt2 I beta\nt3 I end\n");
    View before(streams.session, WithMatcher("has", "alpha"));
    streams.session.AddMatcher("has", [](std::string_view) { return taildex::testing::MakeHasMatcher("beta"); });
    View after(streams.session, WithMatcher("has", "alpha"));

    FillUp(streams.session, before);
    FillUp(streams.session, after);

    CHECK(RowsOf(before) == Rows{"0:t1 I alpha"});
    CHECK(RowsOf(after) == Rows{"0:t2 I beta"});
}

TEST_CASE("records that lack a word are left out a stretch at a time, and the ones between that hold it are not") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 3'000; ++record) {
        text += record % 700 == 5 ? "t1 I the WANTED one\n  under it\n" : "t1 I nothing here\n  and nothing under it\n";
    }
    streams.Add(text + "t2 I the last, which may grow\n");
    View view(streams.session, WithWords({"wanted"}));

    FillUp(streams.session, view);

    Rows expected;
    for (int found = 0; found < 5; ++found) {
        expected.emplace_back("0:t1 I the WANTED one");
        expected.emplace_back("0:  under it");
    }
    CHECK(RowsOf(view) == expected);
}

TEST_CASE("a word that an escape sequence stands in the middle of is still found among records that lack it") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 200; ++record) text += record == 150 ? "t1 I wan\x1b[31mted\x1b[0m\n" : "t1 I nothing here\n";
    streams.Add(text + "t2 I end\n");
    View view(streams.session, WithWords({"wanted"}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I wanted"});
}

TEST_CASE("a word that holds the character put where bytes were not text is found where that character is shown") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 200; ++record) text += record == 150 ? "t1 I bro\xffken\n" : "t1 I nothing here\n";
    streams.Add(text + "t2 I end\n");
    View view(streams.session, WithWords({"bro\xEF\xBF\xBDken"}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I bro\xEF\xBF\xBDken"});
}

TEST_CASE("a word that is a part of the character put where bytes were not text is found the same, however much is taken at a time") {
    std::string text;
    for (int record = 0; record < 200; ++record) text += record == 150 ? "t1 I bro\xffken\n" : "t1 I nothing here\n";
    Streams a_little;
    a_little.Add(text + "t2 I end\n");
    Streams a_lot;
    a_lot.Add(text + "t2 I end\n");
    View little_at_a_time(a_little.session, WithWords({"\xBD"}));
    View much_at_a_time(a_lot.session, WithWords({"\xBD"}));
    while (!a_little.session.Poll(kNoBudget).caught_up) {
    }

    while (!little_at_a_time.Advance(7).caught_up) {
    }
    FillUp(a_lot.session, much_at_a_time);

    CHECK(RowsOf(little_at_a_time) == Rows{"0:t1 I bro\xEF\xBF\xBDken"});
    CHECK(RowsOf(much_at_a_time) == RowsOf(little_at_a_time));
}

TEST_CASE("of several words, records are left out up to where the rarest is, and all must still be in one record") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 600; ++record) {
        if (record == 100) text += "t1 I rare alone\n";
        if (record == 300) text += "t1 I common and rare\n  together\n";
        if (record == 500) text += "t1 I rare here\n";
        if (record == 501) text += "t1 I common there\n";
        text += "t1 I common filler\n";
    }
    streams.Add(text + "t2 I end\n");
    View view(streams.session, WithWords({"common", "rare"}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I common and rare", "0:  together"});
}

TEST_CASE("lines that come later to a record that passed go with it, though they and what follows lack the word") {
    Streams streams;
    const StreamId stream = streams.Add("t1 I filler\nt1 I the wanted one\n");
    View view(streams.session, WithWords({"wanted"}));
    FillUp(streams.session, view);

    std::string more = "  under it\n  and more under it\n";
    for (int record = 0; record < 50; ++record) more += "t1 I nothing here\n";
    streams.sources[stream]->Append(more);
    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I the wanted one", "0:  under it", "0:  and more under it"});
}

TEST_CASE("a record that waited for a word is left out with the ones after it once it has ended without it") {
    Streams streams;
    const StreamId stream = streams.Add("t1 I filler\nt1 I waits for the word\n");
    View view(streams.session, WithWords({"wanted"}));
    FillUp(streams.session, view);

    std::string more = "  still not here\n";
    for (int record = 0; record < 50; ++record) more += "t1 I nothing here\n";
    streams.sources[stream]->Append(more + "t1 I wanted at last\nt2 I end\n");
    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I wanted at last"});
}

TEST_CASE("a view whose last stretch ended on a record that holds the word does not keep its bytes") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 6'000; ++record) text += "t1 I nothing here, in a line long enough to add up\n";
    streams.Add(text + "t1 I the wanted one\nt2 I the last, which may grow\n");
    View view(streams.session, WithWords({"wanted"}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I the wanted one"});
    CHECK(view.MemoryBytes() < 64 * 1024);
}

TEST_CASE("bytes looked through for a word are paid for, so a budget is not a whole log") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 8'000; ++record) text += "t1 I nothing here, in a line long enough to add up\n";
    streams.Add(text + "t2 I end\n");
    View view(streams.session, WithWords({"wanted"}));
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }

    // Four hundred thousand bytes, a hundred thousand at a time.
    int calls = 0;
    while (!view.HasLookedAtAll() && calls < 100) {
        view.Advance(100'000);
        ++calls;
    }

    CHECK(calls >= 4);
    CHECK(calls <= 6);
}

TEST_CASE("a view that has looked at everything does not keep the bytes it looked through") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 20'000; ++record) text += "t1 I nothing here, in a line long enough to add up\n";
    streams.Add(text + "t2 I end\n");
    View view(streams.session, WithWords({"wanted"}));
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }

    view.Advance(200'000);
    const std::size_t held_between_calls = view.MemoryBytes();
    FillUp(streams.session, view);

    CHECK(held_between_calls < 64 * 1024);
    CHECK(view.MemoryBytes() < 64 * 1024);
}

// Two streams written to in turn, a record of each at a time, so that their
// rows alternate; `record_of(stream, n)` is the n-th record of a stream.
template <typename RecordOf>
void WriteInTurn(Streams& streams, int records_each, const RecordOf& record_of) {
    streams.Add("");
    streams.Add("");
    for (int record = 0; record < records_each; ++record) {
        for (StreamId stream = 0; stream < 2; ++stream) {
            streams.sources[stream]->Append(record_of(stream, record));
            while (!streams.session.Poll(kNoBudget).caught_up) {
            }
        }
    }
}

TEST_CASE("records of streams that alternate are left out a stretch of each stream at a time") {
    Streams streams;
    WriteInTurn(streams, 2'000, [](StreamId stream, int record) -> std::string {
        if (stream == 1 && record % 600 == 7) return "t1 I the WANTED one\n  under it\n";
        if (stream == 0 && record == 1'000) return "t1 I nothing here\n  but wanted under it\n";

        return "t1 I nothing here\n  and nothing under it\n";
    });
    View everything(streams.session, Filter{});
    View view(streams.session, WithWords({"wanted"}));

    FillUp(streams.session, everything);
    FillUp(streams.session, view);

    const Rows all = RowsOf(everything);
    REQUIRE(all.size() == 8'000);
    CHECK(all[1] == "0:  and nothing under it");
    CHECK(all[2] == "1:t1 I nothing here");
    CHECK(all[4] == "0:t1 I nothing here");
    const Rows expected = {
        "1:t1 I the WANTED one", "1:  under it",
        "1:t1 I the WANTED one", "1:  under it",
        "0:t1 I nothing here",   "0:  but wanted under it",
        "1:t1 I the WANTED one", "1:  under it",
        "1:t1 I the WANTED one", "1:  under it",
    };
    CHECK(RowsOf(view) == expected);
}

TEST_CASE("of streams that alternate, the one with escape sequences in it is gone through a record at a time") {
    Streams streams;
    WriteInTurn(streams, 300, [](StreamId stream, int record) -> std::string {
        if (stream == 0) return record % 100 == 3 ? "t1 I wan\x1b[1mted\x1b[0m here\n" : "t1 I \x1b[2mnothing\x1b[0m here\n";

        return record == 150 ? "t1 I wanted too\n" : "t1 I nothing here\n";
    });
    View view(streams.session, WithWords({"wanted"}));

    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I wanted here", "0:t1 I wanted here", "1:t1 I wanted too", "0:t1 I wanted here"});
}

TEST_CASE("bytes of streams that alternate are paid for once, and what a call may read of each is the most kept of it") {
    Streams streams;
    WriteInTurn(streams, 8'000, [](StreamId, int) -> std::string {
        return "t1 I nothing here, in a line long enough to add up\n";
    });
    View view(streams.session, WithWords({"wanted"}));

    // Eight hundred thousand bytes, a hundred thousand at a time.
    int calls = 0;
    std::size_t most_held = 0;
    while (!view.HasLookedAtAll() && calls < 100) {
        view.Advance(100'000);
        most_held = std::max(most_held, view.MemoryBytes());
        ++calls;
    }

    CHECK(calls >= 8);
    CHECK(calls <= 11);
    CHECK(most_held < 2 * 100'000 + 64 * 1024);
    CHECK(view.MemoryBytes() < 64 * 1024);
}

TEST_CASE("a view of several streams keeps a share of a megabyte of each between calls, not one of each") {
    // A little of each stream at one time and megabytes at the next: what is
    // read of a stream runs from the one into the other, and is kept while
    // the view is in the other streams.
    Streams streams;
    const auto at_time = [](char time, int records) {
        std::string text;
        for (int record = 0; record < records; ++record) {
            text += std::string("t") + time + " I nothing here, in a line long enough to add up\n";
        }
        return text;
    };
    for (int stream = 0; stream < 4; ++stream) streams.Add(at_time('1', 1'000) + at_time('2', 50'000) + "t3 I end\n");
    View view(streams.session, WithWords({"wanted"}));
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }

    std::size_t most_held = 0;
    while (!view.HasLookedAtAll()) {
        view.Advance(3'000'000);
        most_held = std::max(most_held, view.MemoryBytes());
    }

    // A megabyte, a half, a third and a quarter at the most, and not four.
    CHECK(RowsOf(view).empty());
    CHECK(most_held > 1024 * 1024);
    CHECK(most_held < 2300 * 1024);
}

TEST_CASE("a view is what its filter lets through of the session, however both are driven") {
    std::mt19937_64 random(91);

    for (int round = 0; round < 300; ++round) {
        const std::size_t stream_count = 1 + random() % 3;
        Streams streams;
        for (std::size_t i = 0; i < stream_count; ++i) streams.Add(RandomLeveledText(random, random() % 10));
        Filter filter = RandomFilter(random, stream_count);
        View view(streams.session, filter);

        for (int step = 0; step < 60; ++step) {
            const std::uint64_t what = random() % 10;
            if (what < 3) {
                streams.sources[random() % stream_count]->Append(RandomLeveledText(random, random() % 4));
            } else if (what < 6) {
                streams.session.Poll(random() % 80);
            } else if (what == 6 && random() % 2 == 0) {
                // Another filter altogether, or the one there is with a
                // little changed, which is filled from what that one let
                // through when it lets through no more.
                filter = random() % 3 == 0 ? RandomFilter(random, stream_count) : ChangedALittle(random, filter, stream_count);
                view.SetFilter(filter);
            } else if (what == 7 && random() % 8 == 0) {
                // The session is made to look at once. Between a stream being
                // replaced and the next look, an index is of text that is no
                // longer there, and no view of it can be held to anything.
                streams.sources[random() % stream_count]->Replace(RandomLeveledText(random, random() % 6));
                streams.session.Poll(random() % 80);
            } else {
                // Mostly a little at a time, and now and then enough to take
                // records together.
                view.Advance(random() % 6 == 0 ? random() % 4000 : random() % 60);

                // While it fills, a view is the beginning of what it will be.
                const Rows in_view = RowsOf(view);
                const Rows expected = Filtered(streams.session, filter);
                INFO("round " << round << ", step " << step);
                CAPTURE(in_view, expected);
                REQUIRE(IsPrefix(in_view, expected));
            }
        }

        FillUp(streams.session, view);
        INFO("round " << round);
        REQUIRE(RowsOf(view) == Filtered(streams.session, filter));
    }
}

TEST_CASE("a view fills a budget at a time and can be read while it does") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 500; ++record) text += record % 5 == 0 ? "t1 E wanted\n" : "t1 I other\n";
    streams.Add(text);
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    View view(streams.session, OnlyLevels({Level::kError}));

    const ViewState after_one = view.Advance(100);
    const Rows rows_after_one = RowsOf(view);
    int calls = 1;
    ViewState state = after_one;
    while (!state.caught_up) {
        state = view.Advance(100);
        ++calls;
    }

    // Five hundred rows, a hundred a call.
    CHECK_FALSE(after_one.caught_up);
    CHECK(rows_after_one.size() == 20);
    CHECK(calls == 5);
    CHECK(RowsOf(view).size() == 100);
}

TEST_CASE("a text filter pays for the text it reads, and a level filter reads none") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 200; ++record) text += "t1 I a line of fifty characters to be searched...\n";
    streams.Add(text);
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    View by_level(streams.session, OnlyLevels({Level::kInfo}));
    View by_word(streams.session, WithWords({"searched"}));

    const ViewState level_state = by_level.Advance(200);
    const ViewState word_state = by_word.Advance(200);

    // A budget of 200 is 200 rows looked at by level, and three or four when
    // each row's fifty bytes of text are read as well.
    CHECK(level_state.end_row == 200);
    CHECK(word_state.end_row < 10);
}

TEST_CASE("filling a view takes nothing from reading the streams") {
    Streams streams;
    streams.Add("t1 I a\n");
    View view(streams.session, WithWords({"a"}));
    FillUp(streams.session, view);

    streams.sources[0]->Append("t2 I b\nt3 I a\n");
    const ViewState session_state = streams.session.Poll(kNoBudget);
    const ViewState untouched = view.State();
    view.Advance(kNoBudget);

    CHECK(session_state.end_row == 3);
    CHECK(untouched.end_row == 1);
    CHECK(view.State().end_row == 2);
}

namespace {

// How many calls of `budget` each it takes a view to have looked at all.
int CallsToLookAtAll(View& view, std::size_t budget) {
    int calls = 0;
    while (!view.HasLookedAtAll() && calls < 10'000) {
        view.Advance(budget);
        ++calls;
    }

    return calls;
}

// Eight thousand records, four hundred thousand bytes, of which three hold
// "wanted", one of those "wanted here"; and a last record that may grow.
std::string MostlyNothing() {
    std::string text;
    for (int record = 0; record < 8'000; ++record) {
        if (record == 4'000) {
            text += "t1 E wanted here\n  with a line under it\n";
        } else if (record % 3'000 == 500) {
            text += "t1 I wanted\n";
        } else {
            text += "t1 I nothing here, in a line long enough to add up\n";
        }
    }

    return text + "t2 I end\n";
}

}  // namespace

TEST_CASE("a filter that lets through no more than the one before looks only at what that one let through") {
    Streams streams;
    streams.Add(MostlyNothing());
    View view(streams.session, WithWords({"wanted"}));
    View made_new(streams.session, WithWords({"wanted here"}));
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    REQUIRE(CallsToLookAtAll(view, 10'000) > 30);

    view.SetFilter(WithWords({"wanted here"}));
    const int calls_from_before = CallsToLookAtAll(view, 10'000);
    const int calls_from_nothing = CallsToLookAtAll(made_new, 10'000);

    CHECK(RowsOf(view) == Rows{"0:t1 E wanted here", "0:  with a line under it"});
    CHECK(RowsOf(view) == RowsOf(made_new));
    CHECK(calls_from_before == 1);
    CHECK(calls_from_nothing > 30);
}

TEST_CASE("each way a filter can let through no more is filled from the one before") {
    Streams streams;
    streams.Add(MostlyNothing(), "north");
    streams.Add("t1 I wanted, in another stream\n", "south");
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    const Filter before = WithWords({"wanted"});

    Filter a_name_left_out = before;
    a_name_left_out.stream_names = {"south"};
    Filter only_a_name = before;
    only_a_name.names_are = StreamNames::kOnly;
    only_a_name.stream_names = {"north"};
    Filter fewer_levels = before;
    fewer_levels.levels = taildex::LevelsFrom(Level::kError);
    Filter fewer_streams = before;
    fewer_streams.streams_left_out = {1};
    Filter more_words = before;
    more_words.words.emplace_back("under");
    Filter longer_word = WithWords({"WANTED H"});
    Filter with_a_matcher = before;
    with_a_matcher.matcher = "has";
    with_a_matcher.matcher_argument = "here";
    const Filter same = before;

    for (const Filter& filter :
         {fewer_levels, fewer_streams, a_name_left_out, only_a_name, more_words, longer_word, with_a_matcher, same}) {
        View view(streams.session, before);
        View made_new(streams.session, filter);
        FillUp(streams.session, view);
        FillUp(streams.session, made_new);

        view.SetFilter(filter);

        CHECK(CallsToLookAtAll(view, 10'000) == 1);
        CHECK(RowsOf(view) == RowsOf(made_new));
    }
}

TEST_CASE("a filter with the matcher the one before had, and more beside it, is filled from that one") {
    Streams streams;
    streams.Add(MostlyNothing());
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    const Filter before = WithMatcher("has", "wanted");
    Filter with_a_word = before;
    with_a_word.words = {"here"};
    View view(streams.session, before);
    View made_new(streams.session, with_a_word);
    FillUp(streams.session, view);
    FillUp(streams.session, made_new);

    view.SetFilter(with_a_word);

    CHECK(CallsToLookAtAll(view, 10'000) == 1);
    CHECK(RowsOf(view) == RowsOf(made_new));
}

TEST_CASE("leaving out what a filter before left out is paid for, a little") {
    // Every other record: thirty thousand runs of rows left out.
    Streams streams;
    std::string text;
    for (int record = 0; record < 60'000; ++record) text += record % 2 == 0 ? "t1 I one\n" : "t1 E other\n";
    streams.Add(text + "t2 I end\n");
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    View view(streams.session, OnlyLevels({Level::kInfo}));
    FillUp(streams.session, view);

    view.SetFilter(OnlyLevels({}));
    const int calls = CallsToLookAtAll(view, 1'000);

    // A row for each record that was let through, and one for each run that
    // was not.
    CHECK(RowsOf(view).empty());
    CHECK(calls >= 55);
}

TEST_CASE("bytes looked through where a filter before let much through are not kept where it let little") {
    // Much let through at first, so a megabyte is looked through at a time,
    // and then one record in a thousand to the end.
    Streams streams;
    std::string text;
    for (int record = 0; record < 2'000; ++record) text += "t1 I wanted, in a line long enough to add up\n";
    for (int record = 0; record < 40'000; ++record) {
        text += record % 1'000 == 0 ? "t1 I wanted, in a line long enough to add up\n" : "t1 I nothing, in a line long enough to add up\n";
    }
    streams.Add(text + "t2 I end\n");
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    View view(streams.session, WithWords({"wanted"}));
    FillUp(streams.session, view);

    // The other word is first found where little was let through, so what
    // is looked through at the last of the much reaches past it and is not
    // gone through to its end.
    view.SetFilter(WithWords({"wanted", "nothing"}));
    view.Advance(50'000);
    view.Advance(50'000);
    const std::size_t held_where_much = view.MemoryBytes();
    view.Advance(500);
    const std::size_t held_where_little = view.MemoryBytes();

    REQUIRE(!view.HasLookedAtAll());
    CHECK(held_where_much > 32 * 1024);
    CHECK(held_where_little < 16 * 1024);

    FillUp(streams.session, view);
    CHECK(RowsOf(view).empty());
}

TEST_CASE("a filter that may let through more than the one before is filled from nothing") {
    Streams streams;
    streams.Add(MostlyNothing(), "north");
    streams.Add("t1 I wanted, in another stream\n", "south");
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    Filter before = WithWords({"wanted", "here"});
    before.levels = taildex::LevelsFrom(Level::kInfo);
    before.streams_left_out = {1};
    before.names_are = StreamNames::kOnly;
    before.stream_names = {"north"};
    before.matcher = "has";
    before.matcher_argument = "wanted here";

    Filter another_name = before;
    another_name.stream_names = {"north", "south"};
    // Which names there will be is not known, so leaving some out may show
    // one that showing only some did not.
    Filter names_left_out = before;
    names_left_out.names_are = StreamNames::kLeftOut;
    names_left_out.stream_names = {"south"};

    Filter more_levels = before;
    more_levels.levels = Filter{}.levels;
    Filter more_streams = before;
    more_streams.streams_left_out.clear();
    Filter fewer_words = before;
    fewer_words.words.pop_back();
    Filter shorter_word = before;
    shorter_word.words = {"wante", "here"};
    Filter another_word = before;
    another_word.words = {"wanted", "hear"};
    Filter another_argument = before;
    another_argument.matcher_argument = "wanted";
    Filter no_matcher = before;
    no_matcher.matcher.clear();

    for (const Filter& filter : {more_levels, more_streams, another_name, names_left_out, fewer_words, shorter_word,
                                 another_word, another_argument, no_matcher}) {
        View view(streams.session, before);
        View made_new(streams.session, filter);
        FillUp(streams.session, view);
        FillUp(streams.session, made_new);

        View from_nothing(streams.session, filter);
        const int calls_from_nothing = CallsToLookAtAll(from_nothing, 10'000);
        INFO("words " << filter.words.size() << ", argument " << filter.matcher_argument << ", matcher " << filter.matcher
                      << ", streams left out " << filter.streams_left_out.size() << ", level none " << filter.levels[0]);

        view.SetFilter(filter);

        CHECK(calls_from_nothing > 30);
        CHECK(CallsToLookAtAll(view, 10'000) == calls_from_nothing);
        CHECK(RowsOf(view) == RowsOf(made_new));
    }
}

TEST_CASE("a filter is not filled from one whose matcher was made by a maker that has since been replaced") {
    Streams streams;
    streams.Add("t1 I alpha\nt1 I beta\nt1 I alpha beta\nt2 I end\n");
    Filter filter = WithMatcher("has", "alpha");
    View view(streams.session, filter);
    FillUp(streams.session, view);
    REQUIRE(RowsOf(view) == Rows{"0:t1 I alpha", "0:t1 I alpha beta"});

    // The name now makes a matcher that passes everything.
    streams.session.AddMatcher("has", [](std::string_view) { return taildex::testing::MakeNeedsMatcher(""); });
    view.SetFilter(filter);
    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I alpha", "0:t1 I beta", "0:t1 I alpha beta", "0:t2 I end"});
}

TEST_CASE("a filter set again after its matcher threw is filled from nothing, and its matcher asked of every record") {
    Streams streams;
    bool throws = true;
    streams.session.AddMatcher("throws for a while", [&throws](std::string_view) {
        return throws ? taildex::testing::MakeThrowingMatcher("beta") : taildex::testing::MakeNeedsMatcher("");
    });
    streams.Add("t1 I alpha\nt1 I beta\nt1 I gamma\nt2 I end\n");
    const Filter filter = WithMatcher("throws for a while", "");
    View view(streams.session, filter);

    // It throws at the second record, and the view goes on to the end of
    // the rows with nothing in it.
    FillUp(streams.session, view);
    REQUIRE(view.Problem().has_value());
    REQUIRE(RowsOf(view).empty());

    // Set again while it still throws: it is asked again, and fails again.
    view.SetFilter(filter);
    FillUp(streams.session, view);
    CHECK(view.Problem().has_value());
    CHECK(RowsOf(view).empty());

    // And once it no longer does, with nobody having given another maker.
    throws = false;
    view.SetFilter(filter);
    FillUp(streams.session, view);
    CHECK(!view.Problem().has_value());
    CHECK(RowsOf(view) == Rows{"0:t1 I alpha", "0:t1 I beta", "0:t1 I gamma", "0:t2 I end"});
}

TEST_CASE("a filter is not filled from one whose matcher nobody had given yet") {
    Streams streams;
    streams.Add("t1 I alpha\nt1 I beta\nt2 I end\n");
    const Filter filter = WithMatcher("given later", "");
    View view(streams.session, filter);
    FillUp(streams.session, view);
    REQUIRE(RowsOf(view).empty());
    REQUIRE(view.Problem().has_value());

    streams.session.AddMatcher("given later", [](std::string_view) { return taildex::testing::MakeNeedsMatcher(""); });
    view.SetFilter(filter);
    FillUp(streams.session, view);

    CHECK(RowsOf(view) == Rows{"0:t1 I alpha", "0:t1 I beta", "0:t2 I end"});
}

TEST_CASE("filters set one after the other before any is filled are each filled from the ones before") {
    Streams streams;
    streams.Add(MostlyNothing());
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    View view(streams.session, WithWords({"w"}));
    View made_new(streams.session, WithWords({"wanted here"}));

    // A letter at a time, each before the one before has looked far: the
    // first as far as three quarters of the log, the next not at all, the
    // one after that a little.
    for (int calls = 0; calls < 30; ++calls) view.Advance(10'000);
    view.SetFilter(WithWords({"wa"}));
    view.SetFilter(WithWords({"wanted"}));
    view.Advance(100);
    view.SetFilter(WithWords({"wanted h"}));
    view.Advance(100);
    view.SetFilter(WithWords({"wanted here"}));
    const int calls_from_before = CallsToLookAtAll(view, 10'000);
    const int calls_from_nothing = CallsToLookAtAll(made_new, 10'000);

    // What is left to look through is what none of them had looked at.
    CHECK(RowsOf(view) == RowsOf(made_new));
    CHECK(calls_from_before < calls_from_nothing / 2);
    CHECK(calls_from_before > 1);
}

TEST_CASE("what a filter before left is not kept once the view has looked past it, nor when the session starts over") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 30'000; ++record) text += record % 2 == 0 ? "t1 I one\n" : "t1 E other\n";
    streams.Add(text + "t2 I end\n");
    View view(streams.session, OnlyLevels({Level::kInfo}));
    FillUp(streams.session, view);
    const std::size_t held_by_one = view.MemoryBytes();
    REQUIRE(held_by_one > 10'000);

    Filter narrower = OnlyLevels({Level::kInfo});
    narrower.words = {"one"};
    view.SetFilter(narrower);
    const std::size_t held_with_the_one_before = view.MemoryBytes();
    FillUp(streams.session, view);
    const std::size_t held_at_the_end = view.MemoryBytes();

    view.SetFilter(narrower);
    streams.sources[0]->Replace("t1 I one\nt2 I end\n");
    FillUp(streams.session, view);

    CHECK(held_with_the_one_before > held_by_one * 3 / 4);
    CHECK(held_at_the_end < held_by_one * 3 / 2);
    CHECK(view.MemoryBytes() < 4'096);
    CHECK(RowsOf(view) == Rows{"0:t1 I one"});
}

TEST_CASE("another filter is another generation, filled from the front") {
    Streams streams;
    streams.Add("t1 I a\nt2 E b\n");
    View view(streams.session, OnlyLevels({Level::kInfo}));
    FillUp(streams.session, view);
    const ViewState before = view.State();

    view.SetFilter(OnlyLevels({Level::kError}));
    const ViewState emptied = view.State();
    const RowsRead stale = view.ReadRows(before.generation, 0, kEveryRow);
    FillUp(streams.session, view);

    CHECK(emptied.generation != before.generation);
    CHECK(emptied.end_row == 0);
    CHECK_FALSE(emptied.caught_up);
    CHECK(stale.stale);
    CHECK(stale.rows.empty());
    CHECK(RowsOf(view) == Rows{"0:t2 E b"});
}

TEST_CASE("the session's view and every view on it have generations of their own, through everything") {
    taildex::SessionOptions options;
    options.first_generation = 500;
    Session session(options);
    StreamOptions stream_options;
    stream_options.format = std::make_shared<LeveledFormat>();
    auto owned = std::make_unique<MemorySource>("t1 I a\n");
    MemorySource* const source = owned.get();
    session.AddStream("stream", std::move(owned), stream_options);
    std::set<std::uint64_t> seen;
    seen.insert(session.Poll(kNoBudget).generation);

    View first(session, Filter{});
    View second(session, Filter{});
    seen.insert(first.Advance(kNoBudget).generation);
    seen.insert(second.Advance(kNoBudget).generation);
    first.SetFilter(OnlyLevels({Level::kInfo}));
    seen.insert(first.Advance(kNoBudget).generation);
    source->Replace("t2 E b\n");
    seen.insert(session.Poll(kNoBudget).generation);
    seen.insert(first.Advance(kNoBudget).generation);
    seen.insert(second.Advance(kNoBudget).generation);

    // The session twice, the first view three times, the second twice.
    CHECK(seen.size() == 7);
    CHECK(*seen.begin() == 500);
}

TEST_CASE("a session that takes another's place, views and all, shares no generation with it") {
    std::set<std::uint64_t> of_the_first;
    std::uint64_t first_ended_at = 0;
    {
        Streams streams;
        streams.Add("t1 I a\nt2 E b\n");
        View view(streams.session, Filter{});
        of_the_first.insert(streams.session.Poll(kNoBudget).generation);
        of_the_first.insert(view.Advance(kNoBudget).generation);
        view.SetFilter(OnlyLevels({Level::kError}));
        of_the_first.insert(view.Advance(kNoBudget).generation);
        view.SetFilter(Filter{});
        of_the_first.insert(view.Advance(kNoBudget).generation);
        first_ended_at = streams.session.LastGeneration();
    }

    // Whoever made the first makes the next above where it ended.
    taildex::SessionOptions options;
    options.first_generation = first_ended_at + 1;
    Session second(options);
    second.AddStream("stream", std::make_unique<MemorySource>("t1 I a\n"), StreamOptions{});
    View view(second, Filter{});
    const std::uint64_t session_generation = second.Poll(kNoBudget).generation;
    const std::uint64_t view_generation = view.Advance(kNoBudget).generation;

    CHECK(of_the_first.size() == 4);
    CHECK(of_the_first.count(session_generation) == 0);
    CHECK(of_the_first.count(view_generation) == 0);
    CHECK(session_generation != view_generation);
}

TEST_CASE("the counts of a session are the same whatever views stand on it") {
    Streams streams;
    streams.Add("t1 I a\n  under a\nt2 E b\nt3 E c\n");
    const auto errors = LevelIndex(Level::kError);
    streams.session.Poll(kNoBudget);
    const std::uint64_t before_any_view = streams.session.CountsSoFar().by_level[errors];

    View by_level(streams.session, OnlyLevels({Level::kInfo}));
    View by_word(streams.session, WithWords({"nothing has this"}));
    FillUp(streams.session, by_level);
    FillUp(streams.session, by_word);
    by_level.SetFilter(Filter{});
    FillUp(streams.session, by_level);

    CHECK(before_any_view == 2);
    CHECK(streams.session.CountsSoFar().by_level[errors] == 2);
    CHECK(streams.session.CountsSoFar().by_level[LevelIndex(Level::kInfo)] == 1);
}

TEST_CASE("when the session starts over, a view is stale until it is advanced, and then starts over too") {
    Streams streams;
    streams.Add("t1 I a\nt2 I b\n");
    View view(streams.session, Filter{});
    FillUp(streams.session, view);
    const ViewState before = view.State();

    // As many rows as there were, so that only their being other rows tells.
    streams.sources[0]->Replace("t5 I new\nt6 I newer\n");
    while (!streams.session.Poll(kNoBudget).caught_up) {
    }
    const RowsRead before_advancing = view.ReadRows(before.generation, 0, kEveryRow);
    const ViewState state_before_advancing = view.State();
    const bool looked_at_all_before_advancing = view.HasLookedAtAll();
    while (!view.Advance(kNoBudget).caught_up) {
    }

    CHECK(before_advancing.stale);
    CHECK(before_advancing.rows.empty());
    CHECK_FALSE(state_before_advancing.caught_up);
    CHECK_FALSE(looked_at_all_before_advancing);
    CHECK(view.HasLookedAtAll());
    CHECK(view.State().generation != before.generation);
    CHECK(RowsOf(view) == Rows{"0:t5 I new", "0:t6 I newer"});
}

TEST_CASE("the record of a view's row is its rows in the view") {
    Streams streams;
    streams.Add("t1 I a\nt2 E b\n  under b\n  more b\nt3 I c\nt4 E d\n");
    View view(streams.session, OnlyLevels({Level::kError}));
    FillUp(streams.session, view);
    const std::uint64_t generation = view.State().generation;

    const auto of_a_middle_row = view.RecordOf(generation, 1);
    const auto of_the_last = view.RecordOf(generation, 3);

    REQUIRE(of_a_middle_row.has_value());
    CHECK(of_a_middle_row->first_row == 0);
    CHECK(of_a_middle_row->row_count == 3);
    REQUIRE(of_the_last.has_value());
    CHECK(of_the_last->first_row == 3);
    CHECK(of_the_last->row_count == 1);
    CHECK_FALSE(view.RecordOf(generation, 4).has_value());
    CHECK_FALSE(view.RecordOf(generation + 1, 0).has_value());
}

TEST_CASE("a row of a view is numbered in the view and says which line of which stream it is") {
    Streams streams;
    streams.Add("t1 I a\nt2 E b\nt3 I c\nt4 E d\n");
    View view(streams.session, OnlyLevels({Level::kError}));
    FillUp(streams.session, view);

    const RowsRead read = view.ReadRows(view.State().generation, 1, 5);

    REQUIRE(read.rows.size() == 1);
    CHECK(read.rows[0].row == 1);
    CHECK(read.rows[0].line == 3);
    CHECK(read.rows[0].text == "t4 E d");
    CHECK(read.rows[0].level == Level::kError);
}

TEST_CASE("a view that lets everything through, or nothing, holds next to nothing") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 20'000; ++record) text += "t1 I a line\n";
    streams.Add(text);
    View everything(streams.session, Filter{});
    View nothing(streams.session, OnlyLevels({Level::kFatal}));

    FillUp(streams.session, everything);
    FillUp(streams.session, nothing);

    // One run each, and the few lines of the index kept while going through it.
    CHECK(everything.State().end_row == 20'000);
    CHECK(nothing.State().end_row == 0);
    CHECK(everything.MemoryBytes() < 64 * 1024);
    CHECK(nothing.MemoryBytes() < 64 * 1024);
}

TEST_CASE("a view that lets every other record through costs a few bytes a row") {
    Streams streams;
    std::string text;
    for (int record = 0; record < 100'000; ++record) text += record % 2 == 0 ? "t1 I a\n" : "t1 E b\n";
    streams.Add(text);
    View view(streams.session, OnlyLevels({Level::kError}));

    FillUp(streams.session, view);

    // A run of one row left out and a run of one let through, two bytes each.
    CHECK(view.State().end_row == 50'000);
    CHECK(static_cast<double>(view.MemoryBytes()) / 100'000.0 < 3.0);
}

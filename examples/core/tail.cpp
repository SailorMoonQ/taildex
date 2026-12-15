// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// tail.cpp - the last rows of some log files, merged by time, that belong to
// a record holding every word given.
//
//   tail FILE... [-- WORD...]
//
#include <algorithm>
#include <cstdint>
#include <iostream>
#include <memory>
#include <string>

#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/rows.h>
#include <taildex/session.h>
#include <taildex/view.h>

int main(int argc, char** argv) {
    // A session is the streams: here one for each file, read as what a ROS 2
    // node prints. The other formats are in taildex/format.h.
    taildex::Session session;
    taildex::Filter filter;
    bool is_word = false;
    for (int i = 1; i < argc; ++i) {
        const std::string argument = argv[i];
        if (argument == "--") {
            is_word = true;
        } else if (is_word) {
            filter.words.push_back(argument);
        } else {
            taildex::StreamOptions options;
            options.format = taildex::RcutilsFormat();
            session.AddStream(argument, std::make_unique<taildex::FileSource>(argument), options);
        }
    }

    // A view is the rows a filter chooses, in the session's order.
    taildex::View view(session, filter);

    // Nothing here runs by itself. Poll() reads what is new in the files and
    // Advance() looks at what was read, each up to a budget, and returns: a
    // program with other things to do calls them from its own loop.
    while (!session.HasNothingToRead() || !view.HasLookedAtAll()) {
        session.Poll(1024 * 1024);
        view.Advance(1024 * 1024);
    }

    // Rows are read by number, a screenful at a time: the text is on disk and
    // nowhere else.
    const taildex::ViewState state = view.State();
    const std::uint64_t row_count = state.end_row - state.first_row;
    const std::uint64_t first_row = state.end_row - std::min<std::uint64_t>(row_count, 10);
    for (const taildex::Row& row : view.ReadRows(state.generation, first_row, 10).rows) {
        std::cout << row.text << '\n';
    }

    // The counts are of every record in the session, whatever the view shows.
    const taildex::Counts counts = session.CountsSoFar();
    std::cout << row_count << " of " << counts.end_row << " rows; "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kError)] << " records at error, "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kWarn)] << " at warning\n";

    // A file that is not there is an empty stream; one that cannot be read
    // says why.
    for (const taildex::StreamState& stream : session.Streams()) {
        if (stream.condition != taildex::SourceCondition::kUnreadable) continue;

        std::cerr << stream.name << ": " << stream.error << '\n';
        return 1;
    }

    return 0;
}

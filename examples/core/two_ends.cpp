// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// two_ends.cpp - a log read in one place and looked at from another.
//
//   two_ends FILE
//
// The far side has the file; the near side shows its last rows at warning or
// worse. Here both are in one program and what passes between them sits in
// two queues. Apart they would be two programs, and the queues a socket or an
// HTTP route with the questions and answers written out as bytes, which is
// the caller's to do.
//
#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <deque>
#include <iostream>
#include <memory>
#include <optional>

#include <taildex/exchange.h>
#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/mirror.h>
#include <taildex/responder.h>
#include <taildex/rows.h>
#include <taildex/session.h>

int main(int argc, char** argv) {
    if (argc != 2) return 2;

    std::deque<taildex::Question> to_the_far_side;
    std::deque<taildex::Answer> to_the_near_side;

    // The far side: the stream, and a responder that keeps a view for each
    // asker it hears from.
    taildex::Session session;
    taildex::StreamOptions options;
    options.format = taildex::RcutilsFormat();
    session.AddStream(argv[1], std::make_unique<taildex::FileSource>(argv[1]), options);
    taildex::Responder responder(session);

    // The near side: a mirror of one view. The number is its name at the far
    // side; no two mirrors of one responder may have the same at one time.
    taildex::ViewMirror mirror(1);
    taildex::Filter filter;
    filter.levels = taildex::LevelsFrom(taildex::Level::kWarn);
    mirror.SetFilter(filter);

    const std::size_t rows_on_screen = 5;
    taildex::RowsHere screen;
    bool is_all_here = false;
    while (!is_all_here) {
        // Near, on its tick: read what the screen shows. A mirror never
        // waits, so a row whose text it does not hold comes back empty, and
        // reading it is what asks for it.
        const taildex::ViewState state = mirror.State();
        const std::uint64_t row_count = state.end_row - state.first_row;
        const std::uint64_t first_row = state.end_row - std::min<std::uint64_t>(row_count, rows_on_screen);
        screen = mirror.Rows(state.generation, first_row, rows_on_screen);
        if (const std::optional<taildex::Question> question = mirror.TakeQuestion()) {
            to_the_far_side.push_back(*question);
        }

        // Far, on its tick: read what is new and bring every view up to
        // date, answer what was asked, and drop the views of askers that
        // went away without a word.
        responder.Drive({1024 * 1024, 1024 * 1024});
        for (; !to_the_far_side.empty(); to_the_far_side.pop_front()) {
            to_the_near_side.push_back(responder.Reply(to_the_far_side.front()));
        }
        for (const taildex::ViewHeld& held : responder.Views()) {
            if (held.drives_since_asked > 600) responder.Drop(held.asker);
        }

        // Near, when an answer comes.
        for (; !to_the_near_side.empty(); to_the_near_side.pop_front()) {
            mirror.Accept(to_the_near_side.front());
        }

        // Done once the far side has read the file and no row on the screen
        // is still on its way.
        is_all_here = state.caught_up;
        for (const std::optional<taildex::Row>& row : screen.rows) {
            if (!row) is_all_here = false;
        }
    }

    for (const std::optional<taildex::Row>& row : screen.rows) std::cout << row->text << '\n';
    return 0;
}

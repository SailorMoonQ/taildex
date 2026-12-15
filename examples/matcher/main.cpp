// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// main.cpp - the records of a log that a regular expression matches.
//
//   regex_filter FILE PATTERN
//
#include <iostream>
#include <memory>
#include <optional>

#include "regex_matcher.h"

#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/rows.h>
#include <taildex/session.h>
#include <taildex/view.h>

int main(int argc, char** argv) {
    if (argc != 3) return 2;

    taildex::Session session;
    taildex::StreamOptions options;
    options.format = taildex::RcutilsFormat();
    session.AddStream(argv[1], std::make_unique<taildex::FileSource>(argv[1]), options);

    // The session is given the rule under a name, and a filter asks for it
    // by that name, with the pattern as its argument. A filter is plain
    // data, so this works the same when the filter comes from another
    // machine: the pattern is run here, beside the file.
    session.AddMatcher("regex", MakeRegexMatcher);
    taildex::Filter filter;
    filter.matcher = "regex";
    filter.matcher_argument = argv[2];

    // A pattern that does not compile is not an exception and not a crash:
    // the session says what is wrong with the filter.
    if (const std::optional<taildex::FilterProblem> problem = session.ProblemWith(filter)) {
        std::cerr << "not a pattern: " << problem->detail << '\n';
        return 1;
    }

    taildex::View view(session, filter);
    while (!session.HasNothingToRead() || !view.HasLookedAtAll()) {
        session.Poll(1024 * 1024);
        view.Advance(1024 * 1024);
    }

    const taildex::ViewState state = view.State();
    for (const taildex::Row& row : view.ReadRows(state.generation, state.first_row, 100).rows) {
        std::cout << row.text << '\n';
    }

    return 0;
}

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// own_matcher.cpp - a filter rule of one's own: records that a regular
// expression matches.
//
//   own_matcher FILE PATTERN
//
// taildex has no regular expressions. A matcher is how a caller brings its
// own rule of a record's text: this one uses the standard library's.
//
#include <iostream>
#include <memory>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <utility>

#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/matcher.h>
#include <taildex/rows.h>
#include <taildex/session.h>
#include <taildex/view.h>

namespace {

// Passes a record at the first of its lines the pattern is found in.
class RegexMatcher final : public taildex::Matcher {
 public:
    explicit RegexMatcher(std::regex pattern) : pattern_(std::move(pattern)) {}

    void Begin() override {}

    bool Take(std::string_view line) override { return std::regex_search(line.begin(), line.end(), pattern_); }

 private:
    std::regex pattern_;
};

// Makes one from a filter's argument, or says why the argument is no pattern.
taildex::MatcherMade MakeRegexMatcher(std::string_view argument) {
    taildex::MatcherMade made;
    try {
        made.matcher = std::make_unique<RegexMatcher>(std::regex(argument.begin(), argument.end()));
    } catch (const std::regex_error& error) {
        made.error = error.what();
    }

    return made;
}

}  // namespace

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

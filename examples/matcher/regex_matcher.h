// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// regex_matcher.h - a filter rule of one's own: records that a regular
// expression matches, with RE2.
//
// taildex has no regular expressions. A matcher is how a caller brings its
// own rule of a record's text, and this is one to copy.
//
// Why RE2 and not the standard library's std::regex: a matcher is run on
// every line of a log, with a pattern somebody typed or, across a wire,
// somebody sent. std::regex tries every way a pattern might match, so a
// pattern such as "(a*)*b" keeps it busy without end, and one that begins
// with ".*" runs it out of stack on a long line. RE2 takes time in proportion
// to the text whatever the pattern, and is several times faster on ordinary
// ones.
//
// And RE2 can say what text a line must hold for a pattern to match it, which
// taildex takes from a matcher's maker (MatcherMade::required_text) and uses
// to leave out, megabytes at a time, the records that lack it: for a pattern
// such as "timeout after \\d+ ms" over a log where few lines say "timeout",
// that is several times faster than showing every line to the pattern.
//
#include <algorithm>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <re2/filtered_re2.h>
#include <re2/re2.h>

#include <taildex/matcher.h>

// Text that every line `pattern` matches holds, whatever the case of its
// ASCII letters: what taildex wants of a matcher's maker. Nothing when RE2
// knows of none, as for "\\d+" or "a|b".
//
// RE2 gives "atoms", runs of characters in lower case, and a rule over them
// that a line must meet to match. An atom the rule cannot be met without is
// text every match holds, in some case. taildex compares ASCII letters
// without their case and every other byte as it is, so of an atom only its
// runs of ASCII are used: RE2 has made "É" in a pattern into "é". And two
// ASCII letters end a run as well where a pattern may match more than ASCII
// by them: "(?i)k" matches the Kelvin sign, and "(?i)s" the long s.
//
// Only the longest two are given. Each is looked for through the whole log,
// and a pattern somebody sent may hold hundreds; the longer a text, the
// fewer lines hold it, and one that few lines hold is what helps.
// required_text_check.cpp holds all of this against RE2 itself.
inline std::vector<std::string> TextEveryMatchHolds(std::string_view pattern) {
    constexpr int kFewestBytes = 3;
    constexpr std::size_t kMostTexts = 2;

    re2::RE2::Options options;
    options.set_log_errors(false);
    re2::FilteredRE2 filtered(kFewestBytes);
    int id = 0;
    if (filtered.Add(re2::StringPiece(pattern.data(), pattern.size()), options, &id) != re2::RE2::NoError) return {};

    std::vector<std::string> atoms;
    filtered.Compile(&atoms);

    // Only a pattern that folds case, or names characters that are not
    // ASCII, by themselves or by an escape, can match those by an ASCII
    // letter.
    bool may_match_more_than_ascii = false;
    for (std::size_t at = 0; at < pattern.size(); ++at) {
        const unsigned char byte = static_cast<unsigned char>(pattern[at]);
        const bool begins_flags = byte == '(' && at + 1 < pattern.size() && pattern[at + 1] == '?';
        if (byte >= 0x80 || byte == '\\' || begins_flags) may_match_more_than_ascii = true;
    }

    std::vector<std::string> held;
    for (std::size_t atom = 0; atom < atoms.size(); ++atom) {
        // With every other atom found, can the pattern match?
        std::vector<int> others;
        for (std::size_t other = 0; other < atoms.size(); ++other) {
            if (other != atom) others.push_back(static_cast<int>(other));
        }
        std::vector<int> may_match;
        filtered.AllPotentials(others, &may_match);
        if (!may_match.empty()) continue;

        std::string run;
        for (const char character : atoms[atom] + '\x80') {
            const bool ends_run = static_cast<unsigned char>(character) >= 0x80 ||
                                  (may_match_more_than_ascii && (character == 'k' || character == 's'));
            if (!ends_run) {
                run += character;
                continue;
            }

            if (run.size() >= static_cast<std::size_t>(kFewestBytes)) held.push_back(run);
            run.clear();
        }
    }

    std::stable_sort(held.begin(), held.end(), [](const std::string& one, const std::string& other) {
        return one.size() > other.size();
    });
    if (held.size() > kMostTexts) held.resize(kMostTexts);

    return held;
}

// Passes a record at the first of its lines the pattern is found in.
class RegexMatcher final : public taildex::Matcher {
 public:
    explicit RegexMatcher(std::unique_ptr<re2::RE2> pattern) : pattern_(std::move(pattern)) {}

    void Begin() override {}

    bool Take(std::string_view line) override {
        return re2::RE2::PartialMatch(re2::StringPiece(line.data(), line.size()), *pattern_);
    }

 private:
    std::unique_ptr<re2::RE2> pattern_;
};

// Makes one from a filter's argument, or says why the argument is no pattern.
inline taildex::MatcherMade MakeRegexMatcher(std::string_view argument) {
    // A pattern that does not compile is said to whoever asked, not printed.
    re2::RE2::Options options;
    options.set_log_errors(false);
    auto pattern = std::make_unique<re2::RE2>(re2::StringPiece(argument.data(), argument.size()), options);

    taildex::MatcherMade made;
    if (pattern->ok()) {
        made.matcher = std::make_unique<RegexMatcher>(std::move(pattern));
        made.required_text = TextEveryMatchHolds(argument);
    } else {
        made.error = pattern->error();
    }

    return made;
}

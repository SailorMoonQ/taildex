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
#include <memory>
#include <string_view>
#include <utility>

#include <re2/re2.h>

#include <taildex/matcher.h>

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
    } else {
        made.error = pattern->error();
    }

    return made;
}

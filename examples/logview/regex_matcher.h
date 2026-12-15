// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// regex_matcher.h - the page's "pattern" field: a taildex matcher made of the
// standard library's regular expressions.
//
// The same matcher as examples/core/own_matcher.cpp, which says what it is
// good for and what it is not: a pattern typed by whoever sits at this
// program, never one that came over a wire.
//
#include <cstddef>
#include <memory>
#include <regex>
#include <string_view>
#include <utility>

#include <taildex/matcher.h>

namespace logview {

// How much of a line the pattern is looked for in: std::regex runs out of
// stack on a long line.
inline constexpr std::size_t kBytesLookedAt = 2048;

class RegexMatcher final : public taildex::Matcher {
 public:
    explicit RegexMatcher(std::regex pattern) : pattern_(std::move(pattern)) {}

    void Begin() override {}

    bool Take(std::string_view line) override {
        const std::string_view looked_at = line.substr(0, kBytesLookedAt);
        return std::regex_search(looked_at.begin(), looked_at.end(), pattern_);
    }

 private:
    std::regex pattern_;
};

inline taildex::MatcherMade MakeRegexMatcher(std::string_view argument) {
    taildex::MatcherMade made;
    try {
        made.matcher = std::make_unique<RegexMatcher>(std::regex(argument.begin(), argument.end()));
    } catch (const std::regex_error& error) {
        made.error = error.what();
    }

    return made;
}

}  // namespace logview

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// test_matchers.h - two matchers for tests, one of each kind there is.
//
//   "has"     passes at the first line that holds its argument, as written.
//             It decides line by line.
//   "lines"   passes a record of exactly as many lines as its argument says.
//             It can only decide once the record has ended, so it answers
//             no to every line. An argument that is not a number is refused.
//
#include <charconv>
#include <cstddef>
#include <memory>
#include <string>
#include <string_view>
#include <system_error>

#include "taildex/matcher.h"
#include "taildex/session.h"

namespace taildex::testing {

class HasMatcher final : public Matcher {
 public:
    explicit HasMatcher(std::string_view wanted) : wanted_(wanted) {}

    void Begin() override {}
    bool Take(std::string_view line) override { return line.find(wanted_) != std::string_view::npos; }

 private:
    std::string wanted_;
};

class LinesMatcher final : public Matcher {
 public:
    explicit LinesMatcher(std::size_t wanted) : wanted_(wanted) {}

    void Begin() override { lines_ = 0; }
    bool Take(std::string_view) override {
        ++lines_;
        return false;
    }
    bool PassesAtItsEnd() override { return lines_ == wanted_; }

 private:
    std::size_t wanted_ = 0;
    std::size_t lines_ = 0;
};

inline MatcherMade MakeHasMatcher(std::string_view argument) {
    MatcherMade made;
    made.matcher = std::make_unique<HasMatcher>(argument);
    return made;
}

inline MatcherMade MakeLinesMatcher(std::string_view argument) {
    MatcherMade made;
    std::size_t wanted = 0;
    const std::from_chars_result parsed = std::from_chars(argument.data(), argument.data() + argument.size(), wanted);
    if (parsed.ec != std::errc() || parsed.ptr != argument.data() + argument.size()) {
        made.error = "not a number of lines";
        return made;
    }

    made.matcher = std::make_unique<LinesMatcher>(wanted);
    return made;
}

inline void AddTestMatchers(Session& session) {
    session.AddMatcher("has", MakeHasMatcher);
    session.AddMatcher("lines", MakeLinesMatcher);
}

}  // namespace taildex::testing

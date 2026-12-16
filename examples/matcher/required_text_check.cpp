// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// required_text_check.cpp - holds regex_matcher.h to what it says of RE2:
// that a line a pattern matches holds every text TextEveryMatchHolds gives
// for the pattern, whatever the case of its ASCII letters, and that no more
// than two are given however many a pattern has.
//
// Patterns are made at random from pieces chosen to break that: alternation,
// things that may be absent, case folded, classes, anchors, letters that are
// not ASCII and the ASCII letters RE2 matches them by. Lines are made from
// the same pieces, so that many match. Prints what it did and exits 0, or
// the pattern and the line that broke it and exits 1.
//
#include <cstddef>
#include <cstdint>
#include <iostream>
#include <iterator>
#include <random>
#include <string>
#include <string_view>
#include <vector>

#include <re2/re2.h>

#include "regex_matcher.h"

namespace {

std::string LowerAscii(std::string_view text) {
    std::string lowered(text);
    for (char& character : lowered) {
        if (character >= 'A' && character <= 'Z') character = static_cast<char>(character - 'A' + 'a');
    }

    return lowered;
}

// Words as a pattern and as a line may have them. The Kelvin sign and the
// long s are what "k" and "s" are matched by when case is folded; the dotted
// capital I is here in case an RE2 should come to treat "i" so.
constexpr std::string_view kWords[] = {
    "timeout", "Timeout", "TIMEOUT", "status", "STATUS", "kelvin", "Kelvin", "skip", "risk", "disk",
    "caf\xC3\xA9", "CAF\xC3\x89", "\xE2\x84\xAA" "elvin", "\xC5\xBFtatus", "di\xC5\xBFk", "\xC4\xB0stanbul",
    "istanbul", "Istanbul", "\xC4\xB0" "dle", "idle", "Idle", "elvin", "tatus", "abc", "ABC", "xyz", "after", "frame", " ", "42",
    "7",
};

std::string RandomWord(std::mt19937_64& random) { return std::string(kWords[random() % std::size(kWords)]); }

std::string RandomPattern(std::mt19937_64& random, int depth) {
    const std::uint64_t what = random() % (depth > 2 ? 4 : 16);
    if (what < 4) return RandomWord(random);
    if (what < 7) return RandomPattern(random, depth + 1) + RandomPattern(random, depth + 1);
    if (what == 7) return "(" + RandomPattern(random, depth + 1) + "|" + RandomPattern(random, depth + 1) + ")";
    if (what == 8) return "(" + RandomPattern(random, depth + 1) + ")?";
    if (what == 9) return "(" + RandomPattern(random, depth + 1) + ")*";
    if (what == 10) return "(" + RandomPattern(random, depth + 1) + "){0,2}";
    if (what == 11) return "(?i)" + RandomPattern(random, depth + 1);
    if (what == 12) return "(?i:" + RandomPattern(random, depth + 1) + ")" + RandomPattern(random, depth + 1);
    if (what == 13) {
        constexpr std::string_view kClasses[] = {"[Kk]", "[sS]", "[a-c]", "\\d+", ".", ".*", "[\\x{212A}k]", "\\x{17F}", "[^a]", "\\pL", "\\w+"};
        return std::string(kClasses[random() % std::size(kClasses)]) + RandomPattern(random, depth + 1);
    }
    if (what == 14) return "^" + RandomPattern(random, depth + 1);

    return RandomPattern(random, depth + 1) + "$";
}

std::string RandomLine(std::mt19937_64& random) {
    std::string line;
    for (std::uint64_t words = random() % 5; words > 0; --words) line += RandomWord(random);

    return line;
}

}  // namespace

int main() {
    std::mt19937_64 random(20261216);
    std::size_t patterns = 0;
    std::size_t with_text = 0;
    std::size_t matches = 0;

    // By hand first: the patterns the header speaks of.
    std::vector<std::string> by_hand = {"", "timeout after \\d+ ms", "\\d+", "a|b", "(?i)status", "(?i)kelvin", "CAF\xC3\x89",
                                        "abc.*xyz.*frame.*after.*timeout"};
    for (int round = 0; round < 20'000 || !by_hand.empty(); ++round) {
        std::string pattern;
        if (by_hand.empty()) {
            pattern = RandomPattern(random, 0);
        } else {
            pattern = by_hand.back();
            by_hand.pop_back();
        }

        re2::RE2::Options options;
        options.set_log_errors(false);
        const re2::RE2 compiled(pattern, options);
        if (!compiled.ok()) continue;

        const std::vector<std::string> held = TextEveryMatchHolds(pattern);
        if (held.size() > 2) {
            std::cout << "the pattern \"" << pattern << "\" was given " << held.size() << " texts\n";
            return 1;
        }
        ++patterns;
        if (!held.empty()) ++with_text;

        for (int lines = 0; lines < 60; ++lines) {
            const std::string line = RandomLine(random);
            if (!re2::RE2::PartialMatch(line, compiled)) continue;

            ++matches;
            for (const std::string& text : held) {
                if (LowerAscii(line).find(LowerAscii(text)) != std::string::npos) continue;

                std::cout << "the pattern \"" << pattern << "\" matches the line \"" << line << "\", which does not hold \"" << text << "\"\n";
                return 1;
            }
        }
    }

    std::cout << patterns << " patterns, " << with_text << " with text a match holds, " << matches << " matches: all held it\n";

    // A check that never had anything to check holds nothing.
    return with_text > patterns / 10 && matches > patterns ? 0 : 1;
}

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <cstddef>
#include <random>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "text/find.h"

using taildex::text::FindIgnoringAsciiCase;

namespace {

bool ContainsIgnoringAsciiCase(std::string_view bytes, std::string_view lowered) {
    return FindIgnoringAsciiCase(bytes, lowered, 0) != std::string_view::npos;
}

std::string LowerAscii(std::string text) {
    for (char& c : text) {
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    }

    return text;
}

}  // namespace

TEST_CASE("a word is found wherever it is, written in either case") {
    CHECK(ContainsIgnoringAsciiCase("the camera Timed OUT again", "timed out"));
    CHECK(ContainsIgnoringAsciiCase("TIMEOUT", "timeout"));
    CHECK(ContainsIgnoringAsciiCase("timeout", "timeout"));
    CHECK(ContainsIgnoringAsciiCase("a timeout", "timeout"));
    CHECK(ContainsIgnoringAsciiCase("timeout b", "timeout"));
    CHECK_FALSE(ContainsIgnoringAsciiCase("the camera timed ou", "timed out"));
    CHECK_FALSE(ContainsIgnoringAsciiCase("timeou", "timeout"));
    CHECK_FALSE(ContainsIgnoringAsciiCase("", "t"));
}

TEST_CASE("a word that begins more than once before it is whole is still found") {
    CHECK(ContainsIgnoringAsciiCase("aaab", "aab"));
    CHECK(ContainsIgnoringAsciiCase("AaAb", "aab"));
    CHECK(ContainsIgnoringAsciiCase("tTtimeout", "timeout"));
    CHECK_FALSE(ContainsIgnoringAsciiCase("aaaa", "aab"));
}

TEST_CASE("characters that are not letters are found as written, and the empty word is everywhere") {
    CHECK(ContainsIgnoringAsciiCase("[warn] 42%", "42%"));
    CHECK(ContainsIgnoringAsciiCase("caf\xC3\xA9", "\xC3\xA9"));
    CHECK_FALSE(ContainsIgnoringAsciiCase("CAF\xC3\x89", "caf\xC3\xA9"));
    CHECK(ContainsIgnoringAsciiCase("anything", ""));
    CHECK(ContainsIgnoringAsciiCase("", ""));
    CHECK(ContainsIgnoringAsciiCase(std::string_view("a\0b", 3), std::string_view("\0b", 2)));
}

TEST_CASE("it says where the word first is from a place on, and nowhere when it is not there") {
    CHECK(FindIgnoringAsciiCase("ab AB ab", "ab", 0) == 0);
    CHECK(FindIgnoringAsciiCase("ab AB ab", "ab", 1) == 3);
    CHECK(FindIgnoringAsciiCase("ab AB ab", "ab", 4) == 6);
    CHECK(FindIgnoringAsciiCase("ab AB ab", "ab", 7) == std::string_view::npos);
    CHECK(FindIgnoringAsciiCase("ab", "", 2) == 2);
    CHECK(FindIgnoringAsciiCase("ab", "", 3) == std::string_view::npos);
    CHECK(FindIgnoringAsciiCase("ab", "ab", 9) == std::string_view::npos);
}

TEST_CASE("a word is found across the pieces the bytes are looked through in, wherever it lies on their edges") {
    for (std::size_t before = 0; before < 400; ++before) {
        const std::string bytes = std::string(before, '.') + "Wanted" + std::string(300, '.');

        INFO("after " << before << " bytes");
        REQUIRE(FindIgnoringAsciiCase(bytes, "wanted", 0) == before);
        REQUIRE(FindIgnoringAsciiCase(bytes, "wanted", before) == before);
        REQUIRE(FindIgnoringAsciiCase(bytes, "wanted", before + 1) == std::string_view::npos);
    }
}

TEST_CASE("it finds what looking through a lower-case copy finds, for any bytes and any word") {
    std::mt19937_64 random(7);
    constexpr std::string_view kAlphabet = "aAbB tT\n%\xC3\xA9";

    for (int round = 0; round < 20'000; ++round) {
        std::string bytes;
        for (std::size_t i = random() % (round % 50 == 0 ? 3000 : 40); i > 0; --i) bytes.push_back(kAlphabet[random() % kAlphabet.size()]);
        std::string word;
        for (std::size_t i = random() % 4; i > 0; --i) word.push_back(kAlphabet[random() % kAlphabet.size()]);
        word = LowerAscii(word);

        const std::size_t from = random() % (bytes.size() + 2);

        const std::size_t expected = LowerAscii(bytes).find(word, from);

        INFO("round " << round);
        REQUIRE(FindIgnoringAsciiCase(bytes, word, from) == expected);
    }
}

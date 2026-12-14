// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// What replacing ill-formed UTF-8 is expected to give was worked out with
// Python's bytes.decode("utf-8", errors="replace"), which follows the same
// recommendation of the Unicode standard; the first case is the standard's
// own example.
//
#include <cstddef>
#include <random>
#include <string>
#include <string_view>

#include <catch2/catch_test_macros.hpp>

#include "text/clean.h"

using taildex::text::ContinuationsAtStart;
using taildex::text::MissingAtEnd;
using taildex::text::StripEscapes;
using taildex::text::ToValidUtf8;

namespace {

using namespace std::string_view_literals;

constexpr std::string_view kNotACharacter = "\xEF\xBF\xBD";

std::string Replacements(int count) {
    std::string text;
    for (int i = 0; i < count; ++i) text += kNotACharacter;

    return text;
}

std::string RandomBytes(std::mt19937_64& random, std::size_t length) {
    // Escapes, brackets, digits, letters and bytes above ASCII, so that a
    // short string is often an escape sequence or nearly one.
    constexpr std::string_view kAlphabet = "\x1b\x1b[]0;m\\\x07 aZ\x80\xC3\xE2\xF0\xBF\xFF"sv;

    std::string bytes;
    for (std::size_t i = 0; i < length; ++i) bytes.push_back(kAlphabet[random() % kAlphabet.size()]);

    return bytes;
}

}  // namespace

TEST_CASE("text with no escape in it is not touched") {
    CHECK(StripEscapes("") == "");
    CHECK(StripEscapes("plain [text] with 0;31m in it") == "plain [text] with 0;31m in it");
}

TEST_CASE("colour and cursor sequences are removed") {
    CHECK(StripEscapes("\x1b[32minfo\x1b[m") == "info");
    CHECK(StripEscapes("\x1b[33m\x1b[1mwarning\x1b[m") == "warning");
    CHECK(StripEscapes("a\x1b[38;5;196mb\x1b[0mc") == "abc");
    CHECK(StripEscapes("\x1b[2K\x1b[1Gprogress") == "progress");
    CHECK(StripEscapes("\x1b[?25lhidden cursor\x1b[?25h") == "hidden cursor");
}

TEST_CASE("an operating system command is removed, ended by a bell or by a string terminator") {
    CHECK(StripEscapes("\x1b]0;window title\x07text") == "text");
    CHECK(StripEscapes("\x1b]8;;https://example.org\x1b\\link\x1b]8;;\x1b\\") == "link");
}

TEST_CASE("other escapes are removed with the byte or bytes that complete them") {
    CHECK(StripEscapes("a\x1b" "cb") == "ab");
    CHECK(StripEscapes("a\x1b(Bb") == "ab");
    CHECK(StripEscapes("a\x1b" "7b\x1b" "8c") == "abc");
}

TEST_CASE("a sequence the text ends inside is removed up to the end") {
    CHECK(StripEscapes("text\x1b") == "text");
    CHECK(StripEscapes("text\x1b[") == "text");
    CHECK(StripEscapes("text\x1b[31") == "text");
    CHECK(StripEscapes("text\x1b]0;title never ended") == "text");
}

TEST_CASE("an escape inside a sequence begins a new one") {
    CHECK(StripEscapes("\x1b\x1b[31mred") == "red");
    CHECK(StripEscapes("\x1b]0;title\x1b[31mred") == "red");
}

TEST_CASE("after stripping, no escape is left and stripping again changes nothing") {
    std::mt19937_64 random(11);

    for (int round = 0; round < 20'000; ++round) {
        const std::string bytes = RandomBytes(random, random() % 24);

        const std::string once = StripEscapes(bytes);

        INFO("round " << round);
        REQUIRE(once.find(taildex::text::kEscape) == std::string::npos);
        REQUIRE(StripEscapes(once) == once);
    }
}

TEST_CASE("well-formed UTF-8 is not touched") {
    CHECK(ToValidUtf8("") == "");
    CHECK(ToValidUtf8("ok \xE2\x82\xAC \xF0\x9F\x9F\xA2") == "ok \xE2\x82\xAC \xF0\x9F\x9F\xA2");
    CHECK(ToValidUtf8("d\xC3\xA9lai \xE8\xAA\xAD") == "d\xC3\xA9lai \xE8\xAA\xAD");
}

TEST_CASE("each ill-formed sequence becomes replacement characters, as Python replaces them") {
    // The example of the Unicode standard, chapter 3.
    CHECK(ToValidUtf8("a\xF1\x80\x80\xE1\x80\xC2" "b\x80" "c\x80\xBF" "d") ==
          "a" + Replacements(3) + "b" + Replacements(1) + "c" + Replacements(2) + "d");
    // An overlong form, a surrogate, and a code point past U+10FFFF.
    CHECK(ToValidUtf8("\xC0\x80") == Replacements(2));
    CHECK(ToValidUtf8("\xED\xA0\x80") == Replacements(3));
    CHECK(ToValidUtf8("\xF4\x90\x80\x80") == Replacements(4));
    CHECK(ToValidUtf8("\xE0\x9F\xBF") == Replacements(3));
    // A character the text ends inside is one replacement, however much of it is there.
    CHECK(ToValidUtf8("\xE2\x82") == Replacements(1));
    CHECK(ToValidUtf8("\xF0\x9F\x9F") == Replacements(1));
    // Bytes that begin nothing.
    CHECK(ToValidUtf8("\xFF\xFE") == Replacements(2));
    CHECK(ToValidUtf8("\xF5\x80") == Replacements(2));
}

TEST_CASE("after replacing, the text is well-formed and replacing again changes nothing") {
    std::mt19937_64 random(12);

    for (int round = 0; round < 20'000; ++round) {
        const std::string bytes = RandomBytes(random, random() % 24);

        const std::string once = ToValidUtf8(bytes);

        INFO("round " << round);
        REQUIRE(ToValidUtf8(once) == once);
    }
}

TEST_CASE("how many bytes a character cut at the end still needs") {
    CHECK(MissingAtEnd("") == 0);
    CHECK(MissingAtEnd("abc") == 0);
    CHECK(MissingAtEnd("a\xC3") == 1);              // two bytes, one here
    CHECK(MissingAtEnd("a\xC3\xA9") == 0);
    CHECK(MissingAtEnd("\xE2") == 2);               // three bytes
    CHECK(MissingAtEnd("\xE2\x82") == 1);
    CHECK(MissingAtEnd("\xE2\x82\xAC") == 0);
    CHECK(MissingAtEnd("\xF0") == 3);               // four bytes
    CHECK(MissingAtEnd("\xF0\x9F") == 2);
    CHECK(MissingAtEnd("\xF0\x9F\x9F") == 1);
    CHECK(MissingAtEnd("\xF0\x9F\x9F\xA2") == 0);
    CHECK(MissingAtEnd("\x80\x80") == 0);           // the rest of something, not a beginning
    CHECK(MissingAtEnd("\xFF") == 0);
}

TEST_CASE("how many bytes at the start are the rest of an earlier character") {
    CHECK(ContinuationsAtStart("") == 0);
    CHECK(ContinuationsAtStart("abc") == 0);
    CHECK(ContinuationsAtStart("\xA9" "bc") == 1);
    CHECK(ContinuationsAtStart("\x9F\x9F\xA2 x") == 3);
    CHECK(ContinuationsAtStart("\x80\x80\x80\x80") == 3);
}

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "text/clean.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>
#include <string_view>

namespace taildex::text {
namespace {

constexpr char kBell = '\x07';
constexpr std::string_view kReplacement = "\xEF\xBF\xBD";
constexpr std::size_t kLongestCharacter = 4;

unsigned char Byte(char c) { return static_cast<unsigned char>(c); }

bool InRange(char c, unsigned char low, unsigned char high) { return Byte(c) >= low && Byte(c) <= high; }

bool IsContinuation(char c) { return InRange(c, 0x80, 0xBF); }

// Where the escape sequence that begins with the ESC at `escape` ends: the
// position after its last byte.
std::size_t EndOfEscape(std::string_view bytes, std::size_t escape) {
    std::size_t position = escape + 1;
    if (position >= bytes.size()) return position;

    if (bytes[position] == '[') {
        ++position;
        while (position < bytes.size() && InRange(bytes[position], 0x30, 0x3F)) ++position;
        while (position < bytes.size() && InRange(bytes[position], 0x20, 0x2F)) ++position;
        if (position < bytes.size() && InRange(bytes[position], 0x40, 0x7E)) ++position;
        return position;
    }

    if (bytes[position] == ']') {
        ++position;
        while (position < bytes.size()) {
            if (bytes[position] == kBell) return position + 1;
            if (bytes[position] == kEscape) {
                const bool terminator = position + 1 < bytes.size() && bytes[position + 1] == '\\';
                return terminator ? position + 2 : position;
            }
            ++position;
        }
        return position;
    }

    while (position < bytes.size() && InRange(bytes[position], 0x20, 0x2F)) ++position;
    if (position < bytes.size() && InRange(bytes[position], 0x30, 0x7E)) ++position;
    return position;
}

// What a character's first byte says about it, from the Unicode standard's
// table of well-formed UTF-8 byte sequences: how many bytes it takes, and
// what its second byte may be (narrower than a continuation after E0, ED, F0
// and F4, which is what rules out overlong forms, surrogates and code points
// past U+10FFFF). A length of 0 is a byte that begins no character.
struct Lead {
    std::size_t length = 0;
    unsigned char second_low = 0x80;
    unsigned char second_high = 0xBF;
};

Lead LeadOf(char first) {
    const unsigned char byte = Byte(first);

    Lead lead;
    if (byte >= 0xC2 && byte <= 0xDF) {
        lead.length = 2;
    } else if (byte >= 0xE0 && byte <= 0xEF) {
        lead.length = 3;
        if (byte == 0xE0) lead.second_low = 0xA0;
        if (byte == 0xED) lead.second_high = 0x9F;
    } else if (byte >= 0xF0 && byte <= 0xF4) {
        lead.length = 4;
        if (byte == 0xF0) lead.second_low = 0x90;
        if (byte == 0xF4) lead.second_high = 0x8F;
    }

    return lead;
}

// How many bytes at the start of `bytes` are one well-formed character or the
// beginning of one: all of it when it is whole, and otherwise as far as it
// goes right, which is what one U+FFFD stands for. At least one byte.
struct Sequence {
    std::size_t length = 1;
    bool well_formed = false;
};

Sequence SequenceAt(std::string_view bytes) {
    Sequence sequence;
    if (Byte(bytes[0]) < 0x80) {
        sequence.well_formed = true;
        return sequence;
    }

    const Lead lead = LeadOf(bytes[0]);
    if (lead.length == 0) return sequence;
    if (bytes.size() < 2 || !InRange(bytes[1], lead.second_low, lead.second_high)) return sequence;

    sequence.length = 2;
    while (sequence.length < lead.length && sequence.length < bytes.size() &&
           IsContinuation(bytes[sequence.length])) {
        ++sequence.length;
    }

    sequence.well_formed = sequence.length == lead.length;
    return sequence;
}

}  // namespace

std::string StripEscapes(std::string_view bytes) {
    std::string text;
    text.reserve(bytes.size());

    std::size_t position = 0;
    while (position < bytes.size()) {
        const void* const found = std::memchr(bytes.data() + position, kEscape, bytes.size() - position);
        if (found == nullptr) break;

        const auto escape = static_cast<std::size_t>(static_cast<const char*>(found) - bytes.data());
        text.append(bytes.substr(position, escape - position));
        position = EndOfEscape(bytes, escape);
    }

    text.append(bytes.substr(position));
    return text;
}

std::string ToValidUtf8(std::string_view bytes) {
    std::string text;
    text.reserve(bytes.size());

    std::size_t position = 0;
    while (position < bytes.size()) {
        const std::string_view rest = bytes.substr(position);
        const Sequence sequence = SequenceAt(rest);

        text.append(sequence.well_formed ? rest.substr(0, sequence.length) : kReplacement);
        position += sequence.length;
    }

    return text;
}

std::size_t MissingAtEnd(std::string_view bytes) {
    // The last byte that is not a continuation is where the last character
    // began, if it is among the last three: a character of four bytes with
    // three of them here ends in the middle, and no beginning is shorter.
    const std::size_t looked_at = std::min(bytes.size(), kLongestCharacter - 1);
    for (std::size_t back = 1; back <= looked_at; ++back) {
        const char byte = bytes[bytes.size() - back];
        if (IsContinuation(byte)) continue;

        const std::size_t length = LeadOf(byte).length;
        return length > back ? length - back : 0;
    }

    return 0;
}

std::size_t ContinuationsAtStart(std::string_view bytes) {
    std::size_t count = 0;
    while (count < bytes.size() && count < kLongestCharacter - 1 && IsContinuation(bytes[count])) ++count;

    return count;
}

}  // namespace taildex::text

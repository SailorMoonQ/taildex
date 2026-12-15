// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "text/find.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string_view>

namespace taildex::text {
namespace {

constexpr std::size_t kNowhere = std::string_view::npos;

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

// Where `byte` next is in `bytes` at or after `from`.
std::size_t Next(std::string_view bytes, char byte, std::size_t from) {
    if (from >= bytes.size()) return kNowhere;

    const void* const found = std::memchr(bytes.data() + from, byte, bytes.size() - from);
    return found == nullptr ? kNowhere : static_cast<std::size_t>(static_cast<const char*>(found) - bytes.data());
}

bool IsAt(std::string_view bytes, std::size_t at, std::string_view lowered) {
    for (std::size_t i = 1; i < lowered.size(); ++i) {
        if (LowerAscii(bytes[at + i]) != lowered[i]) return false;
    }

    return true;
}

}  // namespace

std::size_t FindIgnoringAsciiCase(std::string_view bytes, std::string_view lowered, std::size_t from) {
    if (from > bytes.size()) return kNowhere;
    if (lowered.empty()) return from;
    if (lowered.size() > bytes.size() - from) return kNowhere;

    // The places it could begin: where its first character is, written
    // either way when that is a letter. Each way is looked for with memchr,
    // which is what makes this fast, and the nearer one is tried first.
    const std::string_view begins = bytes.substr(0, bytes.size() - lowered.size() + 1);
    const char first = lowered.front();
    const bool is_letter = first >= 'a' && first <= 'z';
    const char other = is_letter ? static_cast<char>(first - 'a' + 'A') : first;

    std::size_t as_written = Next(begins, first, from);
    std::size_t the_other_way = is_letter ? Next(begins, other, from) : kNowhere;
    while (as_written != kNowhere || the_other_way != kNowhere) {
        const std::size_t at = std::min(as_written, the_other_way);
        if (IsAt(bytes, at, lowered)) return at;

        if (as_written == at) as_written = Next(begins, first, at + 1);
        if (the_other_way == at) the_other_way = Next(begins, other, at + 1);
    }

    return kNowhere;
}

}  // namespace taildex::text

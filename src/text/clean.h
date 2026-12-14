// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// clean.h - the bytes of a line made into text that can be shown.
//
// Two things stand between a line's bytes and text: escape sequences meant
// for a terminal, and bytes that are not UTF-8.
//
// ESCAPE SEQUENCES are instructions to a terminal and content to nobody. They
// hide a level from a format (a coloured INFO does not read as INFO) and are
// drawn as litter by anything that is not a terminal. StripEscapes removes
// them, as ECMA-48 lays them out:
//
//   ESC [ ... final        a control sequence (colours, cursor movement):
//                          parameter bytes 0x30-0x3F, intermediate bytes
//                          0x20-0x2F, one final byte 0x40-0x7E
//   ESC ] ... BEL          an operating system command (a window title),
//   ESC ] ... ESC \        ended either way
//   ESC x                  any other escape, x being 0x20-0x7E, with
//                          intermediate bytes 0x20-0x2F before a final one
//
// A sequence the line ends in the middle of is removed up to the end. An ESC
// that begins none of these is removed by itself. So no ESC is left, and
// stripping twice is stripping once.
//
// BYTES THAT ARE NOT UTF-8 are replaced, never dropped and never passed on:
// ToValidUtf8 puts U+FFFD where each ill-formed sequence was, one for each
// maximal part of it, as the Unicode standard recommends. Overlong forms,
// surrogates and code points past U+10FFFF are ill-formed.
//
#include <cstddef>
#include <string>
#include <string_view>

namespace taildex::text {

inline constexpr char kEscape = '\x1b';

[[nodiscard]] std::string StripEscapes(std::string_view bytes);

[[nodiscard]] std::string ToValidUtf8(std::string_view bytes);

// How many more bytes the character `bytes` ends in the middle of needs to be
// whole: 0 when it ends on a whole character, or on bytes that begin none.
// Only the last three bytes are looked at; no character needs more.
[[nodiscard]] std::size_t MissingAtEnd(std::string_view bytes);

// How many bytes at the start of `bytes` can only be the rest of a character
// that began before them: at most three.
[[nodiscard]] std::size_t ContinuationsAtStart(std::string_view bytes);

}  // namespace taildex::text

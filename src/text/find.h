// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// find.h - where a run of characters is in a block of bytes.
//
// A filter by a word looks for the word in every record. Most records do not
// hold it, and looking for it in a megabyte of the log at once, before the
// bytes are cut into lines and made into text, says so for all of them
// together at the speed memory can be read.
//
#include <cstddef>
#include <string_view>

namespace taildex::text {

// Where `lowered` first is in `bytes` at or after `from`, with the case of
// the letters A to Z in `bytes` ignored; std::string_view::npos when it is
// nowhere there. `lowered` holds none of the letters A to Z itself: it is
// what a filter's word is once it is made lower case. An empty one is
// wherever it is looked for, up to the end of `bytes`.
[[nodiscard]] std::size_t FindIgnoringAsciiCase(std::string_view bytes, std::string_view lowered, std::size_t from);

}  // namespace taildex::text

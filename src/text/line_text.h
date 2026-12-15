// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// line_text.h - the text of one line of an index.
//
// A line of the index is a span of bytes. Its text is those bytes with
// terminal escape sequences removed and anything that is not UTF-8 replaced
// (clean.h), so what comes out is always well-formed UTF-8 with no ESC in it.
//
// A LINE THAT WAS CUT may have been cut inside a character: the index cuts by
// bytes. The character is put back together here and goes whole to the piece
// it began in, which reads the few bytes it lacks from the piece after; that
// piece leaves them out. So the texts of the pieces of a line, one after the
// other, are the text of the line. An escape sequence a cut falls inside is
// not put back together: its first half is removed with the piece it is in,
// and its second half is text in the next.
//
#include <cstddef>
#include <cstdint>
#include <string>

#include "index/line_index.h"
#include "taildex/source.h"

namespace taildex::text {

struct BytesRead {
    std::string bytes;
    // Why, when the source could not be read; `bytes` is then empty.
    std::string error;
};

// `length` bytes of `source` from `offset`, or as many as it has: a source
// may hand out less than it is asked for at a time, and less than there is.
[[nodiscard]] BytesRead ReadBytes(Source& source, std::uint64_t offset, std::size_t length);

struct LineText {
    std::string text;
    // Why, when the source could not be read; `text` is then empty.
    std::string error;
};

// The text of `line`, which must be below index.LineCount(). `source` is the
// one `index` reads.
[[nodiscard]] LineText ReadLineText(Source& source, const index::LineIndex& index, std::uint64_t line);

}  // namespace taildex::text

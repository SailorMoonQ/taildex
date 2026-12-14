// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "text/line_text.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <utility>

#include "index/line_index.h"
#include "taildex/source.h"
#include "text/clean.h"

namespace taildex::text {
namespace {

// The most bytes a character can lack, or have ahead of it.
constexpr std::uint64_t kLongestRest = 3;

struct Bytes {
    std::string bytes;
    std::string error;
};

// `length` bytes from `offset`, or as many as the source has: it may hand
// out less than it is asked for, and less than there is.
Bytes ReadBytes(Source& source, std::uint64_t offset, std::size_t length) {
    Bytes read;
    while (read.bytes.size() < length) {
        const Chunk chunk = source.Read(offset + read.bytes.size(), length - read.bytes.size());
        if (!chunk.error.empty()) {
            read.bytes.clear();
            read.error = chunk.error;
            return read;
        }
        if (chunk.bytes.empty()) break;

        read.bytes.append(chunk.bytes.substr(0, length - read.bytes.size()));
    }

    return read;
}

LineText Failed(std::string error) {
    LineText failed;
    failed.error = std::move(error);
    return failed;
}

}  // namespace

LineText ReadLineText(Source& source, const index::LineIndex& index, std::uint64_t line) {
    const index::LineSpan span = index.Line(line);

    Bytes own = ReadBytes(source, span.offset, span.length);
    if (!own.error.empty()) return Failed(std::move(own.error));
    std::string bytes = std::move(own.bytes);

    // Bytes at the front that finish a character the piece before was cut
    // inside: that piece has them, so this one leaves them out.
    std::size_t given_away = 0;
    if (line > 0 && index.Line(line - 1).cut) {
        const std::uint64_t before = std::min(span.offset, kLongestRest);
        const Bytes previous = ReadBytes(source, span.offset - before, static_cast<std::size_t>(before));
        if (!previous.error.empty()) return Failed(previous.error);

        given_away = std::min(MissingAtEnd(previous.bytes), ContinuationsAtStart(bytes));
    }

    // The bytes a character lacks when this piece was cut inside it.
    if (span.cut) {
        const std::size_t missing = MissingAtEnd(bytes);
        const Bytes next = ReadBytes(source, span.offset + span.length, missing);
        if (!next.error.empty()) return Failed(next.error);

        bytes.append(next.bytes.substr(0, std::min(missing, ContinuationsAtStart(next.bytes))));
    }
    bytes.erase(0, given_away);

    LineText read;
    read.text = ToValidUtf8(StripEscapes(bytes));
    return read;
}

}  // namespace taildex::text

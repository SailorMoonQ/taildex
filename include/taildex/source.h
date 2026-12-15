// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// source.h - where the bytes of one log stream come from.
//
// The one seam taildex reads through. A file on disk (file_source.h) and a
// block of memory (memory_source.h) ship with it; a caller with bytes
// somewhere else implements this.
//
// A source is asked two things, over and over: what the stream is now, and
// what bytes a range of it holds. It is never asked to wait.
//
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

namespace taildex {

// The numbers are fixed: a condition crosses a wire as its number
// (exchange.h).
enum class SourceCondition {
    // The stream is there and can be read.
    kReadable = 0,
    // There is no stream, which is not an error: a log nobody has written yet,
    // or one that was deleted. It reads as empty.
    kAbsent = 1,
    // There is something, and it cannot be read. `error` says why.
    kUnreadable = 2,
};

// What a stream is at one moment.
struct SourceState {
    SourceCondition condition = SourceCondition::kAbsent;
    // How many bytes it holds.
    std::uint64_t size = 0;
    // Which stream this is. It changes when the bytes at an offset are no
    // longer the bytes that were there: the file was replaced by another, or
    // deleted and made again. A stream that only grows, or is cut shorter in
    // place, keeps its number.
    std::uint64_t incarnation = 0;
    // Why, when unreadable; the system's own words.
    std::string error;
};

// Bytes of a stream. `bytes` points into the source and stays good only until
// the next call on that source.
struct Chunk {
    std::string_view bytes;
    // Not empty when the read failed, and `bytes` is then empty.
    std::string error;
};

class Source {
 public:
    virtual ~Source() = default;

    Source(const Source&) = delete;
    Source& operator=(const Source&) = delete;

    [[nodiscard]] virtual SourceState Stat() = 0;

    // The bytes from `offset`, at most `max` of them. Fewer is not an error,
    // and neither is none: the stream may have got shorter since Stat() said
    // how long it was, and the reader finds that out from the next Stat().
    [[nodiscard]] virtual Chunk Read(std::uint64_t offset, std::size_t max) = 0;

 protected:
    Source() = default;
};

}  // namespace taildex

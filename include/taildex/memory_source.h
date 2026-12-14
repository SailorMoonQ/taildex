// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// memory_source.h - a stream held in memory.
//
// For tests, fuzzers and anything else that wants a log without a file. What
// can happen to a file on disk can be done to it by hand: it grows, is cut
// shorter in place, is replaced, is deleted, stops being readable.
//
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "taildex/source.h"

namespace taildex {

class MemorySource final : public Source {
 public:
    // No stream yet: Stat() says absent until the first Append() or Replace().
    MemorySource() = default;

    // A stream holding `bytes`.
    explicit MemorySource(std::string bytes);

    // More bytes at the end. On a source with no stream this makes one, which
    // is a new incarnation.
    void Append(std::string_view bytes);

    // Cut the stream down to its first `size` bytes, in place: the same
    // incarnation, as when a log is truncated and written again. A `size` at or
    // past the end changes nothing.
    void Truncate(std::uint64_t size);

    // Another stream in this one's place: a new incarnation, as when a log is
    // rotated away and a fresh file takes its name.
    void Replace(std::string bytes);

    // No stream any more.
    void Remove();

    // Every Stat() and Read() fails with `error` until MakeReadable().
    void MakeUnreadable(std::string error);
    void MakeReadable();

    [[nodiscard]] SourceState Stat() override;
    [[nodiscard]] Chunk Read(std::uint64_t offset, std::size_t max) override;

 private:
    std::string bytes_;
    bool present_ = false;
    std::uint64_t incarnation_ = 0;
    std::string unreadable_error_;
};

}  // namespace taildex

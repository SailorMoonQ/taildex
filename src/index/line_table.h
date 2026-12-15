// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// line_table.h - where every line of a stream starts, in a few bytes a line.
//
// What is stored for a line is its STRIDE, the bytes from its start to the
// start of the next line, and a byte of flags. An offset is eight bytes and a
// stride is mostly one: log lines are short. Lines are kept in blocks of
// kBlockLines; a full block is packed with the narrowest stride width that
// holds its longest line (one, two or four bytes), and a line's offset is the
// block's first offset plus the strides before it.
//
// So finding a line adds up at most kBlockLines - 1 small numbers, and the
// table costs about two bytes a line where a plain array of offsets and flags
// costs nine.
//
#include <cstddef>
#include <cstdint>
#include <memory>
#include <vector>

namespace taildex::index {

inline constexpr std::size_t kBlockLines = 256;

struct LineEntry {
    // Where the line starts in the stream.
    std::uint64_t offset = 0;
    // The bytes from there to the start of the next line.
    std::uint32_t stride = 0;
    std::uint8_t flags = 0;
};

class LineTable {
 public:
    // One more line, starting where the one before it ended.
    void Append(std::uint32_t stride, std::uint8_t flags);

    [[nodiscard]] std::uint64_t Size() const;

    // The line at `line`, which must be below Size().
    [[nodiscard]] LineEntry At(std::uint64_t line) const;

    // The lines from `first_line` on, `line_count` of them or as many as there
    // are. Going through lines in order this way adds each stride once; At()
    // adds up a block's strides for every line it is asked for.
    [[nodiscard]] std::vector<LineEntry> Entries(std::uint64_t first_line, std::size_t line_count) const;

    // Where the next line to be appended starts.
    [[nodiscard]] std::uint64_t EndOffset() const;

    void Clear();

    // The bytes this table holds on the heap, by its own count: what it asked
    // the allocator for, not what the allocator spent to give it.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    // A full block: kBlockLines strides of `stride_width` bytes each, then
    // kBlockLines flag bytes.
    struct Block {
        std::uint64_t first_offset = 0;
        std::unique_ptr<std::uint8_t[]> packed;
        std::uint8_t stride_width = 0;
    };

    void Seal();

    std::vector<Block> sealed_;
    std::size_t packed_bytes_ = 0;

    // The block still being filled, unpacked.
    std::vector<std::uint32_t> open_strides_;
    std::vector<std::uint8_t> open_flags_;
    std::uint64_t open_first_offset_ = 0;

    std::uint64_t end_offset_ = 0;
};

}  // namespace taildex::index

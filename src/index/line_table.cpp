// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "index/line_table.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <limits>
#include <memory>

namespace taildex::index {
namespace {

// The fewest bytes that hold every stride up to `longest`.
std::uint8_t WidthFor(std::uint32_t longest) {
    if (longest <= std::numeric_limits<std::uint8_t>::max()) return 1;
    if (longest <= std::numeric_limits<std::uint16_t>::max()) return 2;

    return 4;
}

void StoreStride(std::uint8_t* at, std::uint8_t width, std::uint32_t stride) {
    if (width == 1) {
        *at = static_cast<std::uint8_t>(stride);
    } else if (width == 2) {
        const auto narrow = static_cast<std::uint16_t>(stride);
        std::memcpy(at, &narrow, sizeof(narrow));
    } else {
        std::memcpy(at, &stride, sizeof(stride));
    }
}

std::uint32_t LoadStride(const std::uint8_t* at, std::uint8_t width) {
    if (width == 1) return *at;

    if (width == 2) {
        std::uint16_t narrow = 0;
        std::memcpy(&narrow, at, sizeof(narrow));
        return narrow;
    }

    std::uint32_t stride = 0;
    std::memcpy(&stride, at, sizeof(stride));
    return stride;
}

std::size_t PackedSize(std::uint8_t width) { return kBlockLines * width + kBlockLines; }

}  // namespace

void LineTable::Append(std::uint32_t stride, std::uint8_t flags) {
    open_strides_.push_back(stride);
    open_flags_.push_back(flags);
    end_offset_ += stride;

    if (open_strides_.size() == kBlockLines) Seal();
}

std::uint64_t LineTable::Size() const {
    return std::uint64_t{sealed_.size()} * kBlockLines + open_strides_.size();
}

LineEntry LineTable::At(std::uint64_t line) const {
    const auto block_index = static_cast<std::size_t>(line / kBlockLines);
    const auto in_block = static_cast<std::size_t>(line % kBlockLines);

    LineEntry entry;
    if (block_index == sealed_.size()) {
        entry.offset = open_first_offset_;
        for (std::size_t i = 0; i < in_block; ++i) entry.offset += open_strides_[i];

        entry.stride = open_strides_[in_block];
        entry.flags = open_flags_[in_block];
        return entry;
    }

    const Block& block = sealed_[block_index];
    const std::uint8_t* const strides = block.packed.get();
    const std::uint8_t width = block.stride_width;

    entry.offset = block.first_offset;
    for (std::size_t i = 0; i < in_block; ++i) entry.offset += LoadStride(strides + i * width, width);

    entry.stride = LoadStride(strides + in_block * width, width);
    entry.flags = strides[kBlockLines * width + in_block];
    return entry;
}

std::vector<LineEntry> LineTable::Entries(std::uint64_t first_line, std::size_t line_count) const {
    std::vector<LineEntry> entries;
    if (line_count == 0 || first_line >= Size()) return entries;

    const std::uint64_t end_line = std::min<std::uint64_t>(Size(), first_line + line_count);
    entries.reserve(static_cast<std::size_t>(end_line - first_line));

    // The first is found the long way; each one after it starts where the
    // one before it ended, until a block ends and the next is entered.
    LineEntry entry = At(first_line);
    entries.push_back(entry);
    for (std::uint64_t line = first_line + 1; line < end_line; ++line) {
        const std::uint64_t offset = entry.offset + entry.stride;
        const auto block_index = static_cast<std::size_t>(line / kBlockLines);
        const auto in_block = static_cast<std::size_t>(line % kBlockLines);

        if (block_index == sealed_.size()) {
            entry.stride = open_strides_[in_block];
            entry.flags = open_flags_[in_block];
        } else {
            const Block& block = sealed_[block_index];
            const std::uint8_t* const strides = block.packed.get();
            entry.stride = LoadStride(strides + in_block * block.stride_width, block.stride_width);
            entry.flags = strides[kBlockLines * block.stride_width + in_block];
        }
        entry.offset = offset;
        entries.push_back(entry);
    }

    return entries;
}

std::uint64_t LineTable::EndOffset() const { return end_offset_; }

void LineTable::Clear() {
    sealed_.clear();
    packed_bytes_ = 0;
    open_strides_.clear();
    open_flags_.clear();
    open_first_offset_ = 0;
    end_offset_ = 0;
}

std::size_t LineTable::MemoryBytes() const {
    return sealed_.capacity() * sizeof(Block) + packed_bytes_ +
           open_strides_.capacity() * sizeof(std::uint32_t) + open_flags_.capacity();
}

void LineTable::Seal() {
    Block block;
    block.first_offset = open_first_offset_;
    block.stride_width = WidthFor(*std::max_element(open_strides_.begin(), open_strides_.end()));
    block.packed = std::make_unique<std::uint8_t[]>(PackedSize(block.stride_width));

    std::uint8_t* const strides = block.packed.get();
    for (std::size_t i = 0; i < kBlockLines; ++i) {
        StoreStride(strides + i * block.stride_width, block.stride_width, open_strides_[i]);
    }
    std::memcpy(strides + kBlockLines * block.stride_width, open_flags_.data(), kBlockLines);

    packed_bytes_ += PackedSize(block.stride_width);
    sealed_.push_back(std::move(block));

    open_strides_.clear();
    open_flags_.clear();
    open_first_offset_ = end_offset_;
}

}  // namespace taildex::index

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "taildex/memory_source.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <utility>

namespace taildex {

MemorySource::MemorySource(std::string bytes)
    : bytes_(std::move(bytes)), present_(true), incarnation_(1) {}

void MemorySource::Append(std::string_view bytes) {
    if (!present_) {
        present_ = true;
        ++incarnation_;
    }

    bytes_.append(bytes);
}

void MemorySource::Truncate(std::uint64_t size) {
    if (size < bytes_.size()) bytes_.resize(static_cast<std::size_t>(size));
}

void MemorySource::Replace(std::string bytes) {
    bytes_ = std::move(bytes);
    present_ = true;
    ++incarnation_;
}

void MemorySource::Remove() {
    bytes_.clear();
    present_ = false;
}

void MemorySource::MakeUnreadable(std::string error) { unreadable_error_ = std::move(error); }

void MemorySource::MakeReadable() { unreadable_error_.clear(); }

SourceState MemorySource::Stat() {
    SourceState state;
    state.incarnation = incarnation_;

    if (!unreadable_error_.empty()) {
        state.condition = SourceCondition::kUnreadable;
        state.error = unreadable_error_;
        return state;
    }

    if (!present_) return state;

    state.condition = SourceCondition::kReadable;
    state.size = bytes_.size();
    return state;
}

Chunk MemorySource::Read(std::uint64_t offset, std::size_t max) {
    Chunk chunk;
    if (!unreadable_error_.empty()) {
        chunk.error = unreadable_error_;
        return chunk;
    }

    if (offset >= bytes_.size()) return chunk;

    const auto begin = static_cast<std::size_t>(offset);
    chunk.bytes = std::string_view(bytes_).substr(begin, std::min(max, bytes_.size() - begin));
    return chunk;
}

}  // namespace taildex

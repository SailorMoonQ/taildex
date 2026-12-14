// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "index/line_index.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace taildex::index {
namespace {

// A line's flag bits.
constexpr std::uint8_t kCutFlag = 1U << 0;
// The line ends in "\r\n": the '\r' is in its stride and not in its span.
constexpr std::uint8_t kCarriageReturnFlag = 1U << 1;

IndexOptions Normalized(IndexOptions options) {
    options.max_line_bytes = std::clamp(options.max_line_bytes, std::uint32_t{1}, kMaxLineBytesLimit);
    options.read_chunk_bytes = std::max(options.read_chunk_bytes, std::size_t{1});
    return options;
}

}  // namespace

LineIndex::LineIndex(Source& source, const IndexOptions& options)
    : source_(source), options_(Normalized(options)) {}

Advanced LineIndex::Advance(std::size_t budget_bytes) {
    Advanced advanced;

    const SourceState state = source_.Stat();
    advanced.condition = state.condition;

    switch (state.condition) {
        case SourceCondition::kUnreadable:
            advanced.error = state.error;
            return advanced;
        case SourceCondition::kAbsent:
            if (HasRead()) {
                StartOver();
                advanced.started_over = true;
            }
            advanced.caught_up = true;
            return advanced;
        case SourceCondition::kReadable:
            break;
    }

    const TailCheck stream = CheckStream(state);
    if (stream.verdict == TailVerdict::kUnknown) {
        advanced.condition = SourceCondition::kUnreadable;
        advanced.error = stream.error;
        return advanced;
    }
    if (stream.verdict == TailVerdict::kChanged) {
        StartOver();
        advanced.started_over = true;
    }
    seen_incarnation_ = state.incarnation;

    const std::uint64_t lines_before = table_.Size();
    const std::string read_error = ReadUpTo(state.size, budget_bytes);
    if (!read_error.empty()) {
        advanced.condition = SourceCondition::kUnreadable;
        advanced.error = read_error;
    }

    advanced.lines_added = table_.Size() - lines_before;
    advanced.caught_up = read_error.empty() && scanned_ == state.size;
    return advanced;
}

std::uint64_t LineIndex::LineCount() const { return table_.Size(); }

LineSpan LineIndex::Line(std::uint64_t line) const {
    const LineEntry entry = table_.At(line);
    const bool cut = (entry.flags & kCutFlag) != 0;
    const bool carriage_return = (entry.flags & kCarriageReturnFlag) != 0;

    // A cut line is all stride. Any other has its '\n' in the stride, and its
    // '\r' too when it ended in one.
    LineSpan span;
    span.offset = entry.offset;
    span.length = entry.stride - (cut ? 0U : 1U) - (carriage_return ? 1U : 0U);
    span.cut = cut;
    return span;
}

std::uint64_t LineIndex::Generation() const { return generation_; }

std::uint64_t LineIndex::ScannedBytes() const { return scanned_; }

std::size_t LineIndex::MemoryBytes() const { return table_.MemoryBytes() + tail_.capacity(); }

bool LineIndex::HasRead() const { return scanned_ > 0; }

void LineIndex::StartOver() {
    table_.Clear();
    scanned_ = 0;
    tail_.clear();
    ++generation_;
}

LineIndex::TailCheck LineIndex::CheckStream(const SourceState& state) {
    TailCheck check;
    if (!HasRead()) return check;

    // A shorter stream would fail the tail check below too; saying so here
    // spares the read.
    if (state.incarnation != seen_incarnation_ || state.size < scanned_) {
        check.verdict = TailVerdict::kChanged;
        return check;
    }

    // Only a stream that has more to read is worth the read this costs. One
    // that is exactly as long as it was is looked at again when it grows.
    if (state.size == scanned_) return check;

    return CheckTail();
}

LineIndex::TailCheck LineIndex::CheckTail() {
    TailCheck check;

    // A source may hand out less than it was asked for, so the tail is read
    // until it is all here or the source has no more of it to give.
    std::string there;
    const std::uint64_t tail_offset = scanned_ - tail_.size();
    while (there.size() < tail_.size()) {
        const Chunk chunk = source_.Read(tail_offset + there.size(), tail_.size() - there.size());
        if (!chunk.error.empty()) {
            check.verdict = TailVerdict::kUnknown;
            check.error = chunk.error;
            return check;
        }
        if (chunk.bytes.empty()) break;

        there.append(chunk.bytes.substr(0, tail_.size() - there.size()));
    }

    if (there != tail_) check.verdict = TailVerdict::kChanged;
    return check;
}

std::string LineIndex::ReadUpTo(std::uint64_t end, std::size_t budget_bytes) {
    std::size_t budget_left = budget_bytes;

    while (budget_left > 0 && scanned_ < end) {
        const std::uint64_t unread = end - scanned_;
        const std::size_t want = static_cast<std::size_t>(
            std::min<std::uint64_t>(unread, std::min(budget_left, options_.read_chunk_bytes)));

        const Chunk chunk = source_.Read(scanned_, want);
        if (!chunk.error.empty()) return chunk.error;
        // The source has less than it said. The next Advance() asks it again.
        if (chunk.bytes.empty()) break;

        const std::string_view bytes = chunk.bytes.substr(0, want);
        Scan(bytes);
        budget_left -= bytes.size();
    }

    return {};
}

// `bytes` are the stream's next bytes, starting at scanned_.
void LineIndex::Scan(std::string_view bytes) {
    const std::uint64_t first = scanned_;
    const std::uint32_t longest = options_.max_line_bytes;

    std::size_t position = 0;
    while (position < bytes.size()) {
        const void* const found = std::memchr(bytes.data() + position, '\n', bytes.size() - position);
        const std::size_t newline =
            found != nullptr ? static_cast<std::size_t>(static_cast<const char*>(found) - bytes.data())
                             : bytes.size();

        // From the open line's start up to here there is no '\n'. Whatever of
        // that is more than a line may hold is cut off the front of it.
        const std::uint64_t run_end = first + newline;
        while (run_end - table_.EndOffset() > longest) table_.Append(longest, kCutFlag);

        if (found == nullptr) break;

        // The byte before the '\n' is in these bytes, or was the last of the
        // ones before them. When it is a '\r' it is this line's own: a line
        // with no bytes starts right after another '\n', or after nothing.
        const std::uint64_t line_bytes = run_end - table_.EndOffset();
        const char before = newline > 0 ? bytes[newline - 1] : (tail_.empty() ? '\0' : tail_.back());
        const bool carriage_return = before == '\r';

        table_.Append(
            static_cast<std::uint32_t>(line_bytes + 1),
            carriage_return ? kCarriageReturnFlag : std::uint8_t{0});
        position = newline + 1;
    }

    scanned_ = first + bytes.size();
    RememberTail(bytes);
}

void LineIndex::RememberTail(std::string_view bytes) {
    if (bytes.size() >= kTailBytes) {
        tail_.assign(bytes.substr(bytes.size() - kTailBytes));
        return;
    }

    tail_.append(bytes);
    if (tail_.size() > kTailBytes) tail_.erase(0, tail_.size() - kTailBytes);
}

}  // namespace taildex::index

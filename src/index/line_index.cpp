// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "index/line_index.h"

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

#include "taildex/format.h"
#include "text/clean.h"

namespace taildex::index {
namespace {

// A line's flag bits.
constexpr std::uint8_t kCutFlag = 1U << 0;
// The line ends in "\r\n": the '\r' is in its stride and not in its span.
constexpr std::uint8_t kCarriageReturnFlag = 1U << 1;
constexpr std::uint8_t kRecordStartFlag = 1U << 2;
// Three bits of level above those.
constexpr int kLevelShift = 3;
constexpr std::uint8_t kLevelMask = 0x7;

std::uint8_t LevelBits(Level level) {
    return static_cast<std::uint8_t>(static_cast<std::uint8_t>(level) << kLevelShift);
}

Level LevelIn(std::uint8_t flags) {
    return static_cast<Level>((flags >> kLevelShift) & kLevelMask);
}

// What a line of the table is to whoever asks for it.
LineSpan SpanOf(const LineEntry& entry) {
    const bool cut = (entry.flags & kCutFlag) != 0;
    const bool carriage_return = (entry.flags & kCarriageReturnFlag) != 0;

    // A cut line is all stride. Any other has its '\n' in the stride, and its
    // '\r' too when it ended in one.
    LineSpan span;
    span.offset = entry.offset;
    span.length = entry.stride - (cut ? 0U : 1U) - (carriage_return ? 1U : 0U);
    span.cut = cut;
    span.starts_record = (entry.flags & kRecordStartFlag) != 0;
    span.level = LevelIn(entry.flags);
    return span;
}

IndexOptions Normalized(IndexOptions options) {
    options.max_line_bytes = std::clamp(options.max_line_bytes, std::uint32_t{1}, kMaxLineBytesLimit);
    options.read_chunk_bytes = std::max(options.read_chunk_bytes, std::size_t{1});
    options.max_record_lines = std::max(options.max_record_lines, std::uint32_t{1});
    options.classify_bytes = std::max(options.classify_bytes, std::size_t{1});
    return options;
}

}  // namespace

LineIndex::LineIndex(Source& source, const IndexOptions& options)
    : source_(source), options_(Normalized(options)) {}

Advanced LineIndex::Advance(std::size_t budget_bytes, RecordSink& records) {
    record_sink_ = &records;
    const Advanced advanced = Advance(budget_bytes);
    record_sink_ = nullptr;
    return advanced;
}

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

    const StreamCheck stream = CheckStream(state);
    if (stream.verdict == StreamVerdict::kUnknown) {
        advanced.condition = SourceCondition::kUnreadable;
        advanced.error = stream.error;
        return advanced;
    }
    if (stream.verdict == StreamVerdict::kChanged) {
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

void LineIndex::Restart() { StartOver(); }

std::uint64_t LineIndex::LineCount() const { return table_.Size(); }

LineSpan LineIndex::Line(std::uint64_t line) const { return SpanOf(table_.At(line)); }

std::vector<LineSpan> LineIndex::Lines(std::uint64_t first_line, std::size_t line_count) const {
    std::vector<LineSpan> spans;
    for (const LineEntry& entry : table_.Entries(first_line, line_count)) spans.push_back(SpanOf(entry));

    return spans;
}

std::uint64_t LineIndex::Generation() const { return generation_; }

std::uint64_t LineIndex::ScannedBytes() const { return scanned_; }

std::size_t LineIndex::MemoryBytes() const {
    return table_.MemoryBytes() + head_.capacity() + tail_.capacity() + open_head_.capacity();
}

bool LineIndex::HasRead() const { return scanned_ > 0; }

void LineIndex::StartOver() {
    table_.Clear();
    scanned_ = 0;
    head_.clear();
    tail_.clear();
    open_head_.clear();
    open_line_follows_cut_ = false;
    record_lines_ = 0;
    record_recognised_ = false;
    record_level_ = Level::kNone;
    ++generation_;
}

LineIndex::StreamCheck LineIndex::CheckStream(const SourceState& state) {
    StreamCheck check;
    if (!HasRead()) return check;

    // A shorter stream would fail the tail check below too; saying so here
    // spares the reads.
    if (state.incarnation != seen_incarnation_ || state.size < scanned_) {
        check.verdict = StreamVerdict::kChanged;
        return check;
    }

    // On every look, and not only when the stream has grown: a log cut and
    // written again to exactly its old length is another stream too.
    const StreamCheck head = CheckBytes(0, head_);
    if (head.verdict != StreamVerdict::kSame) return head;

    return CheckBytes(scanned_ - tail_.size(), tail_);
}

LineIndex::StreamCheck LineIndex::CheckBytes(std::uint64_t offset, std::string_view expected) {
    StreamCheck check;

    // A source may hand out less than it was asked for, so the bytes are read
    // until they are all here or the source has no more of them to give.
    std::string there;
    while (there.size() < expected.size()) {
        const Chunk chunk = source_.Read(offset + there.size(), expected.size() - there.size());
        if (!chunk.error.empty()) {
            check.verdict = StreamVerdict::kUnknown;
            check.error = chunk.error;
            return check;
        }
        if (chunk.bytes.empty()) break;

        there.append(chunk.bytes.substr(0, expected.size() - there.size()));
    }

    if (there != expected) check.verdict = StreamVerdict::kChanged;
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
        while (run_end - table_.EndOffset() > longest) {
            AddLine(longest, kCutFlag, OpenLineHead(bytes, longest));
        }

        if (found == nullptr) break;

        // The byte before the '\n' is in these bytes, or was the last of the
        // ones before them. When it is a '\r' it is this line's own: a line
        // with no bytes starts right after another '\n', or after nothing.
        const std::uint64_t line_bytes = run_end - table_.EndOffset();
        const char before = newline > 0 ? bytes[newline - 1] : (tail_.empty() ? '\0' : tail_.back());
        const bool carriage_return = before == '\r';

        AddLine(
            static_cast<std::uint32_t>(line_bytes + 1),
            carriage_return ? kCarriageReturnFlag : std::uint8_t{0},
            OpenLineHead(bytes, line_bytes - (carriage_return ? 1 : 0)));
        position = newline + 1;
    }

    RememberOpenLine(bytes);
    scanned_ = first + bytes.size();
    RememberEnds(bytes);
}

std::string_view LineIndex::OpenLineHead(std::string_view bytes, std::uint64_t known_bytes) {
    if (options_.format == nullptr) return {};

    const auto wanted = static_cast<std::size_t>(std::min<std::uint64_t>(known_bytes, options_.classify_bytes));
    const std::uint64_t line_start = table_.EndOffset();
    if (line_start >= scanned_) return bytes.substr(static_cast<std::size_t>(line_start - scanned_), wanted);

    // The line began in an earlier read. What that read held of its beginning
    // was kept, and these bytes carry straight on from there.
    if (open_head_.size() < wanted) open_head_.append(bytes.substr(0, wanted - open_head_.size()));
    return std::string_view(open_head_).substr(0, wanted);
}

void LineIndex::RememberOpenLine(std::string_view bytes) {
    if (options_.format == nullptr) return;

    const std::uint64_t line_start = table_.EndOffset();
    if (line_start >= scanned_) {
        const std::string_view open = bytes.substr(static_cast<std::size_t>(line_start - scanned_));
        open_head_.assign(open.substr(0, options_.classify_bytes));
        return;
    }

    const std::size_t limit = options_.classify_bytes;
    if (open_head_.size() < limit) open_head_.append(bytes.substr(0, limit - open_head_.size()));
}

void LineIndex::AddLine(std::uint32_t stride, std::uint8_t flags, std::string_view head) {
    // `head` may point into open_head_, so it is read before that is cleared.
    const std::uint8_t record_flags = FoldIntoRecord(head);

    table_.Append(stride, static_cast<std::uint8_t>(flags | record_flags));
    open_line_follows_cut_ = (flags & kCutFlag) != 0;
    open_head_.clear();
}

std::uint8_t LineIndex::FoldIntoRecord(std::string_view head) {
    // The rest of a cut line belongs to whatever record the line does.
    if (open_line_follows_cut_) {
        ++record_lines_;
        return LevelBits(record_level_);
    }

    ParsedLine parsed;
    if (options_.format != nullptr) {
        const bool has_escape = head.find(text::kEscape) != std::string_view::npos;
        parsed = has_escape ? options_.format->Parse(text::StripEscapes(head)) : options_.format->Parse(head);
    }

    // The line being folded is the next the table takes.
    if (parsed.starts_record) {
        record_lines_ = 1;
        record_recognised_ = true;
        record_level_ = parsed.level;
        if (record_sink_ != nullptr) record_sink_->OnRecord(table_.Size(), parsed.time_nanos, parsed.level);
        return static_cast<std::uint8_t>(kRecordStartFlag | LevelBits(record_level_));
    }

    if (record_recognised_ && record_lines_ < options_.max_record_lines) {
        ++record_lines_;
        return LevelBits(record_level_);
    }

    // Nothing to carry on: a record by itself, which nothing carries on. It
    // is as severe as its format says a line that begins no record is, which
    // for a format that says nothing is not at all.
    record_lines_ = 1;
    record_recognised_ = false;
    record_level_ = parsed.level;
    if (record_sink_ != nullptr) record_sink_->OnRecord(table_.Size(), std::nullopt, record_level_);
    return static_cast<std::uint8_t>(kRecordStartFlag | LevelBits(record_level_));
}

void LineIndex::RememberEnds(std::string_view bytes) {
    // Scanning goes front to back, so until the head is full these are the
    // bytes that come next in it.
    if (head_.size() < kHeadBytes) head_.append(bytes.substr(0, kHeadBytes - head_.size()));

    if (bytes.size() >= kTailBytes) {
        tail_.assign(bytes.substr(bytes.size() - kTailBytes));
        return;
    }

    tail_.append(bytes);
    if (tail_.size() > kTailBytes) tail_.erase(0, tail_.size() - kTailBytes);
}

}  // namespace taildex::index

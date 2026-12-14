// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#pragma once
//
// line_index.h - which bytes of a growing stream are which line.
//
// The index reads a Source front to back, once, and remembers where every line
// starts. It holds no text: a line is handed out as a span, and whoever wants
// the words reads that span from the source. What it holds grows with the
// number of lines and not with their length.
//
// It is driven: Advance() reads what is new, up to a budget, and returns. It
// never waits and never reads the clock.
//
// WHAT A LINE IS, in bytes; the index knows nothing about characters.
//
//   - A line ends at '\n'. The '\n' is not part of it, and neither is a '\r'
//     right before the '\n'.
//   - Bytes after the last '\n' are not a line yet. They become one when their
//     '\n' is written, and are not handed out before.
//   - No line is longer than max_line_bytes. A run of more bytes than that
//     with no '\n' is CUT into pieces of exactly that many, each a line marked
//     `cut`, with whatever is left over being the last piece. A cut does not
//     look at what it cuts through, so it can fall inside a multi-byte
//     character; putting such a character back together is for the code that
//     turns a span into text, which can read a few bytes either side.
//
// The lines of the first N bytes of a stream are the same however those bytes
// arrived: all at once or one at a time, with any budget and any chunk size.
//
// WHEN THE STREAM IS NOT THE ONE THAT WAS INDEXED, the index starts over from
// nothing and says so (`started_over`, and Generation() moves). That is when
// the source's incarnation changed, when the stream is shorter than what was
// read, when it is gone, and when the last kTailBytes that were read are no
// longer what is there: a log cut to nothing and written again can be longer
// than it was by the next look, and only its bytes say so. One case is not
// caught: a stream cut and regrown whose bytes at that place are the same
// again. It is caught as soon as they are not.
//
#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>

#include "index/line_table.h"
#include "taildex/source.h"

namespace taildex::index {

// How many bytes before the read position are kept to recognise the stream by.
inline constexpr std::size_t kTailBytes = 16;

// The longest line an index can be told to allow.
inline constexpr std::uint32_t kMaxLineBytesLimit = 1U << 30;

struct IndexOptions {
    // The longest a line may be before it is cut. From 1 to
    // kMaxLineBytesLimit; anything else is brought into that range.
    std::uint32_t max_line_bytes = 32 * 1024;
    // How much is asked of the source in one read. At least 1.
    std::size_t read_chunk_bytes = 256 * 1024;
};

// One line: where its bytes are. The terminator is not among them.
struct LineSpan {
    std::uint64_t offset = 0;
    std::uint32_t length = 0;
    // The line was cut at max_line_bytes and the next line carries on from
    // its last byte, with no terminator between them.
    bool cut = false;
};

// What one Advance() did.
struct Advanced {
    // How many lines there are now that there were not before. After starting
    // over that is every line.
    std::uint64_t lines_added = 0;
    // The stream was not the one that had been indexed; everything known
    // about it was dropped before reading.
    bool started_over = false;
    // Everything the source said it had has been read.
    bool caught_up = false;
    // What the source was. When unreadable, `error` says why and the index is
    // as it was.
    SourceCondition condition = SourceCondition::kAbsent;
    std::string error;
};

class LineIndex {
 public:
    // `source` is borrowed and must outlive the index.
    LineIndex(Source& source, const IndexOptions& options);

    // Look at the source and read up to `budget_bytes` of what it holds that
    // has not been read. A budget of zero only looks.
    Advanced Advance(std::size_t budget_bytes);

    [[nodiscard]] std::uint64_t LineCount() const;

    // The line at `line`, which must be below LineCount().
    [[nodiscard]] LineSpan Line(std::uint64_t line) const;

    // How many times the index has started over. A line number means the same
    // line only for as long as this does not move.
    [[nodiscard]] std::uint64_t Generation() const;

    // How far into the stream the index has read.
    [[nodiscard]] std::uint64_t ScannedBytes() const;

    // The bytes the index holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    enum class TailVerdict { kSame, kChanged, kUnknown };

    // Whether the bytes before the read position are still the ones that were
    // read; `error` says why when that could not be found out.
    struct TailCheck {
        TailVerdict verdict = TailVerdict::kSame;
        std::string error;
    };

    [[nodiscard]] bool HasRead() const;
    void StartOver();
    [[nodiscard]] TailCheck CheckTail();
    // Whether `state` is of another stream than the one that was read.
    [[nodiscard]] TailCheck CheckStream(const SourceState& state);
    // Reads from the read position up to `end`, within `budget_bytes`.
    // Empty unless a read failed.
    [[nodiscard]] std::string ReadUpTo(std::uint64_t end, std::size_t budget_bytes);
    void Scan(std::string_view bytes);
    void RememberTail(std::string_view bytes);

    Source& source_;
    IndexOptions options_;
    LineTable table_;
    // The stream's bytes below this have been looked at. The line still open
    // starts at table_.EndOffset() and runs up to here.
    std::uint64_t scanned_ = 0;
    // The last bytes below scanned_, at most kTailBytes of them.
    std::string tail_;
    std::uint64_t seen_incarnation_ = 0;
    std::uint64_t generation_ = 0;
};

}  // namespace taildex::index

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
// WHAT A RECORD IS. With a Format (format/format.h) the index also keeps, for
// every line, whether it begins a record and how severe that record is. A line
// the format takes for the start of a record begins one. A line it does not
// carries on the record above it, a stack trace or a message of several
// lines, and is as severe as that record: it belongs to it. But only a record
// that a format recognised is carried on, and only for max_record_lines
// lines. A line with no such record to join is a record by itself, of no
// level; so a stream that never writes a timestamp is one record a line, and
// not one record without end. A piece after a cut never begins a record: it
// is the rest of a line.
//
// The format is shown the beginning of a line, at most classify_bytes of it,
// with terminal escape sequences removed. What it says of that beginning is
// what the index keeps, and a level that lies past it is not seen: the line
// is then a record of no level. Without a format every line is a record by
// itself.
//
// WHEN THE STREAM IS NOT THE ONE THAT WAS INDEXED, the index starts over from
// nothing and says so (`started_over`, and Generation() moves). That is when
// the source's incarnation changed, when the stream is shorter than what was
// read, when it is gone, and when its bytes are not the ones that were read.
// A log cut to nothing and written again can be as long as it was, or longer,
// by the next look, and only its bytes say so. So on every look the index
// reads two places again: the first kHeadBytes of the stream, and the last
// kTailBytes below where it has read to.
//
// THE BLIND SPOT: a stream rewritten so that both of those places hold the
// same bytes again, with other bytes between them, is taken for the same
// stream. The index then describes text that is no longer there, and goes on
// doing so until the stream changes at one of the two places, gets shorter or
// is replaced. A log that restarts with a different first line, which is what
// cutting a log in place gives, is not in the blind spot.
//
#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "format/format.h"
#include "index/line_table.h"
#include "taildex/source.h"

namespace taildex::index {

// How many bytes the stream is recognised by: this many from its start, and
// this many below the read position.
inline constexpr std::size_t kHeadBytes = 64;
inline constexpr std::size_t kTailBytes = 16;

// The longest line an index can be told to allow.
inline constexpr std::uint32_t kMaxLineBytesLimit = 1U << 30;

// How much of a line's beginning a format is shown, unless told otherwise.
inline constexpr std::size_t kClassifyBytes = 512;

struct IndexOptions {
    // The longest a line may be before it is cut. From 1 to
    // kMaxLineBytesLimit; anything else is brought into that range.
    std::uint32_t max_line_bytes = 32 * 1024;
    // How much is asked of the source in one read. At least 1.
    std::size_t read_chunk_bytes = 256 * 1024;
    // What reads the lines, borrowed for as long as the index lives. With
    // none, every line is a record by itself and has no level.
    const format::Format* format = nullptr;
    // How many lines a record may have, its first included. At least 1.
    std::uint32_t max_record_lines = 256;
    // How much of a line's beginning the format is shown. At least 1.
    std::size_t classify_bytes = kClassifyBytes;
};

// One line: where its bytes are. The terminator is not among them.
struct LineSpan {
    std::uint64_t offset = 0;
    std::uint32_t length = 0;
    // The line was cut at max_line_bytes and the next line carries on from
    // its last byte, with no terminator between them.
    bool cut = false;
    // The line is the first of its record.
    bool starts_record = false;
    // How severe its record is.
    format::Level level = format::Level::kNone;
};

// Told of every record the index sees begin, as it sees it: which line, how
// severe, and the time its format read off that line, if it read one. The
// index keeps no times; this is the one moment they are known without reading
// the line again.
class RecordSink {
 public:
    virtual ~RecordSink() = default;

    virtual void OnRecord(std::uint64_t line, std::optional<std::int64_t> time_nanos, format::Level level) = 0;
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

    // The same, telling `records` of every record that begins among the lines
    // this call adds, in order.
    Advanced Advance(std::size_t budget_bytes, RecordSink& records);

    // Forget everything and read the stream again from its start, as if it
    // had been found to be another stream. Generation() moves.
    void Restart();

    [[nodiscard]] std::uint64_t LineCount() const;

    // The line at `line`, which must be below LineCount().
    [[nodiscard]] LineSpan Line(std::uint64_t line) const;

    // The lines from `first_line` on, `line_count` of them or as many as there
    // are. The way to go through many lines in order: far cheaper a line than
    // asking for each.
    [[nodiscard]] std::vector<LineSpan> Lines(std::uint64_t first_line, std::size_t line_count) const;

    // How many times the index has started over. A line number means the same
    // line only for as long as this does not move.
    [[nodiscard]] std::uint64_t Generation() const;

    // How far into the stream the index has read.
    [[nodiscard]] std::uint64_t ScannedBytes() const;

    // The bytes the index holds on the heap, by its own count.
    [[nodiscard]] std::size_t MemoryBytes() const;

 private:
    enum class StreamVerdict { kSame, kChanged, kUnknown };

    // Whether the stream is still the one that was read; `error` says why
    // when that could not be found out.
    struct StreamCheck {
        StreamVerdict verdict = StreamVerdict::kSame;
        std::string error;
    };

    [[nodiscard]] bool HasRead() const;
    void StartOver();
    // Whether `state` is of another stream than the one that was read.
    [[nodiscard]] StreamCheck CheckStream(const SourceState& state);
    // Whether the stream still holds `expected` at `offset`.
    [[nodiscard]] StreamCheck CheckBytes(std::uint64_t offset, std::string_view expected);
    // Reads from the read position up to `end`, within `budget_bytes`.
    // Empty unless a read failed.
    [[nodiscard]] std::string ReadUpTo(std::uint64_t end, std::size_t budget_bytes);
    void Scan(std::string_view bytes);
    void RememberEnds(std::string_view bytes);
    // The beginning of the line still open, of which `known_bytes` have been
    // seen; `bytes` are the ones being scanned.
    [[nodiscard]] std::string_view OpenLineHead(std::string_view bytes, std::uint64_t known_bytes);
    void RememberOpenLine(std::string_view bytes);
    // The line still open ends here: `stride` bytes to the next line.
    void AddLine(std::uint32_t stride, std::uint8_t flags, std::string_view head);
    // The record flags of the line that begins with `head`, which also moves
    // the record being followed on by that line.
    [[nodiscard]] std::uint8_t FoldIntoRecord(std::string_view head);

    Source& source_;
    IndexOptions options_;
    LineTable table_;
    // The stream's bytes below this have been looked at. The line still open
    // starts at table_.EndOffset() and runs up to here.
    std::uint64_t scanned_ = 0;
    // The stream's first bytes, at most kHeadBytes of them, and its last
    // bytes below scanned_, at most kTailBytes of them.
    std::string head_;
    std::string tail_;
    std::uint64_t seen_incarnation_ = 0;
    std::uint64_t generation_ = 0;

    // The beginning of the open line as far as earlier reads held it, at most
    // classify_bytes. Kept only when there is a format to show it to.
    std::string open_head_;
    // The open line is the rest of a line that was cut.
    bool open_line_follows_cut_ = false;
    // The record the next line may carry on: how many lines it has, whether
    // a format recognised its first line, and how severe it is.
    std::uint32_t record_lines_ = 0;
    bool record_recognised_ = false;
    format::Level record_level_ = format::Level::kNone;
    // Who is told of new records during the Advance() that is running.
    RecordSink* record_sink_ = nullptr;
};

}  // namespace taildex::index

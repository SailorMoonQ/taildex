// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "support/index_script.h"

#include <array>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "format/format.h"
#include "index/line_index.h"
#include "taildex/memory_source.h"
#include "taildex/source.h"
#include "text/clean.h"

namespace taildex::testing {
namespace {

using index::Advanced;
using index::IndexOptions;
using index::LineIndex;
using index::LineSpan;

// Small limits, so that a short script reaches every edge: lines longer than
// the longest allowed, reads that end inside a line, budgets that run out.
constexpr std::uint32_t kMaxLineChoices = 12;
constexpr std::size_t kChunkChoices = 9;
constexpr std::size_t kAppendChoices = 40;
constexpr std::size_t kRewriteChoices = 120;
constexpr std::size_t kBudgetChoices = 40;
constexpr std::uint32_t kRecordLineChoices = 4;
// 0 leaves the index's own limit; the letter format looks at two bytes.
constexpr std::size_t kClassifyChoices = 4;
constexpr int kOperationChoices = 8;

// What a script's bytes become in the stream: mostly letters, a quarter line
// ends, and enough carriage returns to land some of them before a line end.
constexpr std::array<char, 8> kAlphabet = {'a', 'a', 'b', '\n', '\r', 'a', 'b', '\n'};

// The script, a byte at a time. Past its end every byte is zero.
class ScriptReader {
 public:
    explicit ScriptReader(std::string_view script) : script_(script) {}

    [[nodiscard]] bool AtEnd() const { return position_ >= script_.size(); }

    [[nodiscard]] std::uint8_t Next() {
        if (AtEnd()) return 0;

        return static_cast<std::uint8_t>(script_[position_++]);
    }

 private:
    std::string_view script_;
    std::size_t position_ = 0;
};

// A stream, an index over it, and what the stream holds as the test knows it.
class Scenario {
 public:
    Scenario(const IndexRules& rules, std::size_t read_chunk_bytes)
        : rules_(rules), index_(source_, Options(rules, read_chunk_bytes)) {}

    void Append(std::string_view bytes) {
        source_.Append(bytes);
        text_.append(bytes);
        present_ = true;
    }

    void Truncate(std::size_t size) {
        source_.Truncate(size);
        if (size < text_.size()) text_.resize(size);
    }

    void Replace(std::string bytes) {
        text_ = bytes;
        source_.Replace(std::move(bytes));
        present_ = true;
    }

    void Remove() {
        source_.Remove();
        text_.clear();
        present_ = false;
    }

    [[nodiscard]] std::size_t TextSize() const { return text_.size(); }

    // How many times the stream was in the index's blind spot.
    [[nodiscard]] int BlindSpots() const { return blind_spots_; }
    [[nodiscard]] int Advances() const { return advances_; }

    // Advance once and say what is wrong afterwards, or nothing.
    [[nodiscard]] std::string AdvanceAndCheck(std::size_t budget_bytes) {
        MakeAStaleStreamVisible();
        ++advances_;

        const bool expect_start_over = WillStartOver();
        const std::uint64_t lines_before = expect_start_over ? 0 : index_.LineCount();
        const std::uint64_t scanned_before = expect_start_over ? 0 : index_.ScannedBytes();
        const std::uint64_t generation_before = index_.Generation();

        const Advanced advanced = index_.Advance(budget_bytes);

        seen_incarnation_ = source_.Stat().incarnation;
        read_text_ = text_.substr(0, static_cast<std::size_t>(index_.ScannedBytes()));

        if (!advanced.error.empty()) return "unexpected error: " + advanced.error;
        if (advanced.started_over != expect_start_over) {
            return std::string("started_over is ") + (advanced.started_over ? "true" : "false") +
                   ", expected the opposite";
        }
        if (index_.Generation() != generation_before + (expect_start_over ? 1 : 0)) {
            return "the generation moved without a start over, or did not move with one";
        }
        if (index_.ScannedBytes() > text_.size()) return "read past the end of the stream";
        if (index_.ScannedBytes() - scanned_before > budget_bytes) return "read more than the budget";
        if (index_.LineCount() != lines_before + advanced.lines_added) {
            return "lines_added is not how many lines were added";
        }
        if (advanced.caught_up != (index_.ScannedBytes() == text_.size())) {
            return "caught_up does not say whether everything was read";
        }

        return Mismatch(index_, read_text_, rules_);
    }

    // Advance until everything is read, checking after every step.
    [[nodiscard]] std::string CatchUpAndCheck() {
        const std::size_t whole_stream = std::numeric_limits<std::size_t>::max();

        const std::string mismatch = AdvanceAndCheck(whole_stream);
        if (!mismatch.empty()) return mismatch;
        if (index_.ScannedBytes() != text_.size()) return "an unlimited budget did not read everything";

        return {};
    }

 private:
    static IndexOptions Options(const IndexRules& rules, std::size_t read_chunk_bytes) {
        IndexOptions options;
        options.max_line_bytes = rules.max_line_bytes;
        options.read_chunk_bytes = read_chunk_bytes;
        options.format = rules.format;
        options.max_record_lines = rules.max_record_lines;
        options.classify_bytes = rules.classify_bytes;
        return options;
    }

    // The two places the index looks at again: the first kHeadBytes of what
    // it read, and the last kTailBytes.
    [[nodiscard]] std::string_view HeadOf(std::string_view text) const {
        const std::size_t scanned = read_text_.size();
        return text.substr(0, scanned < index::kHeadBytes ? scanned : index::kHeadBytes);
    }
    [[nodiscard]] std::string_view TailOf(std::string_view text) const {
        const std::size_t scanned = read_text_.size();
        const std::size_t tail = scanned < index::kTailBytes ? scanned : index::kTailBytes;
        return text.substr(scanned - tail, tail);
    }

    // What the index is documented to notice, said again here on purpose: the
    // stream is gone, is another incarnation, is shorter than what was read,
    // or does not hold what was read at its start or below the read position.
    [[nodiscard]] bool WillStartOver() {
        if (read_text_.empty()) return false;
        if (!present_) return true;
        if (source_.Stat().incarnation != seen_incarnation_) return true;
        if (text_.size() < read_text_.size()) return true;

        return HeadOf(text_) != HeadOf(read_text_) || TailOf(text_) != TailOf(read_text_);
    }

    // THE BLIND SPOT THE INDEX DOCUMENTS: the stream was cut and written
    // again, and at both places the index looks its bytes are the same as
    // before. What the index holds is then of a text that is no longer there,
    // by design. The test makes the stream a new incarnation instead, which
    // the index does catch, so that everything else can be held to the text.
    void MakeAStaleStreamVisible() {
        if (!present_ || WillStartOver()) return;

        const bool same_text = std::string_view(text_).substr(0, read_text_.size()) == read_text_;
        if (same_text) return;

        source_.Replace(text_);
        ++blind_spots_;
    }

    IndexRules rules_;
    MemorySource source_;
    LineIndex index_;
    std::string text_;
    bool present_ = false;
    // The stream's bytes as they were when the index read them.
    std::string read_text_;
    std::uint64_t seen_incarnation_ = 0;
    int blind_spots_ = 0;
    int advances_ = 0;
};

std::string TextFrom(ScriptReader& script, std::size_t length) {
    std::string text;
    for (std::size_t i = 0; i < length; ++i) text.push_back(kAlphabet[script.Next() % kAlphabet.size()]);

    return text;
}

// b... begins a record; its second letter is how severe it is.
class Letters final : public format::Format {
 public:
    format::ParsedLine Parse(std::string_view line) const override {
        format::ParsedLine parsed;
        parsed.message = line;
        if (line.empty() || line[0] != 'b') return parsed;

        parsed.starts_record = true;
        if (line.size() > 1 && line[1] == 'a') parsed.level = format::Level::kInfo;
        if (line.size() > 1 && line[1] == 'b') parsed.level = format::Level::kError;
        return parsed;
    }
};

// Where the lines of `text` are, before anything is known about records.
std::vector<ExpectedLine> SpansOf(std::string_view text, std::uint32_t max_line_bytes) {
    std::vector<ExpectedLine> lines;

    std::size_t start = 0;
    while (start < text.size()) {
        const std::size_t newline = text.find('\n', start);
        const bool terminated = newline != std::string_view::npos;
        std::size_t left = (terminated ? newline : text.size()) - start;

        // More than a line may hold: full pieces come off the front.
        while (left > max_line_bytes) {
            lines.push_back({start, max_line_bytes, true});
            start += max_line_bytes;
            left -= max_line_bytes;
        }

        // What is left with no line end is not a line yet.
        if (!terminated) break;

        const bool carriage_return = left > 0 && text[start + left - 1] == '\r';
        lines.push_back({start, static_cast<std::uint32_t>(left - (carriage_return ? 1 : 0)), false});
        start = newline + 1;
    }

    return lines;
}

// What `format` makes of the beginning of a line, as the index shows it one.
format::ParsedLine Read(const IndexRules& rules, std::string_view text, const ExpectedLine& line) {
    if (rules.format == nullptr) return {};

    const std::size_t shown = line.length < rules.classify_bytes ? line.length : rules.classify_bytes;
    return rules.format->Parse(text::StripEscapes(text.substr(static_cast<std::size_t>(line.offset), shown)));
}

}  // namespace

const format::Format& LetterFormat() {
    static const Letters letters;
    return letters;
}

std::vector<ExpectedLine> LinesOf(std::string_view text, const IndexRules& rules) {
    std::vector<ExpectedLine> lines = SpansOf(text, rules.max_line_bytes);

    // The record a line may carry on: whether a format recognised its first
    // line, how many lines it has, and how severe it is.
    bool recognised = false;
    std::uint32_t record_lines = 0;
    format::Level record_level = format::Level::kNone;

    for (std::size_t i = 0; i < lines.size(); ++i) {
        ExpectedLine& line = lines[i];

        // The rest of a cut line belongs with the line.
        if (i > 0 && lines[i - 1].cut) {
            line.level = record_level;
            ++record_lines;
            continue;
        }

        const format::ParsedLine parsed = Read(rules, text, line);
        if (parsed.starts_record) {
            recognised = true;
            record_lines = 1;
            record_level = parsed.level;
            line.starts_record = true;
        } else if (recognised && record_lines < rules.max_record_lines) {
            ++record_lines;
        } else {
            recognised = false;
            record_lines = 1;
            record_level = format::Level::kNone;
            line.starts_record = true;
        }
        line.level = record_level;
    }

    return lines;
}

std::string Mismatch(const index::LineIndex& index, std::string_view text, const IndexRules& rules) {
    const std::vector<ExpectedLine> expected = LinesOf(text, rules);
    if (index.LineCount() != expected.size()) {
        return "the index has " + std::to_string(index.LineCount()) + " lines, the text has " +
               std::to_string(expected.size());
    }

    for (std::size_t line = 0; line < expected.size(); ++line) {
        const LineSpan span = index.Line(line);
        const ExpectedLine& want = expected[line];
        const bool same_place = span.offset == want.offset && span.length == want.length && span.cut == want.cut;
        if (!same_place) {
            return "line " + std::to_string(line) + " is at " + std::to_string(span.offset) + " + " +
                   std::to_string(span.length) + (span.cut ? " cut" : "") + ", the text has it at " +
                   std::to_string(want.offset) + " + " + std::to_string(want.length) +
                   (want.cut ? " cut" : "");
        }

        if (span.starts_record != want.starts_record) {
            return "line " + std::to_string(line) +
                   (span.starts_record ? " begins a record and should carry one on"
                                       : " carries a record on and should begin one");
        }
        if (span.level != want.level) {
            return "line " + std::to_string(line) + " has level " +
                   std::to_string(static_cast<int>(span.level)) + ", its record has " +
                   std::to_string(static_cast<int>(want.level));
        }
    }

    return {};
}

ScriptResult RunIndexScript(std::string_view script_bytes) {
    ScriptReader script(script_bytes);
    IndexRules rules;
    rules.max_line_bytes = 1 + script.Next() % kMaxLineChoices;
    const std::size_t read_chunk_bytes = 1 + script.Next() % kChunkChoices;
    const std::uint8_t records = script.Next();
    rules.format = records % 2 == 0 ? &LetterFormat() : nullptr;
    rules.max_record_lines = 1 + (records / 2) % kRecordLineChoices;
    // Often less of a line than the format looks at, so that what it is shown
    // has to be right whichever reads the line's beginning arrived in.
    const std::size_t shown = (records / 8) % kClassifyChoices;
    if (shown > 0) rules.classify_bytes = shown;
    Scenario scenario(rules, read_chunk_bytes);

    while (!script.AtEnd()) {
        std::string mismatch;

        const int operation = script.Next() % kOperationChoices;
        if (operation <= 3) {
            const std::size_t length = script.Next() % kAppendChoices;
            scenario.Append(TextFrom(script, length));
        } else if (operation == 4) {
            mismatch = scenario.AdvanceAndCheck(script.Next() % kBudgetChoices);
        } else if (operation == 5) {
            mismatch = scenario.CatchUpAndCheck();
        } else if (operation == 6 && script.Next() % 2 == 0) {
            scenario.Truncate(script.Next() % (scenario.TextSize() + 1));
        } else if (operation == 6) {
            // Cut to nothing and written again, often past where it was: what
            // truncating a log in place and letting its writer carry on gives.
            const std::size_t length = script.Next() % kRewriteChoices;
            scenario.Truncate(0);
            scenario.Append(TextFrom(script, length));
        } else if (script.Next() % 2 == 0) {
            scenario.Remove();
        } else {
            const std::size_t length = script.Next() % kAppendChoices;
            scenario.Replace(TextFrom(script, length));
        }

        if (!mismatch.empty()) return {mismatch, scenario.Advances(), scenario.BlindSpots()};
    }

    const std::string mismatch = scenario.CatchUpAndCheck();
    return {mismatch, scenario.Advances(), scenario.BlindSpots()};
}

}  // namespace taildex::testing

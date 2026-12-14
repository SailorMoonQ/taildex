// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include "format/format.h"

#include <array>
#include <chrono>
#include <cstddef>
#include <memory>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

#include "format/timestamp.h"

namespace taildex::format {
namespace {

struct LevelName {
    std::string_view word;
    Level level;
};

// Every name the four loggers write a level with, in lower case.
constexpr std::array<LevelName, 8> kLevelNames = {{
    {"trace", Level::kTrace},
    {"debug", Level::kDebug},
    {"info", Level::kInfo},
    {"warn", Level::kWarn},
    {"warning", Level::kWarn},
    {"error", Level::kError},
    {"fatal", Level::kFatal},
    {"critical", Level::kFatal},
}};

char LowerAscii(char c) { return c >= 'A' && c <= 'Z' ? static_cast<char>(c - 'A' + 'a') : c; }

bool SameWord(std::string_view word, std::string_view lower_case_name) {
    if (word.size() != lower_case_name.size()) return false;

    for (std::size_t i = 0; i < word.size(); ++i) {
        if (LowerAscii(word[i]) != lower_case_name[i]) return false;
    }

    return true;
}

// A line the format did not recognise: all message.
ParsedLine Unrecognised(std::string_view line) {
    ParsedLine parsed;
    parsed.message = line;
    return parsed;
}

// Reads a line left to right. Every Take... moves past what it took and says
// whether it was there; after a miss the reader is not used again.
class Reader {
 public:
    explicit Reader(std::string_view text) : text_(text) {}

    [[nodiscard]] std::string_view Rest() const { return text_.substr(position_); }

    [[nodiscard]] bool Take(std::string_view expected) {
        if (Rest().substr(0, expected.size()) != expected) return false;

        position_ += expected.size();
        return true;
    }

    void Skip(std::size_t length) { position_ += length; }

    // What is before the next `terminator`, moving past both. Nothing when
    // there is no `terminator` left.
    [[nodiscard]] std::optional<std::string_view> TakeUntil(std::string_view terminator) {
        const std::size_t found = Rest().find(terminator);
        if (found == std::string_view::npos) return std::nullopt;

        const std::string_view taken = Rest().substr(0, found);
        position_ += found + terminator.size();
        return taken;
    }

 private:
    std::string_view text_;
    std::size_t position_ = 0;
};

// [INFO] [1700000000.123456789] [planner]: message
class Rcutils final : public Format {
 public:
    ParsedLine Parse(std::string_view line) const override {
        Reader reader(line);
        if (!reader.Take("[")) return Unrecognised(line);

        const std::optional<std::string_view> severity = reader.TakeUntil("] [");
        if (!severity) return Unrecognised(line);

        const std::optional<ParsedTime> time = ParseEpochSeconds(reader.Rest());
        if (!time) return Unrecognised(line);
        reader.Skip(time->length);
        if (!reader.Take("] [")) return Unrecognised(line);

        // A severity, a time and the opening of a name: this is a record,
        // whatever follows. The text may be only the beginning of a line, and
        // a name that does not end in it is not read; the line is a record
        // all the same, and not more of the one above it.
        ParsedLine parsed;
        parsed.starts_record = true;
        parsed.time_nanos = time->nanos;
        parsed.level = LevelNamed(*severity);
        parsed.message = reader.Rest();

        const std::optional<std::string_view> name = reader.TakeUntil("]: ");
        if (!name) return parsed;

        parsed.name = *name;
        parsed.message = reader.Rest();
        return parsed;
    }
};

// 2023-11-14 22:13:20,123 - planner - INFO - message
class PythonLogging final : public Format {
 public:
    explicit PythonLogging(std::chrono::seconds utc_offset) : utc_offset_(utc_offset) {}

    ParsedLine Parse(std::string_view line) const override {
        const std::optional<ParsedTime> time = ParseCalendarTime(line, utc_offset_);
        if (!time) return Unrecognised(line);

        Reader reader(line);
        reader.Skip(time->length);
        if (!reader.Take(kSeparator)) return Unrecognised(line);

        // A time and the separator after it: this is a record, whatever
        // follows. The text may be only the beginning of a line, and a name
        // or a level that does not end in it is not read; the line is a
        // record all the same, and not more of the one above it.
        ParsedLine parsed;
        parsed.starts_record = true;
        parsed.time_nanos = time->nanos;
        parsed.message = reader.Rest();

        const std::optional<std::string_view> name = reader.TakeUntil(kSeparator);
        if (!name) return parsed;
        const std::optional<std::string_view> level = reader.TakeUntil(kSeparator);
        if (!level) return parsed;

        parsed.level = LevelNamed(*level);
        parsed.name = *name;
        parsed.message = reader.Rest();
        return parsed;
    }

 private:
    static constexpr std::string_view kSeparator = " - ";

    std::chrono::seconds utc_offset_;
};

// 2023-11-14T22:13:20.123+00:00 INFO planner message
//
// A line that begins with a timestamp begins a record whatever follows. The
// level and the name are read only when the next word is a level: without one
// there is no telling a name from the first word of the message.
class IsoLevelName final : public Format {
 public:
    explicit IsoLevelName(std::chrono::seconds utc_offset) : utc_offset_(utc_offset) {}

    ParsedLine Parse(std::string_view line) const override {
        const std::optional<ParsedTime> time = ParseCalendarTime(line, utc_offset_);
        if (!time) return Unrecognised(line);

        Reader reader(line);
        reader.Skip(time->length);
        if (!reader.Rest().empty() && !reader.Take(" ")) return Unrecognised(line);

        ParsedLine parsed;
        parsed.starts_record = true;
        parsed.time_nanos = time->nanos;
        parsed.message = reader.Rest();

        Reader after_time(reader.Rest());
        const std::optional<std::string_view> level = after_time.TakeUntil(" ");
        if (!level || LevelNamed(*level) == Level::kNone) return parsed;
        const std::optional<std::string_view> name = after_time.TakeUntil(" ");
        if (!name) return parsed;

        parsed.level = LevelNamed(*level);
        parsed.name = *name;
        parsed.message = after_time.Rest();
        return parsed;
    }

 private:
    std::chrono::seconds utc_offset_;
};

// [2023-11-14 22:13:20.123] [planner] [info] message
// [2023-11-14 22:13:20.123] [info] message            a logger with no name
//
// A source location, "[file.cpp:10] ", is written after the level when the
// call site gave one. It is left at the front of the message.
class Spdlog final : public Format {
 public:
    explicit Spdlog(std::chrono::seconds utc_offset) : utc_offset_(utc_offset) {}

    ParsedLine Parse(std::string_view line) const override {
        Reader reader(line);
        if (!reader.Take("[")) return Unrecognised(line);

        const std::optional<ParsedTime> time = ParseCalendarTime(reader.Rest(), utc_offset_);
        if (!time) return Unrecognised(line);
        reader.Skip(time->length);
        if (!reader.Take("] ")) return Unrecognised(line);

        ParsedLine parsed;
        parsed.starts_record = true;
        parsed.time_nanos = time->nanos;
        parsed.message = reader.Rest();

        // One bracket that is a level, or a name in one and a level in the
        // next. Anything else is a pattern this does not know, and the line
        // keeps its time and all the rest as its message.
        Reader brackets(reader.Rest());
        if (!brackets.Take("[")) return parsed;
        const std::optional<std::string_view> first = brackets.TakeUntil("] ");
        if (!first) return parsed;

        if (LevelNamed(*first) != Level::kNone) {
            parsed.level = LevelNamed(*first);
            parsed.message = brackets.Rest();
            return parsed;
        }

        if (!brackets.Take("[")) return parsed;
        const std::optional<std::string_view> second = brackets.TakeUntil("] ");
        if (!second || LevelNamed(*second) == Level::kNone) return parsed;

        parsed.name = *first;
        parsed.level = LevelNamed(*second);
        parsed.message = brackets.Rest();
        return parsed;
    }

 private:
    std::chrono::seconds utc_offset_;
};

class First final : public Format {
 public:
    explicit First(std::vector<std::unique_ptr<Format>> formats) : formats_(std::move(formats)) {}

    ParsedLine Parse(std::string_view line) const override {
        for (const std::unique_ptr<Format>& format : formats_) {
            const ParsedLine parsed = format->Parse(line);
            if (parsed.starts_record) return parsed;
        }

        return Unrecognised(line);
    }

 private:
    std::vector<std::unique_ptr<Format>> formats_;
};

}  // namespace

Level LevelNamed(std::string_view word) {
    for (const LevelName& name : kLevelNames) {
        if (SameWord(word, name.word)) return name.level;
    }

    return Level::kNone;
}

std::unique_ptr<Format> RcutilsFormat() { return std::make_unique<Rcutils>(); }

std::unique_ptr<Format> PythonLoggingFormat(std::chrono::seconds utc_offset) {
    return std::make_unique<PythonLogging>(utc_offset);
}

std::unique_ptr<Format> IsoLevelNameFormat(std::chrono::seconds utc_offset) {
    return std::make_unique<IsoLevelName>(utc_offset);
}

std::unique_ptr<Format> SpdlogFormat(std::chrono::seconds utc_offset) {
    return std::make_unique<Spdlog>(utc_offset);
}

std::unique_ptr<Format> FirstOf(std::vector<std::unique_ptr<Format>> formats) {
    return std::make_unique<First>(std::move(formats));
}

}  // namespace taildex::format

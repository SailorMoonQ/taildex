// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// own_format.cpp - a format for a logger taildex does not know.
//
//   own_format FILE
//
// The lines this one reads are a time, a letter for the level, and the
// message:
//
//   2023-11-14T22:13:20.5Z W the camera is slow
//
// The program prints how many records the file has at each level.
//
#include <chrono>
#include <cstddef>
#include <iostream>
#include <memory>
#include <optional>
#include <string_view>

#include <taildex/file_source.h>
#include <taildex/format.h>
#include <taildex/rows.h>
#include <taildex/session.h>
#include <taildex/timestamp.h>

namespace {

taildex::Level LevelOf(char letter) {
    switch (letter) {
        case 'D':
            return taildex::Level::kDebug;
        case 'I':
            return taildex::Level::kInfo;
        case 'W':
            return taildex::Level::kWarn;
        case 'E':
            return taildex::Level::kError;
        default:
            return taildex::Level::kNone;
    }
}

class LetterFormat final : public taildex::Format {
 public:
    taildex::ParsedLine Parse(std::string_view line) const override {
        // What is returned for a line that is not the start of a record: all
        // of it is message. Nothing is guessed.
        taildex::ParsedLine parsed;
        parsed.message = line;

        // The time: as written when it names its zone, and UTC when not.
        const std::optional<taildex::ParsedTime> time = taildex::ParseCalendarTime(line, std::chrono::seconds(0));
        if (!time) return parsed;

        // Then " W ": a space, the letter, a space.
        const std::string_view rest = line.substr(time->length);
        if (rest.size() < 3 || rest[0] != ' ' || rest[2] != ' ') return parsed;

        const taildex::Level level = LevelOf(rest[1]);
        if (level == taildex::Level::kNone) return parsed;

        parsed.starts_record = true;
        parsed.time_nanos = time->nanos;
        parsed.level = level;
        parsed.message = rest.substr(3);
        return parsed;
    }
};

}  // namespace

int main(int argc, char** argv) {
    if (argc != 2) return 2;

    taildex::Session session;
    taildex::StreamOptions options;
    options.format = std::make_shared<LetterFormat>();
    session.AddStream(argv[1], std::make_unique<taildex::FileSource>(argv[1]), options);

    while (!session.HasNothingToRead()) session.Poll(1024 * 1024);

    const taildex::Counts counts = session.CountsSoFar();
    std::cout << counts.by_level[taildex::LevelIndex(taildex::Level::kError)] << " at error, "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kWarn)] << " at warning, "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kInfo)] << " at info, "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kDebug)] << " at debug, "
              << counts.by_level[taildex::LevelIndex(taildex::Level::kNone)] << " of no level\n";
    return 0;
}

// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-fuzz-format - the input is a line, read by every built-in format.
// It fails when a format says something a line cannot say: a name or a
// message that is not part of the line, a time on a line that begins no
// record, or a line that begins no record and is not all message. The
// sanitizers hold the arithmetic of the timestamps.
//
#include <chrono>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "format/format.h"
#include "text/clean.h"

namespace {

using taildex::format::Format;
using taildex::format::ParsedLine;

[[noreturn]] void Fail(const char* what) {
    std::fprintf(stderr, "a format said what a line cannot: %s\n", what);
    std::abort();
}

// Whether `part` is a piece of `whole`, by where it is and not by what it holds.
bool Within(std::string_view part, std::string_view whole) {
    if (part.empty()) return true;

    const std::less_equal<const char*> at_or_before;
    return at_or_before(whole.data(), part.data()) &&
           at_or_before(part.data() + part.size(), whole.data() + whole.size());
}

std::vector<std::unique_ptr<Format>> EveryFormat() {
    using namespace std::chrono_literals;

    std::vector<std::unique_ptr<Format>> formats;
    formats.push_back(taildex::format::RcutilsFormat());
    formats.push_back(taildex::format::PythonLoggingFormat(0s));
    formats.push_back(taildex::format::PythonLoggingFormat(-11h));
    formats.push_back(taildex::format::IsoLevelNameFormat(14h));
    formats.push_back(taildex::format::SpdlogFormat(0s));

    std::vector<std::unique_ptr<Format>> all;
    all.push_back(taildex::format::RcutilsFormat());
    all.push_back(taildex::format::SpdlogFormat(0s));
    formats.push_back(taildex::format::FirstOf(std::move(all)));
    return formats;
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    static const std::vector<std::unique_ptr<Format>> formats = EveryFormat();
    const std::string line = taildex::text::StripEscapes({reinterpret_cast<const char*>(data), size});

    for (const std::unique_ptr<Format>& format : formats) {
        const ParsedLine parsed = format->Parse(line);

        if (!Within(parsed.name, line)) Fail("a name that is not in the line");
        if (!Within(parsed.message, line)) Fail("a message that is not in the line");
        if (parsed.starts_record) continue;

        if (parsed.time_nanos.has_value()) Fail("a time on a line that begins no record");
        if (parsed.message != line) Fail("a line that begins no record and is not all message");
        if (!parsed.name.empty()) Fail("a name on a line that begins no record");
    }

    return 0;
}

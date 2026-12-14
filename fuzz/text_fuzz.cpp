// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
//
// taildex-fuzz-text - the input is the bytes of a stream. It fails when text
// that was cleaned is not clean: an escape left in it, ill-formed UTF-8 left
// in it, or cleaning it again changing it. That is held for the stream as a
// whole and for every line of it as the index hands lines out, cut short
// enough that cuts fall inside characters.
//
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <limits>
#include <string>
#include <string_view>

#include "index/line_index.h"
#include "taildex/memory_source.h"
#include "text/clean.h"
#include "text/line_text.h"

namespace {

[[noreturn]] void Fail(const char* what) {
    std::fprintf(stderr, "cleaned text is not clean: %s\n", what);
    std::abort();
}

void MustBeClean(const std::string& text) {
    if (text.find(taildex::text::kEscape) != std::string::npos) Fail("an escape is left");
    if (taildex::text::StripEscapes(text) != text) Fail("stripping again changes it");
    if (taildex::text::ToValidUtf8(text) != text) Fail("it is not well-formed UTF-8");
}

}  // namespace

extern "C" int LLVMFuzzerTestOneInput(const std::uint8_t* data, std::size_t size) {
    if (size == 0) return 0;

    // The first byte says how long a line may be: one to eight bytes.
    const std::uint32_t max_line_bytes = 1 + data[0] % 8;
    const std::string_view bytes(reinterpret_cast<const char*>(data) + 1, size - 1);

    MustBeClean(taildex::text::ToValidUtf8(taildex::text::StripEscapes(bytes)));
    if (taildex::text::MissingAtEnd(bytes) > 3) Fail("a character lacks more than three bytes");
    if (taildex::text::ContinuationsAtStart(bytes) > 3) Fail("more than three bytes belong to an earlier character");

    taildex::MemorySource source{std::string(bytes)};
    taildex::index::IndexOptions options;
    options.max_line_bytes = max_line_bytes;
    taildex::index::LineIndex index(source, options);
    index.Advance(std::numeric_limits<std::size_t>::max());

    for (std::uint64_t line = 0; line < index.LineCount(); ++line) {
        const taildex::text::LineText read = taildex::text::ReadLineText(source, index, line);
        if (!read.error.empty()) Fail("a line of a memory source could not be read");

        MustBeClean(read.text);
    }

    return 0;
}

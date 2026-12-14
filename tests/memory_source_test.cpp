// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <string>

#include <catch2/catch_test_macros.hpp>

#include "taildex/memory_source.h"
#include "taildex/source.h"

using taildex::Chunk;
using taildex::MemorySource;
using taildex::SourceCondition;
using taildex::SourceState;

TEST_CASE("a memory source with nothing in it is absent") {
    MemorySource source;

    const SourceState state = source.Stat();

    CHECK(state.condition == SourceCondition::kAbsent);
    CHECK(state.size == 0);
}

TEST_CASE("a memory source reads back the range asked for") {
    MemorySource source("0123456789");

    const std::string middle(source.Read(3, 4).bytes);
    const std::string past_the_end(source.Read(8, 100).bytes);
    const std::string beyond(source.Read(50, 4).bytes);

    CHECK(middle == "3456");
    CHECK(past_the_end == "89");
    CHECK(beyond.empty());
}

TEST_CASE("growing and cutting a memory source keeps its incarnation") {
    MemorySource source("abc");
    const SourceState before = source.Stat();

    source.Append("def");
    source.Truncate(2);
    const SourceState after = source.Stat();

    CHECK(after.size == 2);
    CHECK(after.incarnation == before.incarnation);
}

TEST_CASE("replacing a memory source is a new incarnation") {
    MemorySource source("abc");
    const SourceState before = source.Stat();

    source.Replace("xyz");
    const SourceState after = source.Stat();

    CHECK(after.incarnation != before.incarnation);
    CHECK(std::string(source.Read(0, 10).bytes) == "xyz");
}

TEST_CASE("a memory source removed and written again is a new incarnation") {
    MemorySource source("abc");
    const SourceState before = source.Stat();

    source.Remove();
    const SourceState removed = source.Stat();
    source.Append("x");
    const SourceState again = source.Stat();

    CHECK(removed.condition == SourceCondition::kAbsent);
    CHECK(again.condition == SourceCondition::kReadable);
    CHECK(again.incarnation != before.incarnation);
}

TEST_CASE("an unreadable memory source says why until it is readable again") {
    MemorySource source("abc");

    source.MakeUnreadable("permission denied");
    const SourceState broken = source.Stat();
    const Chunk failed = source.Read(0, 3);
    source.MakeReadable();
    const SourceState mended = source.Stat();

    CHECK(broken.condition == SourceCondition::kUnreadable);
    CHECK(broken.error == "permission denied");
    CHECK(failed.error == "permission denied");
    CHECK(failed.bytes.empty());
    CHECK(mended.condition == SourceCondition::kReadable);
    CHECK(mended.size == 3);
}

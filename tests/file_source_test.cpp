// SPDX-License-Identifier: Apache-2.0
// Copyright The taildex Authors
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>
#include <thread>

#include <catch2/catch_test_macros.hpp>

#include "support/scratch_dir.h"
#include "taildex/file_source.h"
#include "taildex/source.h"

using taildex::Chunk;
using taildex::FileSource;
using taildex::SourceCondition;
using taildex::SourceState;
using taildex::testing::ScratchDir;

TEST_CASE("a path with no file is absent, and readable once the file is written") {
    const ScratchDir scratch;
    FileSource source(scratch.PathOf("app.log"));

    const SourceState before = source.Stat();
    scratch.Write("app.log", "one\n");
    const SourceState after = source.Stat();

    CHECK(before.condition == SourceCondition::kAbsent);
    CHECK(after.condition == SourceCondition::kReadable);
    CHECK(after.size == 4);
}

TEST_CASE("a file source reads the range asked for") {
    const ScratchDir scratch;
    scratch.Write("app.log", "0123456789");
    FileSource source(scratch.PathOf("app.log"));
    const SourceState state = source.Stat();

    const std::string middle(source.Read(3, 4).bytes);
    const std::string past_the_end(source.Read(8, 100).bytes);
    const std::string beyond(source.Read(50, 4).bytes);

    CHECK(state.size == 10);
    CHECK(middle == "3456");
    CHECK(past_the_end == "89");
    CHECK(beyond.empty());
}

TEST_CASE("a file that grows or is cut in place keeps its incarnation") {
    const ScratchDir scratch;
    scratch.Write("app.log", "one\ntwo\n");
    FileSource source(scratch.PathOf("app.log"));
    const SourceState first = source.Stat();

    scratch.Append("app.log", "three\n");
    const SourceState grown = source.Stat();
    std::filesystem::resize_file(scratch.PathOf("app.log"), 4);
    const SourceState cut = source.Stat();

    CHECK(grown.size == 14);
    CHECK(grown.incarnation == first.incarnation);
    CHECK(cut.size == 4);
    CHECK(cut.incarnation == first.incarnation);
}

TEST_CASE("a file rotated away and made again is a new incarnation, read from the new file") {
    const ScratchDir scratch;
    scratch.Write("app.log", "old\n");
    FileSource source(scratch.PathOf("app.log"));
    const SourceState old_file = source.Stat();

    std::filesystem::rename(scratch.PathOf("app.log"), scratch.PathOf("app.log.1"));
    scratch.Write("app.log", "new file\n");
    const SourceState new_file = source.Stat();
    const std::string text(source.Read(0, 100).bytes);

    CHECK(new_file.incarnation != old_file.incarnation);
    CHECK(new_file.size == 9);
    CHECK(text == "new file\n");
}

TEST_CASE("a deleted file is absent, and a new one under its name is a new incarnation") {
    const ScratchDir scratch;
    scratch.Write("app.log", "old\n");
    FileSource source(scratch.PathOf("app.log"));
    const SourceState old_file = source.Stat();

    std::filesystem::remove(scratch.PathOf("app.log"));
    const SourceState deleted = source.Stat();
    const std::string nothing(source.Read(0, 100).bytes);
    scratch.Write("app.log", "again\n");
    const SourceState again = source.Stat();

    CHECK(deleted.condition == SourceCondition::kAbsent);
    CHECK(nothing.empty());
    CHECK(again.condition == SourceCondition::kReadable);
    CHECK(again.incarnation != old_file.incarnation);
}

TEST_CASE("a directory under the path is unreadable") {
    const ScratchDir scratch;
    std::filesystem::create_directory(scratch.PathOf("app.log"));
    FileSource source(scratch.PathOf("app.log"));

    const SourceState state = source.Stat();

    CHECK(state.condition == SourceCondition::kUnreadable);
    CHECK(state.error == "not a regular file");
}

TEST_CASE("a FIFO under the path is unreadable, and asking does not wait for a writer") {
    const ScratchDir scratch;
    REQUIRE(::mkfifo(scratch.PathOf("app.log").c_str(), 0600) == 0);
    FileSource source(scratch.PathOf("app.log"));

    const SourceState state = source.Stat();

    CHECK(state.condition == SourceCondition::kUnreadable);
    CHECK(state.error == "not a regular file");
}

TEST_CASE("looking at a FIFO does not open it: a writer waiting for a reader goes on waiting") {
    using namespace std::chrono_literals;
    const ScratchDir scratch;
    const std::string path = scratch.PathOf("app.log");
    REQUIRE(::mkfifo(path.c_str(), 0600) == 0);

    // A writer blocks in open() until the FIFO has a reader. If a look opened
    // the read end, even for a moment, this open would return.
    std::atomic<bool> writer_started{false};
    std::atomic<bool> writer_let_through{false};
    std::thread writer([&] {
        writer_started = true;
        const int fd = ::open(path.c_str(), O_WRONLY | O_CLOEXEC);
        writer_let_through = true;
        if (fd >= 0) ::close(fd);
    });
    while (!writer_started) std::this_thread::yield();
    std::this_thread::sleep_for(50ms);

    FileSource source(path);
    const SourceState state = source.Stat();
    std::this_thread::sleep_for(100ms);
    const bool let_through = writer_let_through;

    // Be the reader the writer is waiting for, so that it can end.
    const int reader = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    writer.join();
    if (reader >= 0) ::close(reader);

    CHECK(state.condition == SourceCondition::kUnreadable);
    CHECK_FALSE(let_through);
}

TEST_CASE("a path through a file that is not a directory is absent") {
    const ScratchDir scratch;
    scratch.Write("plain", "x");
    FileSource source(scratch.PathOf("plain") + "/app.log");

    const SourceState state = source.Stat();

    CHECK(state.condition == SourceCondition::kAbsent);
}
